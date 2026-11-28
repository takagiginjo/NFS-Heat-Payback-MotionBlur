#include <windows.h>
#include <d3dcompiler.h>
#include <imgui.h>
#include <include/reshade.hpp>
#include <algorithm>
#include <cstdio>
#include <mutex>
#include <cstdint>
#include <cwchar>
#include "blur_default.inc"
#include "blur_source.inc"
namespace {
using namespace reshade::api;
using Event=reshade::addon_event;
constexpr char section[]="NFSHeatNative";
std::mutex mutex;
int intensity=150, length=100, samples=32;
int rejection=50;
bool enabled=true, active=false;
int variant=2, active_variant=2;
ID3DBlob* alternate=nullptr;
unsigned alternate_applied=0;
unsigned applied=0;
ID3DBlob* custom=nullptr;
const void* code=nullptr; size_t code_size=0;
void log(const char* s){reshade::log::message(reshade::log::level::info,s);}
uint32_t crc32(const void* data,size_t n){
 uint32_t c=~0u;auto p=static_cast<const unsigned char*>(data);
 for(size_t i=0;i<n;i++){c^=p[i];for(int j=0;j<8;j++)c=(c>>1)^(0xEDB88320u&(0u-(c&1u)));}return ~c;
}
void compile_alternate(){
 if(!enabled || active_variant==0 || (intensity==100 && length==100 && samples==24))return;
 char a[16],b[16],c[16],d[16];
 std::snprintf(a,sizeof(a),"%d",intensity);std::snprintf(b,sizeof(b),"%d",length);std::snprintf(c,sizeof(c),"%d",samples);std::snprintf(d,sizeof(d),"%d",rejection);
 D3D_SHADER_MACRO macros[]={{"INTENSITY",a},{"LENGTH",b},{"SAMPLES",c},{"REJECTION",d},{"ALTERNATE","1"},{nullptr,nullptr}};
 ID3DBlob* errors=nullptr;
 HRESULT hr=D3DCompile(kBlurSource,sizeof(kBlurSource)-1,"motionblur_alt.hlsl",macros,nullptr,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&alternate,&errors);
 if(errors){log(static_cast<const char*>(errors->GetBufferPointer()));errors->Release();}
 if(FAILED(hr)){if(alternate)alternate->Release();alternate=nullptr;log("[NFSHeat] Alternate compile failed; stock retained.");}
}
void compile(){
 if(!enabled || active_variant==1 || (intensity==100 && length==100 && samples==24))return;
 if(intensity==150&&length==100&&samples==32&&rejection==50){code=kBlurDefault;code_size=sizeof(kBlurDefault);active=true;return;}
 char a[16],b[16],c[16],d[16];
 std::snprintf(a,sizeof(a),"%d",intensity);std::snprintf(b,sizeof(b),"%d",length);std::snprintf(c,sizeof(c),"%d",samples);std::snprintf(d,sizeof(d),"%d",rejection);
 D3D_SHADER_MACRO macros[]={{"INTENSITY",a},{"LENGTH",b},{"SAMPLES",c},{"REJECTION",d},{nullptr,nullptr}};
 ID3DBlob* errors=nullptr;
 HRESULT hr=D3DCompile(kBlurSource,sizeof(kBlurSource)-1,"motionblur.hlsl",macros,nullptr,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&custom,&errors);
 if(errors){log(static_cast<const char*>(errors->GetBufferPointer()));errors->Release();}
 if(FAILED(hr)||!custom){log("[NFSHeat] HLSL compile failed; stock retained.");return;}
 code=custom->GetBufferPointer();code_size=custom->GetBufferSize();active=true;
}
bool CreatePipeline(device* dev,pipeline_layout,uint32_t count,const pipeline_subobject* objects){
 if(dev->get_api()!=device_api::d3d11||(!active&&!alternate))return false;
 std::scoped_lock lock(mutex);bool changed=false;
 for(uint32_t i=0;i<count;i++){
  if(objects[i].type!=pipeline_subobject_type::pixel_shader||objects[i].count!=1||!objects[i].data)continue;
  auto& s=*const_cast<shader_desc*>(static_cast<const shader_desc*>(objects[i].data));
  if(!s.code)continue;
  if(active && s.code_size==7060 && crc32(s.code,s.code_size)==0x55409C98){
   s.code=code;s.code_size=code_size;changed=true;
   if(++applied<=5)log("[NFSHeat] Primary PS 55409C98 substituted.");
  }else if(alternate && s.code_size==7516 && crc32(s.code,s.code_size)==0xAF5BCF70){
   s.code=alternate->GetBufferPointer();s.code_size=alternate->GetBufferSize();changed=true;
   if(++alternate_applied<=5)log("[NFSHeat] Alternate PS AF5BCF70 substituted.");
  }
 }
 return changed;
}
void Overlay(effect_runtime*){
 std::scoped_lock lock(mutex);
 ImGui::TextUnformatted("NFS Heat Native Blur v0.5 - Spatial anti-ghosting");
 if(ImGui::Checkbox("Use replacement blur (restart)",&enabled))reshade::set_config_value(nullptr,section,"Enabled",enabled);
 if(ImGui::Combo("Shader variant (restart)",&variant,"Primary only\0Secondary only\0Both\0"))reshade::set_config_value(nullptr,section,"Variant",variant);
 if(ImGui::SliderInt("Intensity (restart)",&intensity,0,400,"%d%%"))reshade::set_config_value(nullptr,section,"Intensity",intensity);
 if(ImGui::SliderInt("Length limit (restart)",&length,25,400,"%d%%"))reshade::set_config_value(nullptr,section,"Length",length);
 if(ImGui::SliderInt("Maximum samples (restart)",&samples,4,64))reshade::set_config_value(nullptr,section,"Samples",samples);
 if(ImGui::SliderInt("Anti-ghosting (restart)",&rejection,0,100,"%d%%"))reshade::set_config_value(nullptr,section,"Rejection",rejection);
 ImGui::TextUnformatted("0% = v0.4 sampling; match other settings for comparison.");
 ImGui::Text("Primary: %s | Patched: %u",active?"ready":"stock",applied);
 ImGui::Text("Secondary: %s | Patched: %u",alternate?"ready":"stock",alternate_applied);
 ImGui::TextUnformatted("Sharpening and grain unchanged. Restart after edits.");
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
 reshade::get_config_value(nullptr,section,"Length",length);
 reshade::get_config_value(nullptr,section,"Samples",samples);
 intensity=std::clamp(intensity,0,400);length=std::clamp(length,25,400);samples=std::clamp(((samples+3)/4)*4,4,64);
 reshade::get_config_value(nullptr,section,"Variant",variant);
 active_variant=variant=std::clamp(variant,0,2);
 reshade::get_config_value(nullptr,section,"Rejection",rejection);
 rejection=std::clamp(rejection,0,100);
 compile();compile_alternate();
 reshade::register_event<Event::create_pipeline>(CreatePipeline);
 reshade::register_overlay("NFS Heat Native Blur",Overlay);
 log("[NFSHeat] v0.5 spatial anti-ghosting initialized; no NGX or 3DMigoto.");
 return true;
}
extern "C" __declspec(dllexport) void AddonUninit(HMODULE addon,HMODULE reshade_module){
 reshade::unregister_overlay("NFS Heat Native Blur",Overlay);
 reshade::unregister_event<Event::create_pipeline>(CreatePipeline);
 if(alternate)alternate->Release();alternate=nullptr;
 if(custom)custom->Release();custom=nullptr;code=nullptr;active=false;
 reshade::unregister_addon(addon,reshade_module);
}
