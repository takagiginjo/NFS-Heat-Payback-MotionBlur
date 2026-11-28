#include <windows.h>
#include <d3dcompiler.h>
#include <imgui.h>
#include <include/reshade.hpp>
#include <string>
#include <vector>
#include <mutex>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <unordered_map>
namespace {
using namespace reshade::api;
using Event=reshade::addon_event;
constexpr char section[]="NFSHeatNative";
std::mutex mutex;
int intensity=250,length=100, active_intensity=250,active_length=100;
bool soft=false,active_soft=false;
unsigned applied=0,failed=0;
std::unordered_map<uint32_t,ID3DBlob*> replacements;
HMODULE compiler=nullptr;
using AssembleFn=HRESULT (WINAPI*)(LPCVOID,SIZE_T,LPCSTR,const D3D_SHADER_MACRO*,ID3DInclude*,UINT,ID3DBlob**,ID3DBlob**);
AssembleFn assemble=nullptr;
uint32_t crc32(const void* data,size_t n){
 uint32_t c=~0u; auto p=static_cast<const unsigned char*>(data);
 for(size_t i=0;i<n;++i){c^=p[i];for(int j=0;j<8;++j)c=(c>>1)^(0xEDB88320u&(0u-(c&1u)));}return ~c;
}
void log(const char* msg){reshade::log::message(reshade::log::level::info,msg);}
bool after(std::string& s,const std::string& anchor,const std::string& add){
 auto pos=s.find(anchor);if(pos==std::string::npos||s.find(anchor,pos+anchor.size())!=std::string::npos)return false;
 pos=s.find('\n',pos);if(pos==std::string::npos)return false;s.insert(pos+1,add+"\n");return true;
}
ID3DBlob* patch(const shader_desc& shader,uint32_t hash){
 if(!assemble)return nullptr;
 ID3DBlob* dis=nullptr;
 if(FAILED(D3DDisassemble(shader.code,shader.code_size,0,nullptr,&dis)))return nullptr;
 std::string s(static_cast<const char*>(dis->GetBufferPointer()),dis->GetBufferSize());dis->Release();
 auto start=s.find("ps_5_0");if(start==std::string::npos)return nullptr;s.erase(0,start);
 if(auto end=s.find('\0');end!=std::string::npos)s.resize(end);
 if(hash==0xEC9CDE5B){
  if(!after(s,"dp2 r6.w, r0.xyxx, l(1.000000, -1.000000, 0.000000, 0.000000)","max r6.xyzw, r6.xyzw, l(0.0, 0.0, 0.0, 0.0)")||
     !after(s,"dp2 r0.w, r4.xyxx, l(1.000000, -1.000000, 0.000000, 0.000000)","max r0.xyzw, r0.xyzw, l(0.0, 0.0, 0.0, 0.0)"))return nullptr;
 }else{
  char inst[256];
  // Scale the tile velocity and magnitude before early-out and adaptive tap count.
  const float span=active_intensity*active_length/10000.0f;
  std::snprintf(inst,sizeof(inst),"mul r1.xy, r1.xyxx, l(%.6f, %.6f, 0.0, 0.0)\nmul r1.w, r1.w, l(%.6f)",span,span,span);
  if(!after(s,"ld_indexable(texture2d)(float,float,float,float) r1.xyzw, r1.xyzw, t3.xyzw",inst))return nullptr;
  // Preserve the game's tap cap and all depth/silhouette rejection logic.
 }
 ID3DBlob* code=nullptr;ID3DBlob* errors=nullptr;
 HRESULT hr=assemble(s.data(),s.size(),nullptr,nullptr,nullptr,0,&code,&errors);
 if(errors){log(static_cast<const char*>(errors->GetBufferPointer()));errors->Release();}
 if(FAILED(hr)||!code){if(code)code->Release();return nullptr;}
 ID3DBlob* verify=nullptr;
 if(FAILED(D3DDisassemble(code->GetBufferPointer(),code->GetBufferSize(),0,nullptr,&verify))){code->Release();return nullptr;}
 verify->Release();return code;
}
bool CreatePipeline(device* dev,pipeline_layout,uint32_t count,const pipeline_subobject* objects){
 if(dev->get_api()!=device_api::d3d11)return false;
 std::scoped_lock lock(mutex);bool changed=false;
 for(uint32_t i=0;i<count;++i){
  if(objects[i].type!=pipeline_subobject_type::pixel_shader||objects[i].count!=1||!objects[i].data)continue;
  auto& s=*const_cast<shader_desc*>(static_cast<const shader_desc*>(objects[i].data));
  if(!s.code|| (s.code_size!=7060&&s.code_size!=7516&&s.code_size!=5620))continue;
  auto hash=crc32(s.code,s.code_size);
  const bool blur=(hash==0x55409C98&&s.code_size==7060)||(hash==0xAF5BCF70&&s.code_size==7516);
  const bool recon=hash==0xEC9CDE5B&&s.code_size==5620&&active_soft;
  if(!blur&&!recon)continue;
  if(blur&&active_intensity==100&&active_length==100)continue;
  auto it=replacements.find(hash);
  if(it==replacements.end()){
   auto* code=patch(s,hash);it=replacements.emplace(hash,code).first;
   char line[160];std::snprintf(line,sizeof(line),"[NFSHeat] %08X assembly %s",hash,code?"succeeded":"FAILED; stock retained");log(line);
  }
  if(!it->second){++failed;continue;}
  s.code=it->second->GetBufferPointer();s.code_size=it->second->GetBufferSize();++applied;changed=true;
 }
 return changed;
}
void Overlay(effect_runtime*){
 std::scoped_lock lock(mutex);
 ImGui::TextUnformatted("NFS Heat Native Blur v0.1 (experimental)");
 if(ImGui::SliderInt("Motion blur intensity (restart)",&intensity,0,400,"%d%%"))reshade::set_config_value(nullptr,section,"Intensity",intensity);
 if(ImGui::SliderInt("Motion blur length (restart)",&length,25,400,"%d%%"))reshade::set_config_value(nullptr,section,"Length",length);
 if(ImGui::Checkbox("Soften bicubic reconstruction (restart)",&soft))reshade::set_config_value(nullptr,section,"SoftReconstruction",soft);
 ImGui::Text("Active: %d%% x %d%% | Patched: %u | Failed: %u",active_intensity,active_length,applied,failed);
 ImGui::TextUnformatted("Both sliders scale native velocity; film grain not patched.");
}
}
extern "C" __declspec(dllexport) const char* NAME="NFS Heat Native Blur";
extern "C" __declspec(dllexport) const char* DESCRIPTION="Experimental native DX11 blur and reconstruction patches.";
extern "C" __declspec(dllexport) bool AddonInit(HMODULE addon,HMODULE reshade_module){
 if(!reshade::register_addon(addon,reshade_module))return false;
 wchar_t exe[32768]{};GetModuleFileNameW(nullptr,exe,32768);
 const wchar_t* base=wcsrchr(exe,L'\\');base=base?base+1:exe;
 if(_wcsicmp(base,L"NeedForSpeedHeat.exe")!=0){reshade::unregister_addon(addon,reshade_module);return false;}
 reshade::get_config_value(nullptr,section,"Intensity",intensity);
 reshade::get_config_value(nullptr,section,"Length",length);
 reshade::get_config_value(nullptr,section,"SoftReconstruction",soft);
 intensity=std::clamp(intensity,0,400);length=std::clamp(length,25,400);
 active_intensity=intensity;active_length=length;active_soft=soft;
 compiler=LoadLibraryW(L"d3dcompiler_47.dll");
 if(compiler)assemble=reinterpret_cast<AssembleFn>(GetProcAddress(compiler,"D3DAssemble"));
 if(!assemble)log("[NFSHeat] D3DAssemble unavailable; stock shaders retained.");
 reshade::register_event<Event::create_pipeline>(CreatePipeline);
 reshade::register_overlay("NFS Heat Native Blur",Overlay);
 log("[NFSHeat] v0.1 initialized; no NGX dependency.");
 return true;
}
extern "C" __declspec(dllexport) void AddonUninit(HMODULE addon,HMODULE reshade_module){
 reshade::unregister_overlay("NFS Heat Native Blur",Overlay);
 reshade::unregister_event<Event::create_pipeline>(CreatePipeline);
 for(auto& entry:replacements)if(entry.second)entry.second->Release();
 replacements.clear();if(compiler)FreeLibrary(compiler);
 reshade::unregister_addon(addon,reshade_module);
}
