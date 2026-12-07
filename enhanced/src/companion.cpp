// Native DLAA companion, adapted from MIT upstream (LICENSE-upstream.txt).
#define HEAT_PUBLIC_BUILD
#define HEAT_DISPLAY_TEST
#define HEAT_FG_EXPLICIT_COMPUTE_STATE
#include <windows.h>
#include <d3d11.h>
#include <bcrypt.h>
#include <cmath>
#include <algorithm>
#include <cstring>
#include <atomic>
#include <mutex>
#include <unordered_set>
#include <vector>
#include <sstream>
#include <cstdio>
#include <cwchar>
#include <imgui.h>
#include <include/reshade.hpp>
#include "native-probe/HeatShadowBackend.h"
#include "native-probe/HeatFinalUpscale.h"
using namespace reshade::api;
using Event=reshade::addon_event;
namespace {
constexpr char section[]="NFSHeatDLAA";
constexpr char taaHash[]="7fe6a999adba33b288fee8a16285266d4b08fc8963ac026430afb418c9c3d837";
std::mutex lock;
std::unordered_set<uint64_t> targets,tonemapTargets,finalTargets;
constexpr char tmHash[]="6a05f85f0a95fc9d66f82bba02e121376342da4f8d6a3e60c8cde4236fadb394";
constexpr char finalHash[]="154d83ae0a470897c15fb631fe4773951174cb00b37c96f9fe2fcf088f81c86b";
constexpr char finalNativeHash[]="05be27d52d01a67d99d09872100014921b9f050a25831440545150cad953d1b3";
int selectedMode=0,activeMode=0;
std::atomic<unsigned> srTaa{0},srTonemap{0},srFinal{0};
bool srChainSeen=false; unsigned srArmedMisses=0; ULONGLONG srCapturedAt=0;
Microsoft::WRL::ComPtr<ID3D11Resource> srTonemapResource;
std::atomic<bool> enabled{false},fault{false},emergency{false},exactJitter{false};
std::atomic<unsigned> matches{0},evaluated{0},replaced{0};
thread_local bool inside=false;
std::wstring dataDir;
ULONGLONG lastTarget=0;
bool lastEnabled=false;
void log(const std::string& s){reshade::log::message(reshade::log::level::info,s.c_str());}
struct Guard{Guard(){inside=true;}~Guard(){inside=false;}};
std::string sha256(const void* data,size_t size){
 if(!data||size>0xffffffffull)return {};
 BCRYPT_ALG_HANDLE a=nullptr;BCRYPT_HASH_HANDLE h=nullptr;UCHAR result[32]{};std::string out;
 if(BCryptOpenAlgorithmProvider(&a,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return {};
 DWORD bytes=0,ret=0;
 if(BCryptGetProperty(a,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&bytes),sizeof(bytes),&ret,0)>=0){
  std::vector<UCHAR> storage(bytes);
  if(BCryptCreateHash(a,&h,storage.data(),bytes,nullptr,0,0)>=0){
   if(BCryptHashData(h,static_cast<PUCHAR>(const_cast<void*>(data)),static_cast<ULONG>(size),0)>=0&&BCryptFinishHash(h,result,32,0)>=0){
    const char hex[]="0123456789abcdef";for(auto x:result){out+=hex[x>>4];out+=hex[x&15];}
   }BCryptDestroyHash(h);
  }
 }BCryptCloseAlgorithmProvider(a,0);return out;
}
void InitPipeline(device* dev,pipeline_layout,uint32_t n,const pipeline_subobject* objs,pipeline p){
 if(inside||dev->get_api()!=device_api::d3d11)return;
 for(uint32_t i=0;i<n;i++){
  auto type=objs[i].type;
  if((type!=pipeline_subobject_type::compute_shader&&type!=pipeline_subobject_type::pixel_shader)||objs[i].count!=1||!objs[i].data)continue;
  const auto& sd=*static_cast<const shader_desc*>(objs[i].data);
  if(type==pipeline_subobject_type::compute_shader&&sd.code_size==11556&&sha256(sd.code,sd.code_size)==taaHash){std::scoped_lock guard(lock);targets.insert(p.handle);log("[HeatDLAA] Captured driving TAA CS_12B6F754 identified.");}
  else if(activeMode==1&&type==pipeline_subobject_type::pixel_shader){
   auto hash=sha256(sd.code,sd.code_size);std::scoped_lock guard(lock);
   if(hash==tmHash){tonemapTargets.insert(p.handle);log("[HeatSR] Tonemap identified.");}
   if(hash==finalHash||hash==finalNativeHash){finalTargets.insert(p.handle);log("[HeatSR] Final compositor identified.");}
  }
 }
}
void DestroyPipeline(device*,pipeline p){std::scoped_lock guard(lock);targets.erase(p.handle);tonemapTargets.erase(p.handle);finalTargets.erase(p.handle);}
bool Dispatch(command_list* cmd,uint32_t x,uint32_t y,uint32_t z){
 if(inside||fault||emergency||cmd->get_device()->get_api()!=device_api::d3d11||z!=1)return false;
 auto* c=reinterpret_cast<ID3D11DeviceContext*>(cmd->get_native());
 if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
 Microsoft::WRL::ComPtr<ID3D11ComputeShader> cs;c->CSGetShader(&cs,nullptr,nullptr);
 {std::scoped_lock guard(lock);if(!cs||!targets.count(reinterpret_cast<uint64_t>(cs.Get())))return false;}
 ++matches;
 Guard guard;
 const auto now=GetTickCount64();
 DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);
 if(pid==GetCurrentProcessId()&&(GetAsyncKeyState(VK_F9)&0x8000)){emergency=true;log("[HeatDLAA] F9 emergency off until restart.");return false;}
 if(!enabled.load()){lastEnabled=false;if(activeMode==1){HeatFinal::instance().pending=false;srChainSeen=false;srTonemapResource.Reset();}return false;}
 // Captured shader has 8x8 threads. Only evaluate a full-size dispatch.
 { Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> v;c->CSGetShaderResources(3,1,&v);if(!v)return false;Microsoft::WRL::ComPtr<ID3D11Resource> r;v->GetResource(&r);Microsoft::WRL::ComPtr<ID3D11Texture2D> t;if(FAILED(r.As(&t)))return false;D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);if(x!=(d.Width+7)/8||y!=(d.Height+7)/8)return false; }
 auto& backend=HeatShadow::instance();
 if(!lastEnabled||now-lastTarget>250){backend.forceHistoryReset=true;backend.haveK=false;backend.passIndex=0;}
 lastTarget=now;lastEnabled=true;backend.forceStall=exactJitter.load();
 bool issued=false;
 if(activeMode==1){
  auto& sr=HeatFinal::instance();
  try{
   if(sr.pending&&srChainSeen&&++srArmedMisses>2)throw std::runtime_error("final compositor missing on successive TAA passes");
   sr.pending=false;srTonemapResource.Reset();
   Microsoft::WRL::ComPtr<ID3D11DeviceContext1> c1;HeatShadow::check(c->QueryInterface(IID_PPV_ARGS(&c1)),"SR context1");
   sr.capture(c1.Get());srCapturedAt=now;++srTaa;
   if(srTaa==1)log("[HeatSR] TAA inputs captured "+std::to_string(sr.width)+"x"+std::to_string(sr.height)+"; observing native output chain.");
   if(!srChainSeen)return false;
   c->Dispatch(x,y,z);issued=true;sr.rawAfterTaa(c1.Get());
  }catch(const std::exception& e){fault=true;sr.pending=false;log(std::string("[HeatSR] FAIL: ")+e.what());}
  catch(...){fault=true;sr.pending=false;log("[HeatSR] FAIL: unknown capture exception");}
  return issued;
 }
 try{
  Microsoft::WRL::ComPtr<ID3D11Device> d;c->GetDevice(&d);
  if(backend.device&&backend.device.Get()!=d.Get())throw std::runtime_error("device changed; restart required");
  auto result=backend.run(c,dataDir);++evaluated;
  if(!result.empty())log("[HeatDLAA] "+result);
  c->Dispatch(x,y,z);issued=true;
  if(backend.display(c)){++replaced;if(replaced==1||replaced%600==0)log("[HeatDLAA] DLAA output copied: "+HeatShadow::lastDisplayDiag());}
 }catch(const std::exception& e){fault=true;backend.failed=true;log(std::string("[HeatDLAA] FAIL, stock TAA retained: ")+e.what());}
 catch(...){fault=true;backend.failed=true;log("[HeatDLAA] FAIL, stock TAA retained: unknown exception");}
 return issued;
}
template<class Draw> bool FinalDraw(command_list* cmd,uint32_t count,uint32_t instances,Draw draw){
 if(inside||activeMode!=1||!enabled||fault||emergency||count<3||count>6||instances!=1||cmd->get_device()->get_api()!=device_api::d3d11)return false;
 auto& sr=HeatFinal::instance();
 if(!sr.pending||GetTickCount64()-srCapturedAt>2000)return false;
 auto* c=reinterpret_cast<ID3D11DeviceContext*>(cmd->get_native());
 if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
 Microsoft::WRL::ComPtr<ID3D11PixelShader> ps;c->PSGetShader(&ps,nullptr,nullptr);
 bool tm=false,final=false;
 {std::scoped_lock guard(lock);auto h=reinterpret_cast<uint64_t>(ps.Get());tm=tonemapTargets.count(h)!=0;final=finalTargets.count(h)!=0;}
 if(!tm&&!final)return false;
 Guard guard;bool issued=false;
 try{
  Microsoft::WRL::ComPtr<ID3D11DeviceContext1> c1;HeatShadow::check(c->QueryInterface(IID_PPV_ARGS(&c1)),"SR final context1");
  if(tm){
   Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rt;c->OMGetRenderTargets(1,&rt,nullptr);
   if(!rt)return false;
   auto td=HeatFinal::Bridge::describe(rt.Get());
   if(td.Width!=sr.width||td.Height!=sr.height||(td.Format!=DXGI_FORMAT_R10G10B10A2_TYPELESS&&td.Format!=DXGI_FORMAT_R10G10B10A2_UNORM))return false;
   srTonemapResource.Reset();rt->GetResource(&srTonemapResource);++srTonemap;
   return false;
  }
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> in;c->PSGetShaderResources(0,1,&in);
  Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rt;c->OMGetRenderTargets(1,&rt,nullptr);
  if(!in||!rt||!srTonemapResource)return false;
  Microsoft::WRL::ComPtr<ID3D11Resource> input;in->GetResource(&input);
  if(input.Get()!=srTonemapResource.Get())return false;
  auto id=HeatFinal::Bridge::describe(in.Get()),od=HeatFinal::Bridge::describe(rt.Get());
  if(id.Width!=sr.width||id.Height!=sr.height||od.Width<=sr.width||od.Height<=sr.height)return false;
  if(std::abs(float(sr.width)/od.Width-2.0f/3.0f)>.025f||std::abs(float(sr.height)/od.Height-2.0f/3.0f)>.025f)return false;
  ++srFinal;srArmedMisses=0;
  if(!srChainSeen){
   srChainSeen=true;sr.pending=false;log("[HeatSR] Verified tonemap -> final compositor "+std::to_string(sr.width)+"x"+std::to_string(sr.height)+" -> "+std::to_string(od.Width)+"x"+std::to_string(od.Height));return false;
  }
  auto result=sr.compose(c1.Get(),dataDir,[&](){draw(c);issued=true;});
  if(issued){++evaluated;++replaced;}
  if(!result.empty()&&result!="SKIP")log("[HeatSR] "+result);
 }catch(const std::exception& e){fault=true;sr.pending=false;log(std::string("[HeatSR] FAIL: ")+e.what());}
 catch(...){fault=true;sr.pending=false;log("[HeatSR] FAIL: unknown compose exception");}
 return issued;
}
bool DrawEvent(command_list* cmd,uint32_t n,uint32_t i,uint32_t first,uint32_t fi){
 return FinalDraw(cmd,n,i,[&](ID3D11DeviceContext* c){c->DrawInstanced(n,i,first,fi);});
}
bool DrawIndexedEvent(command_list* cmd,uint32_t n,uint32_t i,uint32_t first,int32_t base,uint32_t fi){
 return FinalDraw(cmd,n,i,[&](ID3D11DeviceContext* c){c->DrawIndexedInstanced(n,i,first,base,fi);});
}
void DestroyDevice(device* dev){
 if(dev->get_api()!=device_api::d3d11)return;
 auto& b=HeatShadow::instance();
 if(b.device.Get()==reinterpret_cast<ID3D11Device*>(dev->get_native())){b.shutdown();b=HeatShadow::Backend{};lastEnabled=false;HeatFinal::instance()=HeatFinal::Bridge{};srChainSeen=false;srTonemapResource.Reset();}
}
void Overlay(effect_runtime*){
 ImGui::TextUnformatted("NFS Heat DLAA / DLSS Quality alpha - experimental");
 if(ImGui::Combo("Mode (restart required)",&selectedMode,"DLAA (100% scale)\0DLSS Quality (67% scale)\0"))reshade::set_config_value(nullptr,section,"Mode",selectedMode);
 ImGui::Text("Active mode: %s",activeMode==1?"DLSS Quality":"DLAA");
 bool v=enabled.load();if(ImGui::Checkbox("Enable reconstruction (live)",&v)){enabled=v;reshade::set_config_value(nullptr,section,"Enabled",v);}
 bool j=exactJitter.load();if(ImGui::Checkbox("Exact jitter readback (diagnostic, slower)",&j)){exactJitter=j;reshade::set_config_value(nullptr,section,"ExactJitter",j);}
 ImGui::Text("TAA matches: %u | Evaluated: %u | Replaced: %u",matches.load(),evaluated.load(),replaced.load());
 if(activeMode==1)ImGui::Text("SR TAA: %u | Tonemap: %u | Final: %u",srTaa.load(),srTonemap.load(),srFinal.load());
 ImGui::TextUnformatted(emergency?"Emergency disabled (restart)":fault?"Reconstruction error: stock next frame (see ReShade.log)":activeMode==1?"TAA and approximately 67% scale. Set resolution before launch.":"TAA and 100% scale required.");
 ImGui::TextUnformatted("F9 emergency off. No Neural Rendering.");
}
}
extern "C" __declspec(dllexport) const char* NAME="NFS Heat DLAA Companion";
extern "C" __declspec(dllexport) const char* DESCRIPTION="Native pre-TAA DLAA via official NGX, independent of Vector Motion Blur.";
extern "C" __declspec(dllexport) bool AddonInit(HMODULE addon,HMODULE reshade_module){
 if(!reshade::register_addon(addon,reshade_module))return false;
 wchar_t exe[32768]{};GetModuleFileNameW(nullptr,exe,32768);const wchar_t* base=wcsrchr(exe,L'\\');base=base?base+1:exe;
 if(_wcsicmp(base,L"NeedForSpeedHeat.exe")!=0){reshade::unregister_addon(addon,reshade_module);return false;}
 try{auto path=std::filesystem::path(exe).parent_path()/L"HeatNGX";std::filesystem::create_directories(path);dataDir=path.wstring();}
 catch(...){reshade::unregister_addon(addon,reshade_module);return false;}
 bool v=false,j=false;reshade::get_config_value(nullptr,section,"Enabled",v);reshade::get_config_value(nullptr,section,"ExactJitter",j);enabled=v;exactJitter=j;reshade::get_config_value(nullptr,section,"Mode",selectedMode);activeMode=selectedMode=std::clamp(selectedMode,0,1);
 reshade::register_event<Event::init_pipeline>(InitPipeline);reshade::register_event<Event::destroy_pipeline>(DestroyPipeline);
 reshade::register_event<Event::dispatch>(Dispatch);reshade::register_event<Event::destroy_device>(DestroyDevice);
 if(activeMode==1){reshade::register_event<Event::draw>(DrawEvent);reshade::register_event<Event::draw_indexed>(DrawIndexedEvent);}
 reshade::register_overlay("NFS Heat DLAA Companion",Overlay);log("[HeatDLAA] Companion initialized; waiting for verified TAA pass.");return true;
}
extern "C" __declspec(dllexport) void AddonUninit(HMODULE addon,HMODULE reshade_module){
 if(activeMode==1){reshade::unregister_event<Event::draw>(DrawEvent);reshade::unregister_event<Event::draw_indexed>(DrawIndexedEvent);}
 reshade::unregister_overlay("NFS Heat DLAA Companion",Overlay);reshade::unregister_event<Event::dispatch>(Dispatch);
 reshade::unregister_event<Event::init_pipeline>(InitPipeline);reshade::unregister_event<Event::destroy_pipeline>(DestroyPipeline);reshade::unregister_event<Event::destroy_device>(DestroyDevice);
 HeatShadow::instance().shutdown();HeatFinal::instance()=HeatFinal::Bridge{};srTonemapResource.Reset();targets.clear();tonemapTargets.clear();finalTargets.clear();reshade::unregister_addon(addon,reshade_module);
}
