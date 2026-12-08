// Read-only native post-processing probe. No shader or buffer modifications.
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <imgui.h>
#include <include/reshade.hpp>
using namespace reshade::api;
using Event=reshade::addon_event;
using Microsoft::WRL::ComPtr;
namespace {
struct Shader{std::vector<unsigned char> bytes;uint32_t crc=0;bool cs=false;};
std::mutex lock;
std::unordered_map<uint64_t,Shader> shaders;
std::unordered_set<uint64_t> seen;
size_t bytesStored=0;
constexpr size_t budget=128ull*1024*1024;
std::filesystem::path root,folder;
ULONGLONG begin=0,end=0;
unsigned captures=0,serial=0;
thread_local bool inside=false;
struct Guard{Guard(){inside=true;}~Guard(){inside=false;}};
uint32_t crc32(const void* data,size_t n){uint32_t c=~0u;auto p=static_cast<const unsigned char*>(data);for(size_t i=0;i<n;i++){c^=p[i];for(int j=0;j<8;j++)c=(c>>1)^(0xEDB88320u&(0u-(c&1u)));}return ~c;}
void InitPipeline(device* d,pipeline_layout,uint32_t n,const pipeline_subobject* objs,pipeline p){
 if(inside||d->get_api()!=device_api::d3d11)return;
 std::scoped_lock g(lock);
 for(uint32_t i=0;i<n;i++){
  bool cs=objs[i].type==pipeline_subobject_type::compute_shader;
  if(!cs&&objs[i].type!=pipeline_subobject_type::pixel_shader)continue;
  if(objs[i].count!=1||!objs[i].data)continue;
  const auto& s=*static_cast<const shader_desc*>(objs[i].data);
  if(!s.code||!s.code_size||s.code_size>1024*1024||bytesStored+s.code_size>budget)continue;
  if(shaders.count(p.handle))continue;
  Shader sh;auto b=static_cast<const unsigned char*>(s.code);sh.bytes.assign(b,b+s.code_size);sh.crc=crc32(b,s.code_size);sh.cs=cs;
  bytesStored+=sh.bytes.size();shaders.emplace(p.handle,std::move(sh));
 }
}
void DestroyPipeline(device*,pipeline p){std::scoped_lock g(lock);auto i=shaders.find(p.handle);if(i!=shaders.end()){bytesStored-=i->second.bytes.size();shaders.erase(i);}}
void tex(std::ostream& out,ID3D11View* view){
 if(!view){out<<" none";return;}
 ComPtr<ID3D11ShaderResourceView> srv;ComPtr<ID3D11UnorderedAccessView> uav;ComPtr<ID3D11RenderTargetView> rtv;
 if(SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&srv)))){D3D11_SHADER_RESOURCE_VIEW_DESC d{};srv->GetDesc(&d);out<<" viewfmt="<<d.Format;}
 else if(SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&uav)))){D3D11_UNORDERED_ACCESS_VIEW_DESC d{};uav->GetDesc(&d);out<<" viewfmt="<<d.Format;}
 else if(SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&rtv)))){D3D11_RENDER_TARGET_VIEW_DESC d{};rtv->GetDesc(&d);out<<" viewfmt="<<d.Format;}
 ComPtr<ID3D11Resource> r;view->GetResource(&r);out<<" resource="<<r.Get();ComPtr<ID3D11Texture2D> t;
 if(SUCCEEDED(r.As(&t))){D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);out<<" "<<d.Width<<"x"<<d.Height<<" fmt="<<d.Format<<" mips="<<d.MipLevels<<" array="<<d.ArraySize;}
 else out<<" non-2D";
}
void capture(command_list* cmd,bool cs,uint32_t a,uint32_t b,uint32_t z){
 if(inside||cmd->get_device()->get_api()!=device_api::d3d11)return;
 std::scoped_lock g(lock);
 auto now=GetTickCount64();if(!begin||now<begin||now>end||captures>=160)return;
 auto* c=reinterpret_cast<ID3D11DeviceContext*>(cmd->get_native());
 if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return;
 uint64_t handle=0;
 if(cs){ComPtr<ID3D11ComputeShader> s;c->CSGetShader(&s,nullptr,nullptr);handle=reinterpret_cast<uint64_t>(s.Get());}
 else{ComPtr<ID3D11PixelShader> s;c->PSGetShader(&s,nullptr,nullptr);handle=reinterpret_cast<uint64_t>(s.Get());}
 auto it=shaders.find(handle);if(it==shaders.end()||it->second.cs!=cs)return;
 const auto& sh=it->second;
 uint64_t key=(uint64_t(sh.crc)<<32)|(uint64_t(sh.bytes.size())<<1)|uint64_t(cs);
 if(!seen.insert(key).second)return;
 Guard guard;
 try {
  char name[100];snprintf(name,sizeof(name),"%s_%08X_%zu",cs?"CS":"PS",sh.crc,sh.bytes.size());
  auto stem=folder/name;
  std::ofstream bytecode(stem.string()+".cso",std::ios::binary);bytecode.write(reinterpret_cast<const char*>(sh.bytes.data()),sh.bytes.size());
  ComPtr<ID3DBlob> asmBlob;if(SUCCEEDED(D3DDisassemble(sh.bytes.data(),sh.bytes.size(),0,nullptr,&asmBlob))){
   std::ofstream f(stem.string()+".asm",std::ios::binary);f.write(static_cast<const char*>(asmBlob->GetBufferPointer()),asmBlob->GetBufferSize());
  }
  std::ofstream meta(stem.string()+".txt");meta<<"stage="<<(cs?"CS":"PS")<<" work="<<a<<","<<b<<","<<z<<"\n";
  UINT viewportCount=1;D3D11_VIEWPORT vp{};c->RSGetViewports(&viewportCount,&vp);if(viewportCount)meta<<"viewport="<<vp.Width<<"x"<<vp.Height<<"\n";
  if(sh.crc==0x55409C98||sh.crc==0xAF5BCF70||sh.crc==0x12B6F754||sh.crc==0x2C028EF1||sh.crc==0x17C5D9E4)meta<<"Heat candidate CRC match (verify bytes and bindings before patching)\n";
  if(cs){for(UINT i=0;i<8;++i){ComPtr<ID3D11UnorderedAccessView> v;c->CSGetUnorderedAccessViews(i,1,&v);if(v){meta<<"u"<<i;tex(meta,v.Get());meta<<"\n";}}}
  else{ComPtr<ID3D11RenderTargetView> v;c->OMGetRenderTargets(1,&v,nullptr);meta<<"rt0";tex(meta,v.Get());meta<<"\n";}
  for(UINT i=0;i<32;++i){ComPtr<ID3D11ShaderResourceView> v;if(cs)c->CSGetShaderResources(i,1,&v);else c->PSGetShaderResources(i,1,&v);if(v){meta<<"t"<<i;tex(meta,v.Get());meta<<"\n";}}
  ComPtr<ID3D11Device> dev;c->GetDevice(&dev);
  ComPtr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
  for(UINT i=0;i<14;++i){
   ComPtr<ID3D11Buffer> cb;UINT first=0,count=0;
   if(c1){if(cs)c1->CSGetConstantBuffers1(i,1,&cb,&first,&count);else c1->PSGetConstantBuffers1(i,1,&cb,&first,&count);}
   else{if(cs)c->CSGetConstantBuffers(i,1,&cb);else c->PSGetConstantBuffers(i,1,&cb);}
   if(!cb)continue;
   D3D11_BUFFER_DESC d{};cb->GetDesc(&d);
   meta<<"b"<<i<<" bytes="<<d.ByteWidth<<" first16="<<first<<" count16="<<count<<"\n";
   // D3D11.1 Frostbite binds subranges of 1 MiB ring buffers.
   // Capture only the active window, not the entire allocation.
   uint64_t offset=uint64_t(first)*16, length=count?uint64_t(count)*16:d.ByteWidth;
   if(!length||length>65536||offset+length>d.ByteWidth)continue;
   D3D11_BUFFER_DESC sd{};sd.ByteWidth=static_cast<UINT>(length);sd.Usage=D3D11_USAGE_STAGING;sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
   ComPtr<ID3D11Buffer> staging;if(FAILED(dev->CreateBuffer(&sd,nullptr,&staging)))continue;
   if(offset==0&&length==d.ByteWidth)c->CopyResource(staging.Get(),cb.Get());
   else{D3D11_BOX box{};box.left=static_cast<UINT>(offset);box.right=static_cast<UINT>(offset+length);box.bottom=box.back=1;c->CopySubresourceRegion(staging.Get(),0,0,0,0,cb.Get(),0,&box);}
   D3D11_MAPPED_SUBRESOURCE m{};
   if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m)))continue;
   std::vector<unsigned char> data(static_cast<size_t>(length));memcpy(data.data(),m.pData,data.size());c->Unmap(staging.Get(),0);
   std::ofstream raw(stem.string()+"_b"+std::to_string(i)+".bin",std::ios::binary);raw.write(reinterpret_cast<const char*>(data.data()),data.size());
  }
  ++captures;
 }catch(...){end=0;reshade::log::message(reshade::log::level::warning,"[PaybackProbe] Capture stopped on exception.");}
}
bool Draw(command_list* c,uint32_t v,uint32_t n,uint32_t,uint32_t){if(v>=3&&v<=6&&n==1)capture(c,false,v,n,0);return false;}
bool DrawIndexed(command_list* c,uint32_t v,uint32_t n,uint32_t,int32_t,uint32_t){if(v>=3&&v<=6&&n==1)capture(c,false,v,n,1);return false;}
bool Dispatch(command_list* c,uint32_t x,uint32_t y,uint32_t z){if(x>=4&&y>=4&&z==1)capture(c,true,x,y,z);return false;}
void Overlay(effect_runtime*){
 std::scoped_lock g(lock);
 ImGui::TextUnformatted("Read-only postFX / AO / reflection probe");
 ImGui::Text("Stored shader bytes: %zu | Captured passes: %u / 160",bytesStored,captures);
 ImGui::TextUnformatted("Close overlay after starting. Brief stutter is expected.");
 if(ImGui::Button("Capture next scene (1 sec delay)")){
  try{folder=root/(std::to_string(GetCurrentProcessId())+"-"+std::to_string(++serial));std::filesystem::create_directories(folder);seen.clear();captures=0;begin=GetTickCount64()+1000;end=begin+8000;}
  catch(...){begin=end=0;}
 }
 if(ImGui::Button("Stop capture"))begin=end=0;
 ImGui::TextUnformatted("Output: PaybackRenderTrace folder beside game EXE.");
 ImGui::TextUnformatted("No post-processing effect is modified by this tool.");
}
}
extern "C" __declspec(dllexport) const char* NAME="NFS Payback Render Probe";
extern "C" __declspec(dllexport) const char* DESCRIPTION="Bounded read-only DX11 post-processing shader and constant buffer capture.";
extern "C" __declspec(dllexport) bool AddonInit(HMODULE addon,HMODULE reshade_module){
 if(!reshade::register_addon(addon,reshade_module))return false;
 wchar_t exe[32768]{};GetModuleFileNameW(nullptr,exe,32768);const wchar_t* b=wcsrchr(exe,L'\\');b=b?b+1:exe;
 if(_wcsicmp(b,L"NeedForSpeedPayback.exe")!=0){reshade::unregister_addon(addon,reshade_module);return false;}
 root=std::filesystem::path(exe).parent_path()/L"PaybackRenderTrace";
 reshade::register_event<Event::init_pipeline>(InitPipeline);reshade::register_event<Event::destroy_pipeline>(DestroyPipeline);
 reshade::register_event<Event::draw>(Draw);reshade::register_event<Event::draw_indexed>(DrawIndexed);reshade::register_event<Event::dispatch>(Dispatch);
 reshade::register_overlay("NFS Payback Render Probe",Overlay);return true;
}
extern "C" __declspec(dllexport) void AddonUninit(HMODULE addon,HMODULE reshade_module){
 reshade::unregister_overlay("NFS Payback Render Probe",Overlay);
 reshade::unregister_event<Event::draw>(Draw);reshade::unregister_event<Event::draw_indexed>(DrawIndexed);reshade::unregister_event<Event::dispatch>(Dispatch);
 reshade::unregister_event<Event::init_pipeline>(InitPipeline);reshade::unregister_event<Event::destroy_pipeline>(DestroyPipeline);
 shaders.clear();seen.clear();reshade::unregister_addon(addon,reshade_module);
}
