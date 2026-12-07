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
#include "HeatPostFX.h"
using namespace reshade::api;
using Event=reshade::addon_event;
namespace {
constexpr char section[]="NFSHeatDLAA";
constexpr char taaHash[]="7fe6a999adba33b288fee8a16285266d4b08fc8963ac026430afb418c9c3d837";
std::mutex lock;
std::unordered_set<uint64_t> targets,tonemapTargets,finalTargets,aoTargets;
constexpr char aoHash[]="46f64066a459c7f8791ef1b3fa6b7adf5dc536e95e8608e3e349c66935566f03";
HeatPostFX::Patch postFX;
std::atomic<int> grain{0},sharp{0},ao{100},aoRadius{100};
std::atomic<unsigned> grainDraws{0},sharpDraws{0},aoDraws{0},postSkips{0};
std::atomic<bool> postFault{false};
constexpr char tmHash[]="6a05f85f0a95fc9d66f82bba02e121376342da4f8d6a3e60c8cde4236fadb394";
constexpr char finalHash[]="154d83ae0a470897c15fb631fe4773951174cb00b37c96f9fe2fcf088f81c86b";
constexpr char finalNativeHash[]="05be27d52d01a67d99d09872100014921b9f050a25831440545150cad953d1b3";
int selectedMode=0,activeMode=0;
std::atomic<unsigned> srTaa{0},srTonemap{0},srFinal{0},srSkippedScale{0};
std::atomic<uint64_t> screenDims{0},lastInputDims{0};
uint64_t srOutputDims=0;
unsigned srTraceTonemap=0,srTraceFinal=0;
uint64_t dims(UINT w,UINT h){return (uint64_t(w)<<32)|h;}
std::string dimsText(uint64_t d){return std::to_string(d>>32)+"x"+std::to_string(uint32_t(d));}
bool qualityScale(UINT w,UINT h,uint64_t out){
 UINT ow=UINT(out>>32),oh=UINT(out);
 return ow>w&&oh>h&&std::abs(float(w)/ow-2.0f/3.0f)<=.025f&&std::abs(float(h)/oh-2.0f/3.0f)<=.025f;
}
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
void InitSwapchain(swapchain* sc,bool){
 if(sc->get_device()->get_api()!=device_api::d3d11||!sc->get_hwnd()||!sc->get_back_buffer_count())return;
 auto desc=sc->get_device()->get_resource_desc(sc->get_back_buffer(0));
 auto d=dims(desc.texture.width,desc.texture.height);
 if(d&&screenDims.exchange(d)!=d)log("[HeatSR] Output swapchain "+dimsText(d));
}
void DestroySwapchain(swapchain* sc,bool){
 if(sc->get_device()->get_api()==device_api::d3d11&&sc->get_hwnd())screenDims=0;
}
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
  else if(type==pipeline_subobject_type::compute_shader&&sd.code_size==15092&&sha256(sd.code,sd.code_size)==aoHash){std::scoped_lock guard(lock);aoTargets.insert(p.handle);log("[HeatPostFX] Native AO generator identified.");}
  else if(type==pipeline_subobject_type::pixel_shader&&(sd.code_size==3640||activeMode==1)){
   auto hash=sha256(sd.code,sd.code_size);std::scoped_lock guard(lock);
   if(hash==tmHash){tonemapTargets.insert(p.handle);log("[HeatSR] Tonemap identified.");}
   if(hash==finalHash||hash==finalNativeHash){finalTargets.insert(p.handle);log("[HeatSR] Final compositor identified.");}
  }
 }
}
void DestroyPipeline(device*,pipeline p){std::scoped_lock guard(lock);targets.erase(p.handle);tonemapTargets.erase(p.handle);finalTargets.erase(p.handle);aoTargets.erase(p.handle);}
template<class Issue> bool PostOverride(ID3D11DeviceContext* c,HeatPostFX::Kind kind,int percent,std::atomic<unsigned>& counter,Issue issue){
 int radius=kind==HeatPostFX::Kind::AO?aoRadius.load():100;
 if(postFault||(percent==100&&radius==100))return false;
 try{
  bool changed=postFX.apply(c,kind,percent,issue,radius);
  if(changed){if(++counter==1)log("[HeatPostFX] Native override applied, kind="+std::to_string(static_cast<unsigned>(kind)));}
  else if(++postSkips==1)log("[HeatPostFX] Override skipped: unsupported constant window or GPU resource creation.");
  return changed;
 }catch(const std::exception& e){postFault=true;log(std::string("[HeatPostFX] Overrides suspended: ")+e.what());}
 catch(...){postFault=true;log("[HeatPostFX] Overrides suspended: exception.");}
 return false;
}
bool Dispatch(command_list* cmd,uint32_t x,uint32_t y,uint32_t z){
 if(inside||cmd->get_device()->get_api()!=device_api::d3d11||z!=1)return false;
 auto* c=reinterpret_cast<ID3D11DeviceContext*>(cmd->get_native());
 if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
 Microsoft::WRL::ComPtr<ID3D11ComputeShader> cs;c->CSGetShader(&cs,nullptr,nullptr);
 bool isAO=false;
 {std::scoped_lock guard(lock);auto h=reinterpret_cast<uint64_t>(cs.Get());if(!cs)return false;isAO=aoTargets.count(h)!=0;if(!isAO&&!targets.count(h))return false;}
 Guard guard;
 if(isAO)return PostOverride(c,HeatPostFX::Kind::AO,ao.load(),aoDraws,[&]{c->Dispatch(x,y,z);});
 ++matches;
 auto stockTAA=[&]{return PostOverride(c,HeatPostFX::Kind::Sharpen,sharp.load(),sharpDraws,[&]{c->Dispatch(x,y,z);});};
 if(fault||emergency)return stockTAA();
 const auto now=GetTickCount64();
 DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);
 if(pid==GetCurrentProcessId()&&(GetAsyncKeyState(VK_F9)&0x8000)){emergency=true;log("[HeatDLAA] F9 emergency off until restart.");return stockTAA();}
 if(!enabled.load()){lastEnabled=false;if(activeMode==1){HeatFinal::instance().pending=false;srChainSeen=false;srTonemapResource.Reset();}return stockTAA();}
 // Captured shader has 8x8 threads. Only evaluate a full-size dispatch.
 D3D11_TEXTURE2D_DESC inputDesc{};
 { Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> v;c->CSGetShaderResources(3,1,&v);if(!v)return stockTAA();Microsoft::WRL::ComPtr<ID3D11Resource> r;v->GetResource(&r);Microsoft::WRL::ComPtr<ID3D11Texture2D> t;if(FAILED(r.As(&t)))return stockTAA();t->GetDesc(&inputDesc);if(x!=(inputDesc.Width+7)/8||y!=(inputDesc.Height+7)/8)return stockTAA(); }
 if(activeMode==1){
  auto in=dims(inputDesc.Width,inputDesc.Height);
  auto out=screenDims.load();
  if(lastInputDims.exchange(in)!=in)log("[HeatSR] TAA input "+dimsText(in)+" / swapchain "+dimsText(out));
  if(!qualityScale(inputDesc.Width,inputDesc.Height,out)){
   ++srSkippedScale;return stockTAA();
  }
 }
 auto& backend=HeatShadow::instance();
 if(!lastEnabled||now-lastTarget>250){backend.forceHistoryReset=true;backend.haveK=false;backend.passIndex=0;}
 lastTarget=now;lastEnabled=true;backend.forceStall=exactJitter.load();
 bool issued=false;
 if(activeMode==1){
  auto& sr=HeatFinal::instance();
  try{
   auto out=screenDims.load();
   Microsoft::WRL::ComPtr<ID3D11Device> dev;c->GetDevice(&dev);
   if(sr.device&&(sr.width!=inputDesc.Width||sr.height!=inputDesc.Height||srOutputDims!=out||sr.device.Get()!=dev.Get())){
    log("[HeatSR] Rebuilding resources for "+dimsText(dims(inputDesc.Width,inputDesc.Height))+" -> "+dimsText(out));
    backend.shutdown();backend=HeatShadow::Backend{};
    sr=HeatFinal::Bridge{};srChainSeen=false;srArmedMisses=0;
   }
   srOutputDims=out;
   if(sr.pending&&srChainSeen&&++srArmedMisses>2){
    log("[HeatSR] Compositor chain lost; returning to observation.");
    srChainSeen=false;srArmedMisses=0;backend.forceHistoryReset=true;backend.haveK=false;backend.passIndex=0;
   }
   sr.pending=false;srTonemapResource.Reset();
   Microsoft::WRL::ComPtr<ID3D11DeviceContext1> c1;HeatShadow::check(c->QueryInterface(IID_PPV_ARGS(&c1)),"SR context1");
   sr.capture(c1.Get());srCapturedAt=now;++srTaa;
   if(sr.captures==1)log("[HeatSR] Quality inputs captured "+std::to_string(sr.width)+"x"+std::to_string(sr.height)+"; observing native output chain.");
   if(!srChainSeen)return stockTAA();
   c->Dispatch(x,y,z);issued=true;sr.rawAfterTaa(c1.Get());
  }catch(const std::exception& e){fault=true;sr.pending=false;log(std::string("[HeatSR] FAIL: ")+e.what());}
  catch(...){fault=true;sr.pending=false;log("[HeatSR] FAIL: unknown capture exception");}
  return issued||stockTAA();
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
 return issued||stockTAA();
}
template<class Draw> bool FinalDraw(command_list* cmd,uint32_t count,uint32_t instances,Draw draw){
 if(inside||activeMode!=1||!enabled||fault||emergency||count<3||count>6||instances!=1||cmd->get_device()->get_api()!=device_api::d3d11)return false;
 auto& sr=HeatFinal::instance();
 if(!sr.pending||GetTickCount64()-srCapturedAt>2000)return false;
 if(screenDims.load()!=srOutputDims){sr.pending=false;srChainSeen=false;return false;}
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
   if(srTraceTonemap++<12)log("[HeatSR] Tonemap target "+dimsText(dims(td.Width,td.Height))+" fmt="+std::to_string(td.Format));
   if(td.Width!=sr.width||td.Height!=sr.height||(td.Format!=DXGI_FORMAT_R10G10B10A2_TYPELESS&&td.Format!=DXGI_FORMAT_R10G10B10A2_UNORM))return false;
   srTonemapResource.Reset();rt->GetResource(&srTonemapResource);++srTonemap;
   return false;
  }
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> in;c->PSGetShaderResources(0,1,&in);
  Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rt;c->OMGetRenderTargets(1,&rt,nullptr);
  if(!in||!rt)return false;
  Microsoft::WRL::ComPtr<ID3D11Resource> input;in->GetResource(&input);
  auto id=HeatFinal::Bridge::describe(in.Get()),od=HeatFinal::Bridge::describe(rt.Get());
  bool linked=srTonemapResource&&input.Get()==srTonemapResource.Get();
  if(srTraceFinal++<20)log("[HeatSR] Final candidate "+dimsText(dims(id.Width,id.Height))+" -> "+dimsText(dims(od.Width,od.Height))+" tonemapMatch="+std::to_string(linked)+" fmt="+std::to_string(id.Format));
  if(!linked||dims(od.Width,od.Height)!=srOutputDims)return false;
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
template<class Draw> bool GrainDraw(command_list* cmd,uint32_t count,uint32_t instances,Draw draw){
 if(inside||grain==100||postFault||count<3||count>6||instances!=1||cmd->get_device()->get_api()!=device_api::d3d11)return false;
 auto* c=reinterpret_cast<ID3D11DeviceContext*>(cmd->get_native());if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
 Microsoft::WRL::ComPtr<ID3D11PixelShader> ps;c->PSGetShader(&ps,nullptr,nullptr);
 {std::scoped_lock guard(lock);if(!ps||!tonemapTargets.count(reinterpret_cast<uint64_t>(ps.Get())))return false;}
 Guard guard;
 return PostOverride(c,HeatPostFX::Kind::Grain,grain.load(),grainDraws,[&]{draw(c);});
}
bool DrawEvent(command_list* cmd,uint32_t n,uint32_t i,uint32_t first,uint32_t fi){
 auto draw=[&](ID3D11DeviceContext* c){c->DrawInstanced(n,i,first,fi);};return FinalDraw(cmd,n,i,draw)||GrainDraw(cmd,n,i,draw);
}
bool DrawIndexedEvent(command_list* cmd,uint32_t n,uint32_t i,uint32_t first,int32_t base,uint32_t fi){
 auto draw=[&](ID3D11DeviceContext* c){c->DrawIndexedInstanced(n,i,first,base,fi);};return FinalDraw(cmd,n,i,draw)||GrainDraw(cmd,n,i,draw);
}
void DestroyDevice(device* dev){
 if(dev->get_api()!=device_api::d3d11)return;
 if(postFX.device.Get()==reinterpret_cast<ID3D11Device*>(dev->get_native()))postFX=HeatPostFX::Patch{};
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
 if(activeMode==1){
  ImGui::Text("SR TAA: %u | Tonemap: %u | Final: %u",srTaa.load(),srTonemap.load(),srFinal.load());
  ImGui::Text("Input %s / Output %s",dimsText(lastInputDims.load()).c_str(),dimsText(screenDims.load()).c_str());
  ImGui::Text("Skipped scale: %u",srSkippedScale.load());
 }
 ImGui::TextUnformatted(emergency?"Emergency disabled (restart)":fault?"Reconstruction error: stock next frame (see ReShade.log)":activeMode==1?"TAA and approximately 67% scale. Set resolution before launch.":"TAA and 100% scale required.");
 ImGui::TextUnformatted("F9 emergency off (reconstruction only). No Neural Rendering.");
 ImGui::Separator();
 ImGui::TextUnformatted("Native post-processing (live; 100% = stock)");
 auto slider=[&](const char* label,const char* key,std::atomic<int>& setting,int max){int n=setting.load();if(ImGui::SliderInt(label,&n,0,max,"%d%%")){setting=n;reshade::set_config_value(nullptr,section,key,n);}};
 slider("Film grain","FilmGrain",grain,100);slider("Stock TAA sharpening","StockSharpening",sharp,200);
 slider("Native AO intensity (experimental)","AOIntensity",ao,200);
 int radius=aoRadius.load();if(ImGui::SliderInt("Native AO sample radius (experimental)",&radius,50,150,"%d%%")){aoRadius=radius;reshade::set_config_value(nullptr,section,"AORadius",radius);}
 ImGui::Text("Patched draws: grain %u | sharpening %u | AO %u",grainDraws.load(),sharpDraws.load(),aoDraws.load());
 ImGui::Text("Skipped overrides: %u",postSkips.load());
 if(postFault)ImGui::TextUnformatted("PostFX suspended after exception; restart.");
 ImGui::TextUnformatted("DLAA bypasses TAA sharpening. Clarity filter not mapped.");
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
 int p=0;reshade::get_config_value(nullptr,section,"FilmGrain",p);grain=std::clamp(p,0,100);p=0;reshade::get_config_value(nullptr,section,"StockSharpening",p);sharp=std::clamp(p,0,200);p=100;reshade::get_config_value(nullptr,section,"AOIntensity",p);ao=std::clamp(p,0,200);p=100;reshade::get_config_value(nullptr,section,"AORadius",p);aoRadius=std::clamp(p,50,150);
 reshade::register_event<Event::init_pipeline>(InitPipeline);reshade::register_event<Event::destroy_pipeline>(DestroyPipeline);
 reshade::register_event<Event::dispatch>(Dispatch);reshade::register_event<Event::destroy_device>(DestroyDevice);
 if(activeMode==1){reshade::register_event<Event::init_swapchain>(InitSwapchain);reshade::register_event<Event::destroy_swapchain>(DestroySwapchain);}
 reshade::register_event<Event::draw>(DrawEvent);reshade::register_event<Event::draw_indexed>(DrawIndexedEvent);
 reshade::register_overlay("NFS Heat DLAA Companion",Overlay);log("[HeatDLAA] Companion initialized; waiting for verified TAA pass.");return true;
}
extern "C" __declspec(dllexport) void AddonUninit(HMODULE addon,HMODULE reshade_module){
 if(activeMode==1){reshade::unregister_event<Event::init_swapchain>(InitSwapchain);reshade::unregister_event<Event::destroy_swapchain>(DestroySwapchain);}
 reshade::unregister_event<Event::draw>(DrawEvent);reshade::unregister_event<Event::draw_indexed>(DrawIndexedEvent);
 reshade::unregister_overlay("NFS Heat DLAA Companion",Overlay);reshade::unregister_event<Event::dispatch>(Dispatch);
 reshade::unregister_event<Event::init_pipeline>(InitPipeline);reshade::unregister_event<Event::destroy_pipeline>(DestroyPipeline);reshade::unregister_event<Event::destroy_device>(DestroyDevice);
 HeatShadow::instance().shutdown();HeatFinal::instance()=HeatFinal::Bridge{};srTonemapResource.Reset();targets.clear();tonemapTargets.clear();finalTargets.clear();aoTargets.clear();postFX=HeatPostFX::Patch{};reshade::unregister_addon(addon,reshade_module);
}
