#include <windows.h>
#include <d3d11.h>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <imgui.h>
#include <include/reshade.hpp>
#include <algorithm>
#include <cstdio>
#include <mutex>
#include <cstdint>
#include <cwchar>
#include "blur_default.inc"
#include "blur_alternate.inc"
namespace {
using namespace reshade::api;
using Event=reshade::addon_event;
constexpr char section[]="NFSHeatNative";
std::mutex mutex;
int intensity=150, samples=32, blur_length=65;
int rejection=50;
int silhouette=0, bright_trails=0;
int renderer_mode=1;
bool enabled=true, active=false;
int variant=2, active_variant=2;
bool alternate=false;
std::unordered_set<uint64_t> targets;
std::unordered_map<device*,ID3D11Buffer*> buffers;
std::unordered_map<command_list*,bool> bound;
unsigned live_draws=0;
thread_local bool inside_draw=false;
unsigned alternate_applied=0;
unsigned applied=0;
const void* code=nullptr; size_t code_size=0;
void log(const char* s){reshade::log::message(reshade::log::level::info,s);}
uint32_t crc32(const void* data,size_t n){
 uint32_t c=~0u;auto p=static_cast<const unsigned char*>(data);
 for(size_t i=0;i<n;i++){c^=p[i];for(int j=0;j<8;j++)c=(c>>1)^(0xEDB88320u&(0u-(c&1u)));}return ~c;
}
void InitPipeline(device* dev,pipeline_layout,uint32_t count,const pipeline_subobject* objects,pipeline p){
 if(dev->get_api()!=device_api::d3d11)return;
 std::scoped_lock lock(mutex);
 for(uint32_t i=0;i<count;i++){
  if(objects[i].type!=pipeline_subobject_type::pixel_shader||objects[i].count!=1||!objects[i].data)continue;
  const auto& s=*static_cast<const shader_desc*>(objects[i].data);
  if(!s.code)continue;
  if((s.code_size==sizeof(kBlurDefault)&&std::memcmp(s.code,kBlurDefault,sizeof(kBlurDefault))==0)||
     (s.code_size==sizeof(kBlurAlternate)&&std::memcmp(s.code,kBlurAlternate,sizeof(kBlurAlternate))==0)){
   targets.insert(p.handle);break;
  }
 }
}
void DestroyPipeline(device*,pipeline p){std::scoped_lock lock(mutex);targets.erase(p.handle);}
void BindPipeline(command_list* cmd,pipeline_stage stages,pipeline p){
 if(cmd->get_device()->get_api()!=device_api::d3d11)return;
 if((static_cast<uint32_t>(stages)&static_cast<uint32_t>(pipeline_stage::pixel_shader))==0)return;
 std::scoped_lock lock(mutex);bound[cmd]=targets.count(p.handle)!=0;
}
void DestroyCommandList(command_list* cmd){std::scoped_lock lock(mutex);bound.erase(cmd);}
void DestroyDevice(device* dev){
 std::scoped_lock lock(mutex);auto it=buffers.find(dev);
 if(it!=buffers.end()){it->second->Release();buffers.erase(it);}
}
template<class F> bool LiveDraw(command_list* cmd,F issue){
 if(inside_draw||cmd->get_device()->get_api()!=device_api::d3d11)return false;
 auto* ctx=reinterpret_cast<ID3D11DeviceContext*>(cmd->get_native());
 if(!ctx)return false;
 float values[8]{}; ID3D11Buffer* buffer=nullptr;
 {
  std::scoped_lock lock(mutex);
  auto it=bound.find(cmd);if(it==bound.end()||!it->second)return false;
  ID3D11PixelShader* ps=nullptr;ctx->PSGetShader(&ps,nullptr,nullptr);
  bool match=ps&&targets.count(reinterpret_cast<uint64_t>(ps))!=0;
  if(ps)ps->Release();if(!match)return false;
  auto* dev=cmd->get_device();
  auto found=buffers.find(dev);
  if(found==buffers.end())return false;
  buffer=found->second;buffer->AddRef();
  values[0]=float(intensity);values[1]=float(blur_length);
  values[2]=float(std::clamp(((samples+3)/4)*4,4,64));values[3]=float(rejection);values[4]=float(renderer_mode);values[5]=float(silhouette);values[6]=float(bright_trails);
  if(++live_draws==1)log("[NFSHeat] Live controls bound to first motion blur draw.");
 }
 ID3D11Buffer* previous=nullptr;
 ctx->PSGetConstantBuffers(13,1,&previous);
 inside_draw=true;
 ctx->UpdateSubresource(buffer,0,nullptr,values,0,0);
 ctx->PSSetConstantBuffers(13,1,&buffer);
 issue(ctx);
 ctx->PSSetConstantBuffers(13,1,&previous);
 inside_draw=false;
 if(previous)previous->Release();buffer->Release();
 return true;
}
bool Draw(command_list* cmd,uint32_t vertices,uint32_t instances,uint32_t first,uint32_t first_instance){
 if(vertices==0xffffffffu)return false;
 return LiveDraw(cmd,[&](ID3D11DeviceContext* ctx){ctx->DrawInstanced(vertices,instances,first,first_instance);});
}
bool DrawIndexed(command_list* cmd,uint32_t indices,uint32_t instances,uint32_t first,int32_t base,uint32_t first_instance){
 return LiveDraw(cmd,[&](ID3D11DeviceContext* ctx){ctx->DrawIndexedInstanced(indices,instances,first,base,first_instance);});
}
bool CreatePipeline(device* dev,pipeline_layout,uint32_t count,const pipeline_subobject* objects){
 if(dev->get_api()!=device_api::d3d11||(!active&&!alternate))return false;
 std::scoped_lock lock(mutex);bool changed=false;
 if(!buffers.count(dev)){
  auto* native=reinterpret_cast<ID3D11Device*>(dev->get_native());
  D3D11_BUFFER_DESC desc{};desc.ByteWidth=32;desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
  ID3D11Buffer* buffer=nullptr;
  if(!native||FAILED(native->CreateBuffer(&desc,nullptr,&buffer))||!buffer){log("[NFSHeat] Live buffer creation failed; stock retained.");return false;}
  buffers.emplace(dev,buffer);
 }
 for(uint32_t i=0;i<count;i++){
  if(objects[i].type!=pipeline_subobject_type::pixel_shader||objects[i].count!=1||!objects[i].data)continue;
  auto& s=*const_cast<shader_desc*>(static_cast<const shader_desc*>(objects[i].data));
  if(!s.code)continue;
  if(active && s.code_size==7060 && crc32(s.code,s.code_size)==0x55409C98){
   s.code=code;s.code_size=code_size;changed=true;
   if(++applied<=5)log("[NFSHeat] Primary PS 55409C98 substituted.");
  }else if(alternate && s.code_size==7516 && crc32(s.code,s.code_size)==0xAF5BCF70){
   s.code=kBlurAlternate;s.code_size=sizeof(kBlurAlternate);changed=true;
   if(++alternate_applied<=5)log("[NFSHeat] Alternate PS AF5BCF70 substituted.");
  }
 }
 return changed;
}
void Overlay(effect_runtime*){
 std::scoped_lock lock(mutex);
 ImGui::TextUnformatted("NFS Heat Native Blur v0.12 alpha - protection experiment");
 if(ImGui::Checkbox("Use replacement blur (restart)",&enabled))reshade::set_config_value(nullptr,section,"Enabled",enabled);
 if(ImGui::Combo("Shader variant (restart)",&variant,"Primary only\0Secondary only\0Both\0"))reshade::set_config_value(nullptr,section,"Variant",variant);
 if(ImGui::Combo("Renderer (live)",&renderer_mode,"Heat native v0.7\0FF7 Remake style\0"))reshade::set_config_value(nullptr,section,"Renderer",renderer_mode);
 if(ImGui::SliderInt("Intensity (live)",&intensity,0,400,"%d%%"))reshade::set_config_value(nullptr,section,"Intensity",intensity);
 if(ImGui::SliderInt("Length (live)",&blur_length,25,400,"%d%%"))reshade::set_config_value(nullptr,section,"Length",blur_length);
 if(ImGui::SliderInt("Maximum samples (live)",&samples,4,64))reshade::set_config_value(nullptr,section,"Samples",samples);
 if(ImGui::SliderInt("Anti-ghosting (live)",&rejection,0,100,"%d%%"))reshade::set_config_value(nullptr,section,"Rejection",rejection);
 if(ImGui::SliderInt("Silhouette protection (experimental)",&silhouette,0,100,"%d%%"))reshade::set_config_value(nullptr,section,"Silhouette",silhouette);
 if(ImGui::SliderInt("Bright-trail rejection (experimental)",&bright_trails,0,100,"%d%%"))reshade::set_config_value(nullptr,section,"BrightTrails",bright_trails);
 ImGui::TextUnformatted("Experimental: no semantic car or reflection mask; 0% retains baseline.");
 ImGui::TextUnformatted("Remake: centered local velocity, bilinear taps, normalized depth weights.");
 ImGui::Text("Primary: %s | Patched: %u",active?"ready":"stock",applied);
 ImGui::Text("Secondary: %s | Patched: %u",alternate?"ready":"stock",alternate_applied);
 ImGui::Text("Live draws: %u",live_draws);
 ImGui::TextUnformatted("Restart only for replacement enable / shader variant.");
}
}
extern "C" __declspec(dllexport) const char* NAME="NFS Heat Native Blur";
extern "C" __declspec(dllexport) const char* DESCRIPTION="Native HLSL motion blur replacement.";
extern "C" __declspec(dllexport) bool AddonInit(HMODULE addon,HMODULE reshade_module){
 if(!reshade::register_addon(addon,reshade_module))return false;
 wchar_t exe[32768]{};GetModuleFileNameW(nullptr,exe,32768);
 const wchar_t* base=wcsrchr(exe,L'\\');base=base?base+1:exe;
 if(_wcsicmp(base,L"NeedForSpeedHeat.exe")!=0){reshade::unregister_addon(addon,reshade_module);return false;}
 reshade::get_config_value(nullptr,section,"Enabled",enabled);
 reshade::get_config_value(nullptr,section,"Intensity",intensity);
 reshade::get_config_value(nullptr,section,"Length",blur_length);blur_length=std::clamp(blur_length,25,400);
 reshade::get_config_value(nullptr,section,"Samples",samples);
 intensity=std::clamp(intensity,0,400);samples=std::clamp(((samples+3)/4)*4,4,64);
 reshade::get_config_value(nullptr,section,"Variant",variant);
 active_variant=variant=std::clamp(variant,0,2);
 reshade::get_config_value(nullptr,section,"Rejection",rejection);
 rejection=std::clamp(rejection,0,100);
 reshade::get_config_value(nullptr,section,"Silhouette",silhouette);silhouette=std::clamp(silhouette,0,100);
 reshade::get_config_value(nullptr,section,"BrightTrails",bright_trails);bright_trails=std::clamp(bright_trails,0,100);
 reshade::get_config_value(nullptr,section,"Renderer",renderer_mode);
 renderer_mode=std::clamp(renderer_mode,0,1);
 active=enabled&&active_variant!=1;alternate=enabled&&active_variant!=0;
 code=kBlurDefault;code_size=sizeof(kBlurDefault);
 reshade::register_event<Event::init_pipeline>(InitPipeline);
 reshade::register_event<Event::destroy_pipeline>(DestroyPipeline);
 reshade::register_event<Event::bind_pipeline>(BindPipeline);
 reshade::register_event<Event::destroy_command_list>(DestroyCommandList);
 reshade::register_event<Event::destroy_device>(DestroyDevice);
 reshade::register_event<Event::draw>(Draw);
 reshade::register_event<Event::draw_indexed>(DrawIndexed);
 reshade::register_event<Event::create_pipeline>(CreatePipeline);
 reshade::register_overlay("NFS Heat Native Blur",Overlay);
 log("[NFSHeat] v0.11 live controls initialized; no NGX or 3DMigoto.");
 return true;
}
extern "C" __declspec(dllexport) void AddonUninit(HMODULE addon,HMODULE reshade_module){
 reshade::unregister_overlay("NFS Heat Native Blur",Overlay);
 reshade::unregister_event<Event::create_pipeline>(CreatePipeline);
 reshade::unregister_event<Event::draw_indexed>(DrawIndexed);
 reshade::unregister_event<Event::draw>(Draw);
 reshade::unregister_event<Event::bind_pipeline>(BindPipeline);
 reshade::unregister_event<Event::init_pipeline>(InitPipeline);
 reshade::unregister_event<Event::destroy_pipeline>(DestroyPipeline);
 reshade::unregister_event<Event::destroy_command_list>(DestroyCommandList);
 reshade::unregister_event<Event::destroy_device>(DestroyDevice);
 for(auto& entry:buffers)entry.second->Release();
 buffers.clear();targets.clear();bound.clear();code=nullptr;active=false;alternate=false;
 reshade::unregister_addon(addon,reshade_module);
}
