#pragma once
#include <windows.h>
#include <d3d11.h>
#include <include/reshade.hpp>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace PaybackCameraSource {
// Read-only trace of CPU camera constant-buffer uploads, not a camera patch.
// Match the geometry layout captured in Payback, before recording a game stack.
struct Map {
 const unsigned char* data=nullptr;
 size_t size=0;
 uint64_t offset=0;
};
inline std::mutex mutex;
inline std::unordered_map<uint64_t,Map> maps;
inline std::unordered_set<uint64_t> stacks;
inline std::atomic<ULONGLONG> begin{0},end{0};
inline std::atomic<unsigned> hits{0},unique{0},mapsSeen{0};
inline std::filesystem::path output;
inline uintptr_t imageBase=0;
inline size_t imageSize=0;
inline constexpr unsigned maxHits=12;
inline ULONGLONG lastHit=0;
inline bool active(){
 auto b=begin.load(),n=GetTickCount64();
 return b&&n>=b&&n<=end.load()&&hits.load()<maxHits;
}
inline bool near(float a,float b,float tol=.002f){return std::isfinite(a)&&std::isfinite(b)&&std::abs(a-b)<tol;}
inline bool camera(const unsigned char* p,size_t len,float* v){
 if(len<608)return false;
 // Screen dimensions and reciprocal at cb2[1] provide cheap early filtering.
 float dims[4];memcpy(dims,p+16,16);
 if(!(dims[0]>=640&&dims[0]<=8192&&dims[1]>=360&&dims[1]<=8192))return false;
 if(!near(dims[0]*dims[2],1,.002f)||!near(dims[1]*dims[3],1,.002f))return false;
 memcpy(v,p,608);
 auto r=[&](int row,int col){return v[row*4+col];};
 float a=r(6,0),b=r(7,1);
 if(!(a>.3f&&a<5.f&&b>.5f&&b<8.f))return false;
 if(!near(b/a,dims[0]/dims[1],.02f))return false;
 if(!near(r(6,1),0)||!near(r(7,0),0)||!near(r(6,3),0)||!near(r(7,3),0))return false;
 if(!near(r(9,0),0)||!near(r(9,1),0)||!near(r(9,2),-1)||!near(r(9,3),0))return false;
 if(!near(r(36,0),a)||!near(r(36,1),b))return false;
 if(!near(r(14,3),0)||!near(r(15,3),0)||!near(r(17,3),0))return false;
 for(int i=2;i<5;i++){
  float q=r(i,0)*r(i,0)+r(i,1)*r(i,1)+r(i,2)*r(i,2);
  if(!near(q,1,.01f))return false;
 }
 for(int i=0;i<3;i++){
  if(!near(r(14,i),a*r(2,i)+r(6,2)*r(4,i),.01f))return false;
  if(!near(r(15,i),b*r(3,i)+r(7,2)*r(4,i),.01f))return false;
 }
 return true;
}
// The input is a game-owned mapped buffer. Capture only after the game has
// populated it and before Unmap. No writes, memory scanning outside this range,
// or calls into unknown game functions.
inline void inspect(const Map& m,const char* kind){
 if(!active()||!m.data||m.size<608||GetTickCount64()-lastHit<200)return;
 float v[152]{};
 size_t off=0;
 for(;off+608<=m.size;off+=16)if(camera(m.data+off,m.size-off,v))break;
 if(off+608>m.size)return;
 void* trace[48]{};USHORT n=CaptureStackBackTrace(0,48,trace,nullptr);
 uintptr_t game[48]{};unsigned g=0;uint64_t hash=1469598103934665603ull;
 for(unsigned i=0;i<n;i++){
  auto a=reinterpret_cast<uintptr_t>(trace[i]);
  if(a>=imageBase&&a-imageBase<imageSize){game[g++]=a;hash=(hash^(a-imageBase))*1099511628211ull;}
 }
 if(!g)return;
 lastHit=GetTickCount64();
 bool first=stacks.insert(hash).second;
 unsigned id=++hits;
 if(first)++unique;
 std::ofstream f(output/"CameraUpload.txt",std::ios::app);
 f<<"hit="<<id<<" kind="<<kind<<" offset="<<m.offset+off<<" bytes="<<m.size
  <<" verticalFov="<<2*std::atan(1.f/v[29])*57.2957795f<<" position="<<v[148]<<','<<v[149]<<','<<v[150]<<" stackNew="<<first<<"\n";
 for(unsigned i=0;i<g;i++){
  DWORD64 base=0;auto* fn=RtlLookupFunctionEntry(game[i],&base,nullptr);
  f<<"  returnRVA=0x"<<std::hex<<game[i]-imageBase;
  if(fn&&base==imageBase)f<<" functionRVA=0x"<<fn->BeginAddress<<" endRVA=0x"<<fn->EndAddress;
  f<<std::dec<<"\n";
  // Save small executable function ranges for offline analysis only.
  if(!first||!fn||base!=imageBase||fn->EndAddress<=fn->BeginAddress||fn->EndAddress>imageSize||fn->EndAddress-fn->BeginAddress>16384)continue;
  auto start=imageBase+fn->BeginAddress;MEMORY_BASIC_INFORMATION mbi{};
  if(!VirtualQuery(reinterpret_cast<void*>(start),&mbi,sizeof(mbi))||mbi.State!=MEM_COMMIT||(mbi.Protect&(PAGE_GUARD|PAGE_NOACCESS))||!(mbi.Protect&(PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)))continue;
  size_t bytes=fn->EndAddress-fn->BeginAddress;
  if(start+bytes>reinterpret_cast<uintptr_t>(mbi.BaseAddress)+mbi.RegionSize)continue;
  char name[64];snprintf(name,sizeof(name),"Function_%08X.bin",fn->BeginAddress);
  std::ofstream code(output/name,std::ios::binary);code.write(reinterpret_cast<const char*>(start),bytes);
 }
 std::ofstream raw(output/("CameraCB-"+std::to_string(id)+".bin"),std::ios::binary);raw.write(reinterpret_cast<const char*>(v),sizeof(v));
}
inline void arm(const std::filesystem::path& path){
 std::scoped_lock guard(mutex);
 begin=0;end=0;maps.clear();stacks.clear();hits=0;unique=0;mapsSeen=0;lastHit=0;
 imageBase=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
 const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(imageBase);
 if(!dos||dos->e_magic!=IMAGE_DOS_SIGNATURE)return;
 const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(imageBase+dos->e_lfanew);
 if(nt->Signature!=IMAGE_NT_SIGNATURE)return;
 imageSize=nt->OptionalHeader.SizeOfImage;
 output=path;std::filesystem::create_directories(output);
 std::ofstream f(output/"CameraUpload.txt");f<<"Payback read-only camera upload trace; imageSize=0x"<<std::hex<<imageSize<<" PE timestamp=0x"<<nt->FileHeader.TimeDateStamp<<"\n";
 auto now=GetTickCount64();end=now+14000;begin=now+2000;
}
inline void stop(){begin=0;std::scoped_lock guard(mutex);maps.clear();}
inline void onMap(reshade::api::device* d,reshade::api::resource r,uint64_t off,uint64_t size,reshade::api::map_access access,void** data){
 if(!active()||!data||!*data||d->get_api()!=reshade::api::device_api::d3d11||access==reshade::api::map_access::read_only)return;
 try{
  auto desc=d->get_resource_desc(r);
  if(desc.type!=reshade::api::resource_type::buffer||(desc.usage&reshade::api::resource_usage::constant_buffer)==reshade::api::resource_usage::undefined)return;
  if(off>=desc.buffer.size)return;
  auto n=std::min(size,desc.buffer.size-off);
  if(n<608||n>2ull*1024*1024)return;
  std::scoped_lock guard(mutex);if(!active()||maps.size()>=256)return;
  maps[r.handle]={static_cast<const unsigned char*>(*data),size_t(n),off};++mapsSeen;
 }catch(...){}
}
inline void onUnmap(reshade::api::device* d,reshade::api::resource r){
 if(!begin.load()||d->get_api()!=reshade::api::device_api::d3d11)return;
 try{
  std::scoped_lock guard(mutex);auto it=maps.find(r.handle);if(it==maps.end())return;
  auto m=it->second;maps.erase(it);if(active())inspect(m,"Map/Unmap");
 }catch(...){}
}
inline bool onUpdate(reshade::api::device* d,const void* data,reshade::api::resource r,uint64_t off,uint64_t size){
 if(!active()||!data||size<608||size>2ull*1024*1024||d->get_api()!=reshade::api::device_api::d3d11)return false;
 try{
  auto desc=d->get_resource_desc(r);
  if(desc.type!=reshade::api::resource_type::buffer||(desc.usage&reshade::api::resource_usage::constant_buffer)==reshade::api::resource_usage::undefined||off>desc.buffer.size||size>desc.buffer.size-off)return false;
  std::scoped_lock guard(mutex);if(active())inspect({static_cast<const unsigned char*>(data),size_t(size),off},"Update");
 }catch(...){}
 return false;
}
inline bool onUpdateCommand(reshade::api::command_list* cmd,const void* data,reshade::api::resource r,uint64_t off,uint64_t size){
 return onUpdate(cmd->get_device(),data,r,off,size);
}
}
