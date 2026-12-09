// Read-only native post-processing probe. No shader or buffer modifications.
#include <windows.h>
#include <bcrypt.h>
#include "PaybackPostFX.h"
#include "PaybackBlur.h"
#include "PaybackNativeBlur.h"
#include "PaybackCameraSource.h"
#include "PaybackRockport.h"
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
#define PAYBACK_DLAA_DISPLAY
#define PAYBACK_PUBLIC_BUILD
#include "PaybackDLAA.h"
using namespace reshade::api;
using Event=reshade::addon_event;
using Microsoft::WRL::ComPtr;
namespace {
struct Shader{std::vector<unsigned char> bytes;uint32_t crc=0;bool cs=false;};
std::mutex lock;
std::unordered_map<uint64_t,Shader> shaders,vertexShaders;
size_t vertexBytes=0;
std::unordered_set<uint64_t> seen;
size_t bytesStored=0;
// Exact Payback shader identities from the user's native capture.
// No RenoDX shader, swapchain or resource-format hooks.
constexpr char section[]="NFSPaybackEnhanced";
constexpr char grainHash[]="0ac41613801fc566f571a9b6c82d74ed8b456cdcb08be400a3ff0469a5cf9f4a";
constexpr char sharpHash[]="432f4b81d55d5a838af30e33e2db7ff7a7499fc0fd554660fec1d1a026a8e2ac";
constexpr char aoHash[]="ce32656a3c03bb99ddeff036880e32f1ffc0b6ac54f920b45c8f3cec741aa416";
std::unordered_map<uint64_t,PaybackPostFX::Kind> nativeTargets;
std::atomic<bool> enabled{false},fault{false};
std::atomic<int> grain{0},sharp{0},ao{100},bloom{100};
std::atomic<unsigned> matches[3]{},applied[3]{},skipped{0};
PaybackPostFX::Patch postFX;
PaybackBlur::State blurState;
PaybackNativeBlur::State nativeBlurState;
std::atomic<int> blurMode{1},nativeShutter{100};
std::atomic<bool> nativeHighSamples{false};
PaybackRockport::State rockportState;
std::atomic<bool> dlaaEnabled{false},dlaaFault{false};
std::atomic<unsigned> dlaaEvaluated{0},dlaaReplaced{0},dlaaSkipped{0};
bool dlaaWasEnabled=false;ULONGLONG dlaaLastPass=0;
std::wstring ngxDataDir;
std::atomic<bool> rockportEnabled{false},rockportFault{false};
std::atomic<int> rockport{100},contrast{112},saturation{88},vibrancy{92},temperature{-10},shadowTint{18},highlightWarmth{8},crush{10},vignette{12};
std::atomic<unsigned> rockportApplied{0},rockportSkipped{0};
std::unordered_set<uint64_t> blurTargets,compositeTargets;
std::atomic<bool> blurEnabled{false},blurFault{false};
std::atomic<int> shutter{50},rejection{50},silhouette{0},trails{0},headlights{70};
std::atomic<unsigned> blurMatches{0},blurApplied{0},blurSkipped{0};
std::string sha256(const void* data,size_t size){
 if(!data||size>0xffffffffull)return {};
 BCRYPT_ALG_HANDLE a=nullptr;BCRYPT_HASH_HANDLE h=nullptr;UCHAR result[32]{};
 std::string out;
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
void log(const std::string& s){reshade::log::message(reshade::log::level::info,s.c_str());}
constexpr size_t budget=128ull*1024*1024;
std::filesystem::path root,folder;
ULONGLONG begin=0,end=0;
unsigned captures=0,serial=0;
std::atomic<ULONGLONG> cameraStart{0},cameraEnd{0};
std::atomic<unsigned> cameraSamples{0};
ULONGLONG cameraLast=0;
std::filesystem::path cameraPath;
ComPtr<ID3D11Buffer> cameraReadback;
ComPtr<ID3D11Device> cameraDevice;
std::atomic<float> cameraFov{0};
std::atomic<int> cameraTag{0};
std::atomic<ULONGLONG> geometryBegin{0},geometryEnd{0};
std::atomic<unsigned> geometryCaptured{0};
std::filesystem::path geometryPath;
std::unordered_map<uint32_t,ULONGLONG> geometrySeen;
std::unordered_map<uint32_t,unsigned> geometryCount;
ULONGLONG geometryLast=0;

thread_local bool inside=false;
struct Guard{Guard(){inside=true;}~Guard(){inside=false;}};
uint32_t crc32(const void* data,size_t n){uint32_t c=~0u;auto p=static_cast<const unsigned char*>(data);for(size_t i=0;i<n;i++){c^=p[i];for(int j=0;j<8;j++)c=(c>>1)^(0xEDB88320u&(0u-(c&1u)));}return ~c;}
void InitPipeline(device* d,pipeline_layout,uint32_t n,const pipeline_subobject* objs,pipeline p){
 if(inside||d->get_api()!=device_api::d3d11)return;
 std::scoped_lock g(lock);
 for(uint32_t i=0;i<n;i++){
  if(objs[i].type==pipeline_subobject_type::vertex_shader){
   if(objs[i].count!=1||!objs[i].data||vertexShaders.count(p.handle))continue;
   const auto& v=*static_cast<const shader_desc*>(objs[i].data);
   if(!v.code||!v.code_size||v.code_size>1024*1024||vertexBytes+v.code_size>64ull*1024*1024)continue;
   Shader sh;auto b=static_cast<const unsigned char*>(v.code);sh.bytes.assign(b,b+v.code_size);sh.crc=crc32(b,v.code_size);
   vertexBytes+=sh.bytes.size();vertexShaders.emplace(p.handle,std::move(sh));continue;
  }
  bool cs=objs[i].type==pipeline_subobject_type::compute_shader;
  if(!cs&&objs[i].type!=pipeline_subobject_type::pixel_shader)continue;
  if(objs[i].count!=1||!objs[i].data)continue;
  const auto& s=*static_cast<const shader_desc*>(objs[i].data);
  if(!s.code||!s.code_size||s.code_size>1024*1024||bytesStored+s.code_size>budget)continue;
  if(shaders.count(p.handle))continue;
  if(cs&&s.code_size==3064&&sha256(s.code,s.code_size)=="5b93e4907bf5b4f3f823a2bf600857cbe190f633e55e197b4165b53474ead5cd"){compositeTargets.insert(p.handle);log("[PaybackRockport] Verified final compositor detected.");}
  if(!cs&&s.code_size==7228&&sha256(s.code,s.code_size)=="c39c0f36a35e1c4b0b4107adf8a210fa29d2cd56a8eb3b6e280f3f2972805f74"){blurTargets.insert(p.handle);log("[PaybackVMB] Exact native blur detected.");}
  if((!cs&&s.code_size==1704)||(cs&&(s.code_size==11604||s.code_size==13428))){
   auto hash=sha256(s.code,s.code_size);
   int k=hash==grainHash?0:hash==sharpHash?1:hash==aoHash?2:-1;
   if(k>=0){nativeTargets.emplace(p.handle,static_cast<PaybackPostFX::Kind>(k));log("[PaybackSDR] Exact Payback shader detected, kind="+std::to_string(k));}
  }
  Shader sh;auto b=static_cast<const unsigned char*>(s.code);sh.bytes.assign(b,b+s.code_size);sh.crc=crc32(b,s.code_size);sh.cs=cs;
  bytesStored+=sh.bytes.size();shaders.emplace(p.handle,std::move(sh));
 }
}
void DestroyPipeline(device*,pipeline p){std::scoped_lock g(lock);auto vi=vertexShaders.find(p.handle);if(vi!=vertexShaders.end()){vertexBytes-=vi->second.bytes.size();vertexShaders.erase(vi);}nativeTargets.erase(p.handle);blurTargets.erase(p.handle);compositeTargets.erase(p.handle);auto i=shaders.find(p.handle);if(i!=shaders.end()){bytesStored-=i->second.bytes.size();shaders.erase(i);}}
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
// Read-only camera telemetry. Never modify projection or game memory.
void CameraProbe(ID3D11DeviceContext* ctx,UINT x,UINT y){
 auto now=GetTickCount64();auto start=cameraStart.load();
 if(!start||now<start||now>cameraEnd.load()||now-cameraLast<200)return;
 cameraLast=now;
 std::scoped_lock g(lock);
 if(cameraSamples.load()>=80)return;
 try{
  ComPtr<ID3D11DeviceContext1> c;if(FAILED(ctx->QueryInterface(IID_PPV_ARGS(&c))))return;
  ComPtr<ID3D11ShaderResourceView> srv;c->CSGetShaderResources(3,1,&srv);if(!srv)return;
  ComPtr<ID3D11Resource> res;srv->GetResource(&res);ComPtr<ID3D11Texture2D> tex;if(FAILED(res.As(&tex)))return;
  D3D11_TEXTURE2D_DESC td{};tex->GetDesc(&td);
  if(x!=(td.Width+7)/8||y!=(td.Height+7)/8)return;
  ComPtr<ID3D11Buffer> cb;UINT first=0,count=0;c->CSGetConstantBuffers1(0,1,&cb,&first,&count);
  if(!cb||(count&&count<23))return;
  D3D11_BUFFER_DESC bd{};cb->GetDesc(&bd);constexpr UINT bytes=368;
  if(uint64_t(first)*16+bytes>bd.ByteWidth)return;
  ComPtr<ID3D11Device> dev;c->GetDevice(&dev);
  if(!cameraReadback||cameraDevice.Get()!=dev.Get()){
   cameraReadback.Reset();cameraDevice=dev;
   D3D11_BUFFER_DESC rd{};rd.ByteWidth=bytes;rd.Usage=D3D11_USAGE_STAGING;rd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
   if(FAILED(dev->CreateBuffer(&rd,nullptr,&cameraReadback)))return;
  }
  Guard guard;
  D3D11_BOX box{};box.left=first*16;box.right=box.left+bytes;box.bottom=box.back=1;
  c->CopySubresourceRegion(cameraReadback.Get(),0,0,0,0,cb.Get(),0,&box);
  D3D11_MAPPED_SUBRESOURCE m{};if(FAILED(c->Map(cameraReadback.Get(),0,D3D11_MAP_READ,0,&m)))return;
  float v[128]{};memcpy(v,m.pData,bytes);c->Unmap(cameraReadback.Get(),0);
  UINT w=0,h=0;memcpy(&w,v,4);memcpy(&h,v+1,4);if(w!=td.Width||h!=td.Height)return;
  auto p=HeatProjection::decode(v,w,h);
  float vfov=p.verticalFov*57.2957795f;
  float hfov=2.f*std::atan(std::tan(p.verticalFov*.5f)*float(w)/float(h))*57.2957795f;
  if(!std::isfinite(vfov)||vfov<5.f||vfov>175.f)return;
  cameraFov=vfov;
  std::ofstream f(cameraPath,std::ios::app);
  f<<now-start<<','<<cameraTag.load()<<','<<w<<','<<h<<','<<vfov<<','<<hfov<<','<<p.jitterX<<','<<p.jitterY<<','<<first<<','<<count;
  for(unsigned i=44;i<76;i++)f<<','<<v[i];f<<'\n';
  if(f)++cameraSamples;
 }catch(...){/* invalid transitional projection: skip, never modify game state */}
}
template<class Issue> bool Override(command_list* cmd,bool cs,Issue issue,uint32_t dispatchX=0,uint32_t dispatchY=0){
 if(inside||cmd->get_device()->get_api()!=device_api::d3d11)return false;
 auto* c=reinterpret_cast<ID3D11DeviceContext*>(cmd->get_native());
 if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
 uint64_t h=0;
 if(cs){ComPtr<ID3D11ComputeShader> sh;c->CSGetShader(&sh,nullptr,nullptr);h=reinterpret_cast<uint64_t>(sh.Get());}
 else{ComPtr<ID3D11PixelShader> sh;c->PSGetShader(&sh,nullptr,nullptr);h=reinterpret_cast<uint64_t>(sh.Get());}
 bool isBlur=false;
 PaybackPostFX::Kind kind{};
 {std::scoped_lock g(lock);isBlur=!cs&&blurTargets.count(h)!=0;auto i=nativeTargets.find(h);if(!isBlur&&i==nativeTargets.end())return false;if(!isBlur)kind=i->second;}
 if(isBlur){
 ++blurMatches;int m=blurMode.load();if(m==0||blurFault)return false;
 if(m==1&&nativeShutter.load()==100&&!nativeHighSamples.load())return false;
 Guard guard;try{
 bool ok=m==1?nativeBlurState.apply(c,nativeShutter.load(),nativeHighSamples.load(),issue):
 blurState.apply(c,shutter.load(),rejection.load(),silhouette.load(),trails.load(),headlights.load(),issue);
 if(ok){if(++blurApplied==1)log(m==1?"[PaybackMB] Original shader input override applied.":"[PaybackVMB] Vector blur applied.");}else ++blurSkipped;return ok;
 }catch(...){blurFault=true;log("[PaybackMB] Disabled after exception.");return false;}
 }
 unsigned k=static_cast<unsigned>(kind);if((k==0)==cs)return false;
 ++matches[k];
 if(k==1&&cs)CameraProbe(c,dispatchX,dispatchY);
 bool native=enabled&&!fault;
 bool grade=false; // Grade exclusively at final compositor to avoid double application.
 int p=native?(k==0?grain.load():k==1?sharp.load():ao.load()):100,b=native&&k==0?bloom.load():100;
 bool dlaa=k==1&&cs&&dlaaEnabled&&!dlaaFault;
 if(k==1&&!dlaa)dlaaWasEnabled=false;
 if(p==100&&b==100&&!grade&&!dlaa)return false;
 Guard guard;
 bool issued=false;
 auto original=[&]{issue(c);issued=true;};
 if(dlaa){
  auto& backend=PaybackDLAA::instance();
  try{
   DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);
   if(pid==GetCurrentProcessId()&&(GetAsyncKeyState(VK_F9)&0x8000))throw std::runtime_error("F9 emergency disable");
   ComPtr<ID3D11ShaderResourceView> input;c->CSGetShaderResources(3,1,&input);
   if(!input)throw PaybackDLAA::Transient("missing scene color");
   ComPtr<ID3D11Resource> res;input->GetResource(&res);
   ComPtr<ID3D11Texture2D> tex;PaybackDLAA::check(res.As(&tex),"scene color texture");
   D3D11_TEXTURE2D_DESC td{};tex->GetDesc(&td);
   if(dispatchX!=(td.Width+7)/8||dispatchY!=(td.Height+7)/8)throw PaybackDLAA::Transient("partial TAA dispatch");
   ComPtr<ID3D11Device> dev;c->GetDevice(&dev);
   if(backend.device&&(backend.device.Get()!=dev.Get()||backend.width!=td.Width||backend.height!=td.Height)){
    backend.shutdown();backend=PaybackDLAA::Backend{};dlaaWasEnabled=false;
   }
   auto now=GetTickCount64();
   if(!dlaaWasEnabled||now-dlaaLastPass>250)backend.forceHistoryReset=true;
   dlaaLastPass=now;dlaaWasEnabled=true;
   auto result=backend.run(c,ngxDataDir);++dlaaEvaluated;
   if(!result.empty())log("[PaybackDLAA] "+result);
   // Run original TAA to maintain u0/u3. If native sharpening removal
   // is active, retain it for the first diagnostic frames and fallback.
   if(p!=100&&postFX.apply(c,kind,p,original,100,100))++applied[k];
   if(!issued)original();
   if(backend.display(c)){if(++dlaaReplaced==1||dlaaReplaced.load()%600==0)log("[PaybackDLAA] DLAA display replaced: "+PaybackDLAA::lastDisplayDiag());}
   return true;
  }catch(const PaybackDLAA::Transient& e){
   backend.forceHistoryReset=true;dlaaWasEnabled=false;auto n=++dlaaSkipped;if(n==1||n%120==0)log(std::string("[PaybackDLAA] Temporary native TAA: ")+e.what());
  }catch(const std::exception& e){dlaaFault=true;backend.failed=true;log(std::string("[PaybackDLAA] FAIL, native TAA fallback: ")+e.what());}
  catch(...){dlaaFault=true;backend.failed=true;log("[PaybackDLAA] FAIL, native TAA fallback: unknown exception");}
  if(issued)return true;
 }
 try{
  // For the original shared tonemap, only allow the captured 10-bit SDR output
  // and the LUT-based path's texture bindings. Never change output formats.
  if(k==0){
   ComPtr<ID3D11RenderTargetView> rt;c->OMGetRenderTargets(1,&rt,nullptr);
   if(!rt){++skipped;return false;}
   D3D11_RENDER_TARGET_VIEW_DESC rd{};rt->GetDesc(&rd);
   if(rd.Format!=DXGI_FORMAT_R10G10B10A2_UNORM){++skipped;return false;}
   ComPtr<ID3D11ShaderResourceView> lut;c->PSGetShaderResources(1,1,&lut);
   if(!lut){++skipped;return false;}
   D3D11_SHADER_RESOURCE_VIEW_DESC ld{};lut->GetDesc(&ld);
   if(ld.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE3D){++skipped;return false;}
  }
  if(p!=100||b!=100){
   bool ok=postFX.apply(c,kind,p,original,100,b);
   if(ok){if(++applied[k]==1)log("[PaybackSDR] Native override applied, kind="+std::to_string(k));}
   else ++skipped;
  }
  if(grade){
   if(!issued)original();
   try{
    PaybackRockport::Params params{rockport.load()/100.f,contrast.load()/100.f,saturation.load()/100.f,vibrancy.load()/100.f,temperature.load()/100.f,shadowTint.load()/100.f,highlightWarmth.load()/100.f,crush.load()/100.f,vignette.load()/100.f,{0,0,0}};
    if(rockportState.apply(c,params)){if(++rockportApplied==1)log("[PaybackRockport] Native SDR grade applied before final UI composite.");}
    else if(++rockportSkipped==1)log("[PaybackRockport] Skipped: unsupported scene target or resource creation.");
   }catch(...){rockportFault=true;log("[PaybackRockport] Suspended after exception.");}
  }
  return issued;
 }catch(const std::exception& e){fault=true;log(std::string("[PaybackSDR] Overrides suspended: ")+e.what());}
 catch(...){fault=true;log("[PaybackSDR] Overrides suspended: unknown exception");}
 return issued;
}
// Separate bounded geometry trace: capture actual indexed scene VS and
// active constant-buffer windows, including potential previous-frame matrices.
// Read-only; do not substitute a TAA projection for a geometry camera.
void GeometryProbe(command_list* cmd,UINT indices){
 if(inside||indices<96||geometryCaptured.load()>=16)return;
 auto now=GetTickCount64(),start=geometryBegin.load();
 if(!start||now<start||now>geometryEnd.load()||cmd->get_device()->get_api()!=device_api::d3d11)return;
 auto* ctx=reinterpret_cast<ID3D11DeviceContext*>(cmd->get_native());
 if(!ctx||ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return;
 std::scoped_lock g(lock);
 if(now-geometryLast<160||geometryCaptured.load()>=16)return;
 ComPtr<ID3D11DeviceContext1> c;if(FAILED(ctx->QueryInterface(IID_PPV_ARGS(&c))))return;
 ComPtr<ID3D11VertexShader> vs;c->VSGetShader(&vs,nullptr,nullptr);
 auto it=vertexShaders.find(reinterpret_cast<uint64_t>(vs.Get()));if(it==vertexShaders.end())return;
 const auto& sh=it->second;
 auto old=geometrySeen.find(sh.crc);
 if(geometryCount[sh.crc]>=2||(old!=geometrySeen.end()&&now-old->second<1800))return;
 ComPtr<ID3D11RenderTargetView> rt;c->OMGetRenderTargets(1,&rt,nullptr);
 ComPtr<ID3D11DepthStencilView> ds;c->OMGetRenderTargets(0,nullptr,&ds);
 if(!rt||!ds)return;
 ComPtr<ID3D11Resource> rr,dr;rt->GetResource(&rr);ds->GetResource(&dr);
 ComPtr<ID3D11Texture2D> rtex,dtex;if(FAILED(rr.As(&rtex))||FAILED(dr.As(&dtex)))return;
 D3D11_TEXTURE2D_DESC td{},dd{};rtex->GetDesc(&td);dtex->GetDesc(&dd);
 D3D11_VIEWPORT vp{};UINT n=1;c->RSGetViewports(&n,&vp);
 if(n!=1||vp.Width<640||vp.Height<360||vp.TopLeftX!=0||vp.TopLeftY!=0||vp.Width!=float(td.Width)||vp.Height!=float(td.Height)||dd.Width!=td.Width||dd.Height!=td.Height)return;
 geometryLast=now;geometrySeen[sh.crc]=now;++geometryCount[sh.crc];
 Guard guard;
 try{
  char name[96];snprintf(name,sizeof(name),"VS_%08X_%zu_%u",sh.crc,sh.bytes.size(),geometryCount[sh.crc]);
  auto stem=geometryPath/name;
  std::ofstream bytecode(stem.string()+".cso",std::ios::binary);bytecode.write(reinterpret_cast<const char*>(sh.bytes.data()),sh.bytes.size());
  ComPtr<ID3DBlob> dis;if(SUCCEEDED(D3DDisassemble(sh.bytes.data(),sh.bytes.size(),0,nullptr,&dis))){
   std::ofstream f(stem.string()+".asm",std::ios::binary);f.write(reinterpret_cast<const char*>(dis->GetBufferPointer()),dis->GetBufferSize());
  }
  std::ofstream meta(stem.string()+".txt");meta<<"ms="<<now-start<<" indices="<<indices<<" viewport="<<vp.Width<<"x"<<vp.Height<<" rtFmt="<<td.Format<<" depthFmt="<<dd.Format<<"\n";
  ComPtr<ID3D11Device> dev;c->GetDevice(&dev);
  for(UINT i=0;i<14;i++){
   ComPtr<ID3D11Buffer> cb;UINT first=0,count=0;c->VSGetConstantBuffers1(i,1,&cb,&first,&count);if(!cb)continue;
   D3D11_BUFFER_DESC bd{};cb->GetDesc(&bd);uint64_t off=uint64_t(first)*16;
   if(off>=bd.ByteWidth)continue;
   uint64_t len=count?std::min(uint64_t(count)*16,uint64_t(bd.ByteWidth)-off):uint64_t(bd.ByteWidth)-off;
   meta<<"b"<<i<<" bytes="<<bd.ByteWidth<<" first16="<<first<<" count16="<<count<<" captured="<<len<<"\n";
   if(!len||len>16384||len%16)continue;
   D3D11_BUFFER_DESC rd{};rd.ByteWidth=UINT(len);rd.Usage=D3D11_USAGE_STAGING;rd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
   ComPtr<ID3D11Buffer> stage;if(FAILED(dev->CreateBuffer(&rd,nullptr,&stage)))continue;
   D3D11_BOX box{};box.left=UINT(off);box.right=UINT(off+len);box.bottom=box.back=1;
   c->CopySubresourceRegion(stage.Get(),0,0,0,0,cb.Get(),0,&box);
   D3D11_MAPPED_SUBRESOURCE m{};if(FAILED(c->Map(stage.Get(),0,D3D11_MAP_READ,0,&m)))continue;
   std::vector<char> data(size_t(len),0);memcpy(data.data(),m.pData,size_t(len));c->Unmap(stage.Get(),0);
   std::ofstream f(stem.string()+"_b"+std::to_string(i)+".bin",std::ios::binary);f.write(data.data(),data.size());
  }
  ++geometryCaptured;
 }catch(...){geometryBegin=0;log("[PaybackCamera] Geometry probe stopped after error.");}
}
bool Draw(command_list* c,uint32_t v,uint32_t n,uint32_t first,uint32_t fi){
 if(inside||v<3||v>6||n!=1)return false;
 capture(c,false,v,n,0);
 return Override(c,false,[&](ID3D11DeviceContext* ctx){ctx->DrawInstanced(v,n,first,fi);});
}
bool DrawIndexed(command_list* c,uint32_t v,uint32_t n,uint32_t first,int32_t base,uint32_t fi){
 GeometryProbe(c,v);
 if(inside||v<3||v>6||n!=1)return false;
 capture(c,false,v,n,1);
 return Override(c,false,[&](ID3D11DeviceContext* ctx){ctx->DrawIndexedInstanced(v,n,first,base,fi);});
}
bool Dispatch(command_list* c,uint32_t x,uint32_t y,uint32_t z){
 if(inside||x<4||y<4||z!=1)return false;
 capture(c,true,x,y,z);
 if(rockportEnabled&&!rockportFault&&rockport.load()>0&&c->get_device()->get_api()==device_api::d3d11){
  auto* ctx=reinterpret_cast<ID3D11DeviceContext*>(c->get_native());
  if(ctx&&ctx->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE){
   ComPtr<ID3D11ComputeShader> sh;ctx->CSGetShader(&sh,nullptr,nullptr);bool match=false;
   {std::scoped_lock g(lock);match=compositeTargets.count(reinterpret_cast<uint64_t>(sh.Get()))!=0;}
   if(match){
    Guard guard;bool issued=false;
    try{
     PaybackRockport::Params p{rockport.load()/100.f,contrast.load()/100.f,saturation.load()/100.f,vibrancy.load()/100.f,temperature.load()/100.f,shadowTint.load()/100.f,highlightWarmth.load()/100.f,crush.load()/100.f,vignette.load()/100.f,{0,0,0}};
     if(rockportState.composite(ctx,p,x,y,[&]{ctx->Dispatch(x,y,z);issued=true;})){if(++rockportApplied==1)log("[PaybackRockport] Final compositor scene grade applied.");return true;}
     if(++rockportSkipped==1)log("[PaybackRockport] Final composite bindings unsupported.");
    }catch(...){rockportFault=true;log("[PaybackRockport] Final composite grade suspended after error.");}
    if(issued)return true;
   }
  }
 }
 return Override(c,true,[&](ID3D11DeviceContext* ctx){ctx->Dispatch(x,y,z);},x,y);
}
void DestroyDevice(device* d){
 if(d->get_api()!=device_api::d3d11)return;
 if(postFX.device.Get()==reinterpret_cast<ID3D11Device*>(d->get_native()))postFX=PaybackPostFX::Patch{};
 if(blurState.device.Get()==reinterpret_cast<ID3D11Device*>(d->get_native()))blurState=PaybackBlur::State{};
 if(nativeBlurState.device.Get()==reinterpret_cast<ID3D11Device*>(d->get_native()))nativeBlurState=PaybackNativeBlur::State{};
 if(cameraDevice.Get()==reinterpret_cast<ID3D11Device*>(d->get_native())){cameraReadback.Reset();cameraDevice.Reset();}
 if(rockportState.device.Get()==reinterpret_cast<ID3D11Device*>(d->get_native()))rockportState=PaybackRockport::State{};
 auto& backend=PaybackDLAA::instance();if(backend.device.Get()==reinterpret_cast<ID3D11Device*>(d->get_native())){backend.shutdown();backend=PaybackDLAA::Backend{};dlaaWasEnabled=false;}
}
void Overlay(effect_runtime*){
 std::scoped_lock g(lock);
 ImGui::TextUnformatted("Payback Enhanced - Native SDR alpha 0.7.2 (camera source probe)");
 ImGui::TextUnformatted("Stock tone mapper and swapchain. No HDR hooks.");
 bool v=enabled.load();if(ImGui::Checkbox("Enable verified native controls",&v)){enabled=v;reshade::set_config_value(nullptr,section,"Enabled",v);}
 auto slider=[&](const char* label,const char* key,std::atomic<int>& value,int lo,int hi,unsigned k){
  int p=value.load();ImGui::BeginDisabled(matches[k].load()==0);
  if(ImGui::SliderInt(label,&p,lo,hi,"%d%%")){value=p;reshade::set_config_value(nullptr,section,key,p);}
  ImGui::EndDisabled();
 };
 slider("Film grain","FilmGrain",grain,0,100,0);
 slider("Post-TAA sharpening","StockSharpening",sharp,0,200,1);
 slider("AO intensity (experimental)","AOIntensity",ao,0,200,2);
 slider("Bloom intensity","BloomIntensity",bloom,0,300,0);
 ImGui::Text("Matched draws: grain %u | TAA %u | AO %u",matches[0].load(),matches[1].load(),matches[2].load());
 ImGui::Text("Patched draws: grain %u | TAA %u | AO %u",applied[0].load(),applied[1].load(),applied[2].load());
 ImGui::Text("Skipped overrides: %u",skipped.load());
 if(fault)ImGui::TextUnformatted("Native override error: restart, see ReShade.log.");
 ImGui::TextUnformatted("Unmatched shaders stay stock; controls remain disabled.");
 ImGui::Separator();
 ImGui::TextUnformatted("Motion Blur");
 int bm=blurMode.load();if(ImGui::Combo("Blur mode",&bm,"Original (stock)\0Enhanced Native\0Vector (experimental)\0")){blurMode=bm;reshade::set_config_value(nullptr,section,"BlurMode",bm);}
 if(bm==1){
 int ns=nativeShutter.load();if(ImGui::SliderInt("Native shutter speed",&ns,0,200,"%d%%")){nativeShutter=ns;reshade::set_config_value(nullptr,section,"NativeShutter",ns);}
 bool nq=nativeHighSamples.load();if(ImGui::Checkbox("Enhanced native sampling (up to 32)",&nq)){nativeHighSamples=nq;reshade::set_config_value(nullptr,section,"NativeHighSamples",nq);}
 ImGui::TextUnformatted("100% = stock length; 0% = no blur on matched pass.");
 ImGui::TextUnformatted("Original shader retained. Stock adaptive sampling by default.");
 }
 if(bm==2){
 auto bs=[&](const char* label,const char* key,std::atomic<int>& value,int max){int p=value.load();ImGui::BeginDisabled(blurMatches.load()==0);if(ImGui::SliderInt(label,&p,0,max,"%d%%")){value=p;reshade::set_config_value(nullptr,section,key,p);}ImGui::EndDisabled();};
 bs("Shutter speed","Shutter",shutter,200);ImGui::TextUnformatted("Samples: 32");
 bs("Depth / motion rejection","Rejection",rejection,100);bs("Silhouette protection","Silhouette",silhouette,100);bs("Bright trail rejection","BrightTrails",trails,100);
 bs("Headlight trail rejection","HeadlightTrails",headlights,100);
 }
 ImGui::Text("MB matched %u | applied %u | skipped %u",blurMatches.load(),blurApplied.load(),blurSkipped.load());
 if(blurFault)ImGui::TextUnformatted("VMB suspended after error; restart.");
 ImGui::Separator();
 ImGui::TextUnformatted("Rockport atmosphere (native SDR scene)");
 bool rv=rockportEnabled.load();if(ImGui::Checkbox("Enable Rockport atmosphere",&rv)){rockportEnabled=rv;reshade::set_config_value(nullptr,section,"RockportEnabled",rv);}
 auto rs=[&](const char* label,const char* key,std::atomic<int>& val,int lo,int hi){int p=val.load();if(ImGui::SliderInt(label,&p,lo,hi,"%d%%")){val=p;reshade::set_config_value(nullptr,section,key,p);}};
 rs("Rockport intensity","RockportIntensity",rockport,0,200);
 rs("Contrast","Contrast",contrast,50,150);
 rs("Saturation","Saturation",saturation,0,200);
 rs("Vibrancy","Vibrancy",vibrancy,0,200);
 rs("Color temperature","Temperature",temperature,-100,100);
 rs("Shadow tint","ShadowTint",shadowTint,0,100);
 rs("Highlight warmth","HighlightWarmth",highlightWarmth,0,100);
 rs("Black crush","BlackCrush",crush,0,100);
 rs("Vignette","Vignette",vignette,0,100);
 if(ImGui::Button("Apply Rockport recommended preset")){
  auto set=[&](const char* key,std::atomic<int>& v,int p){v=p;reshade::set_config_value(nullptr,section,key,p);};
  rockportEnabled=true;enabled=true;reshade::set_config_value(nullptr,section,"RockportEnabled",true);reshade::set_config_value(nullptr,section,"Enabled",true);
  set("RockportIntensity",rockport,100);set("Contrast",contrast,112);set("Saturation",saturation,88);set("Vibrancy",vibrancy,92);
  set("Temperature",temperature,-10);set("ShadowTint",shadowTint,18);set("HighlightWarmth",highlightWarmth,8);set("BlackCrush",crush,10);set("Vignette",vignette,12);
  set("BloomIntensity",bloom,135);set("AOIntensity",ao,140);set("FilmGrain",grain,0);set("StockSharpening",sharp,0);
 }
 ImGui::Text("Rockport applied %u | skipped %u",rockportApplied.load(),rockportSkipped.load());
 if(rockportFault)ImGui::TextUnformatted("Rockport suspended after error; restart.");
 ImGui::Separator();
 ImGui::TextUnformatted("NVIDIA DLAA (native resolution diagnostic)");
 bool dv=dlaaEnabled.load();ImGui::BeginDisabled(dlaaFault.load());if(ImGui::Checkbox("Enable DLAA",&dv))dlaaEnabled=dv;ImGui::EndDisabled();
 ImGui::Text("DLAA: %s",dlaaFault.load()?"FAULT - native TAA":!dlaaEnabled.load()?"OFF":dlaaReplaced.load()?"ON - output copied":"Waiting for valid output");
 ImGui::Text("Evaluations %u | Display replacements %u | Temporary skips %u",dlaaEvaluated.load(),dlaaReplaced.load(),dlaaSkipped.load());
 ImGui::Text("Overlay FPS (approx.): %.1f",ImGui::GetIO().Framerate);
 ImGui::TextUnformatted("Use 100% render scale, TAA on. F9 emergency off. Opt-in each boot.");
 ImGui::TextUnformatted("Current-frame jitter readback may reduce FPS.");
 ImGui::TextUnformatted("Clarity / DLSS SR: mapping pending.");
 ImGui::Separator();
 ImGui::TextUnformatted("Camera source trace (no external console required)");
 if(ImGui::Button("Trace camera source (12 sec, 2 sec delay)")){
  try{PaybackCameraSource::arm(root/("CameraSource-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(++serial)));}
  catch(...){PaybackCameraSource::stop();}
 }
 ImGui::Text("Mapped buffers %u | Camera matches %u / 12 | Call stacks %u",PaybackCameraSource::mapsSeen.load(),PaybackCameraSource::hits.load(),PaybackCameraSource::unique.load());
 if(ImGui::Button("Stop camera source trace"))PaybackCameraSource::stop();
 ImGui::TextUnformatted("Read-only upload trace. No camera override yet.");
 ImGui::Separator();
 ImGui::TextUnformatted("Camera projection probe (read-only)");
 int tag=cameraTag.load();if(ImGui::Combo("Camera being tested",&tag,"Dynamic chase\0Near chase\0Far chase\0Hood / bumper\0Other\0"))cameraTag=tag;
 if(ImGui::Button("Capture camera FOV (12 sec, 2 sec delay)")){
  try{
   std::filesystem::create_directories(root);cameraPath=root/("CameraFOV-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(++serial)+".csv");
   std::ofstream f(cameraPath);f<<"ms,camera_tag,width,height,vertical_deg,horizontal_deg,jitter_x,jitter_y,first16,count16";
   for(unsigned i=44;i<76;i++)f<<",cb_"<<i;f<<"\n";f.close();
   cameraSamples=0;cameraFov=0;auto now=GetTickCount64();cameraEnd=now+14000;cameraStart=now+2000;
  }catch(...){cameraStart=0;cameraEnd=0;}
 }
 if(ImGui::Button("Stop camera capture"))cameraStart=0;
 ImGui::Text("Samples %u | Last vertical FOV %.2f deg",cameraSamples.load(),cameraFov.load());
 ImGui::TextUnformatted("CameraFOV-*.csv in PaybackRenderTrace. No camera override yet.");
 if(ImGui::Button("Capture geometry camera (12 sec, 2 sec delay)")){
  try{
   geometryPath=root/("CameraGeometry-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(++serial));
   std::filesystem::create_directories(geometryPath);geometrySeen.clear();geometryCount.clear();geometryCaptured=0;geometryLast=0;
   auto now=GetTickCount64();geometryEnd=now+14000;geometryBegin=now+2000;
  }catch(...){geometryBegin=0;}
 }
 ImGui::Text("Geometry captures %u / 16",geometryCaptured.load());
 if(ImGui::Button("Stop geometry capture"))geometryBegin=0;
 ImGui::Separator();
 ImGui::TextUnformatted("Integrated read-only rendering capture");
 ImGui::Text("Stored shader bytes: %zu | Captured passes: %u / 160",bytesStored,captures);
 ImGui::TextUnformatted("Close overlay after starting. Brief stutter is expected.");
 if(ImGui::Button("Capture next scene (1 sec delay)")){
  try{folder=root/(std::to_string(GetCurrentProcessId())+"-"+std::to_string(++serial));std::filesystem::create_directories(folder);seen.clear();captures=0;begin=GetTickCount64()+1000;end=begin+8000;}
  catch(...){begin=end=0;}
 }
 if(ImGui::Button("Stop capture"))begin=end=0;
 ImGui::TextUnformatted("Output: PaybackRenderTrace folder beside game EXE.");
 ImGui::TextUnformatted("Capture is read-only; disable overrides for baseline.");
}
}
extern "C" __declspec(dllexport) const char* NAME="NFS Payback Enhanced SDR";
extern "C" __declspec(dllexport) const char* DESCRIPTION="Stock SDR native controls with exact shader matching and integrated render probe.";
extern "C" __declspec(dllexport) bool AddonInit(HMODULE addon,HMODULE reshade_module){
 if(!reshade::register_addon(addon,reshade_module))return false;
 wchar_t exe[32768]{};GetModuleFileNameW(nullptr,exe,32768);const wchar_t* b=wcsrchr(exe,L'\\');b=b?b+1:exe;
 if(_wcsicmp(b,L"NeedForSpeedPayback.exe")!=0){reshade::unregister_addon(addon,reshade_module);return false;}
 root=std::filesystem::path(exe).parent_path()/L"PaybackRenderTrace";
 try{auto p=std::filesystem::path(exe).parent_path()/L"PaybackNGX";std::filesystem::create_directories(p);ngxDataDir=p.wstring();}catch(...){dlaaFault=true;}
 bool v=false;reshade::get_config_value(nullptr,section,"Enabled",v);enabled=v;
 int p=0;reshade::get_config_value(nullptr,section,"FilmGrain",p);grain=std::clamp(p,0,100);
 p=0;reshade::get_config_value(nullptr,section,"StockSharpening",p);sharp=std::clamp(p,0,200);
 p=100;reshade::get_config_value(nullptr,section,"AOIntensity",p);ao=std::clamp(p,0,200);
 p=100;reshade::get_config_value(nullptr,section,"BloomIntensity",p);bloom=std::clamp(p,0,300);
 int bm=1;reshade::get_config_value(nullptr,section,"BlurMode",bm);blurMode=std::clamp(bm,0,2);
 int ns=100;reshade::get_config_value(nullptr,section,"NativeShutter",ns);nativeShutter=std::clamp(ns,0,200);
 bool nq=false;reshade::get_config_value(nullptr,section,"NativeHighSamples",nq);nativeHighSamples=nq;
 p=50;reshade::get_config_value(nullptr,section,"Shutter",p);shutter=std::clamp(p,0,200);
 p=50;reshade::get_config_value(nullptr,section,"Rejection",p);rejection=std::clamp(p,0,100);
 p=0;reshade::get_config_value(nullptr,section,"Silhouette",p);silhouette=std::clamp(p,0,100);
 p=0;reshade::get_config_value(nullptr,section,"BrightTrails",p);trails=std::clamp(p,0,100);
 p=70;reshade::get_config_value(nullptr,section,"HeadlightTrails",p);headlights=std::clamp(p,0,100);
 bool rv=false;reshade::get_config_value(nullptr,section,"RockportEnabled",rv);rockportEnabled=rv;
 auto read=[&](const char* key,std::atomic<int>& v,int def,int lo,int hi){int n=def;reshade::get_config_value(nullptr,section,key,n);v=std::clamp(n,lo,hi);};
 read("RockportIntensity",rockport,100,0,200);read("Contrast",contrast,112,50,150);read("Saturation",saturation,88,0,200);read("Vibrancy",vibrancy,92,0,200);
 read("Temperature",temperature,-10,-100,100);read("ShadowTint",shadowTint,18,0,100);read("HighlightWarmth",highlightWarmth,8,0,100);read("BlackCrush",crush,10,0,100);read("Vignette",vignette,12,0,100);
 reshade::register_event<Event::destroy_device>(DestroyDevice);
 reshade::register_event<Event::map_buffer_region>(PaybackCameraSource::onMap);
 reshade::register_event<Event::unmap_buffer_region>(PaybackCameraSource::onUnmap);
 reshade::register_event<Event::update_buffer_region>(PaybackCameraSource::onUpdate);
 reshade::register_event<Event::update_buffer_region_command>(PaybackCameraSource::onUpdateCommand);
 reshade::register_event<Event::init_pipeline>(InitPipeline);reshade::register_event<Event::destroy_pipeline>(DestroyPipeline);
 reshade::register_event<Event::draw>(Draw);reshade::register_event<Event::draw_indexed>(DrawIndexed);reshade::register_event<Event::dispatch>(Dispatch);
 reshade::register_overlay("NFS Payback Enhanced SDR",Overlay);return true;
}
extern "C" __declspec(dllexport) void AddonUninit(HMODULE addon,HMODULE reshade_module){
 reshade::unregister_overlay("NFS Payback Enhanced SDR",Overlay);
 reshade::unregister_event<Event::draw>(Draw);reshade::unregister_event<Event::draw_indexed>(DrawIndexed);reshade::unregister_event<Event::dispatch>(Dispatch);
 reshade::unregister_event<Event::init_pipeline>(InitPipeline);reshade::unregister_event<Event::destroy_pipeline>(DestroyPipeline);
 reshade::unregister_event<Event::destroy_device>(DestroyDevice);
 reshade::unregister_event<Event::map_buffer_region>(PaybackCameraSource::onMap);
 reshade::unregister_event<Event::unmap_buffer_region>(PaybackCameraSource::onUnmap);
 reshade::unregister_event<Event::update_buffer_region>(PaybackCameraSource::onUpdate);
 reshade::unregister_event<Event::update_buffer_region_command>(PaybackCameraSource::onUpdateCommand);
 PaybackCameraSource::stop();
 PaybackDLAA::instance().shutdown();shaders.clear();vertexShaders.clear();seen.clear();nativeTargets.clear();blurTargets.clear();compositeTargets.clear();blurState=PaybackBlur::State{};nativeBlurState=PaybackNativeBlur::State{};rockportState=PaybackRockport::State{};postFX=PaybackPostFX::Patch{};reshade::unregister_addon(addon,reshade_module);
}
