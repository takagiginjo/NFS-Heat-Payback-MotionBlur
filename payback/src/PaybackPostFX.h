#pragma once
// GPU-only copy/scale of the captured native CB0 window. Never write the game's
// original shared ring buffer. Exact shader identity checked by the caller.
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include "../../enhanced/src/state-guard-test/HeatContextStateGuard.h"
namespace PaybackPostFX {
using Microsoft::WRL::ComPtr;
enum class Kind : UINT { Grain=0, Sharpen=1, AO=2 };
struct Patch {
 ComPtr<ID3D11Device> device;
 ComPtr<ID3DDeviceContextState> isolated;
 ComPtr<ID3D11ComputeShader> shader;
 ComPtr<ID3D11Buffer> settings;
 struct Slot {ComPtr<ID3D11Buffer> scratch,constant;ComPtr<ID3D11UnorderedAccessView> uav;};
 Slot slots[2]; // exactly 256-byte tonemap / 512-byte TAA and AO windows
 bool init(ID3D11Device* d){
  if(device.Get()==d&&shader)return true;
  *this=Patch{};
  device=d;
  if(FAILED(HeatBridge::CreateIsolatedContextState(d,&isolated)))return false;
  const char* code=R"(
RWByteAddressBuffer dst : register(u0);
cbuffer Settings:register(b0){uint kind;float scale;float radius;float bloom;}
[numthreads(1,1,1)]void main(){
 if(kind==0){
  uint3 v=dst.Load3(16); // Payback grain: cb0[1].xyz
  dst.Store3(16,asuint(asfloat(v)*scale));
  uint3 b=dst.Load3(112); // Payback bloom: cb0[7].xyz, preserve .w
  dst.Store3(112,asuint(asfloat(b)*bloom));
 }else if(kind==1){
  dst.Store(364,asuint(asfloat(dst.Load(364))*scale)); // cb0[22].w: display sharpening only
 }else{
  dst.Store(48,asuint(asfloat(dst.Load(48))*scale)); // cb0[3].x: AO exponent
 }
})";
  ComPtr<ID3DBlob> blob,errors;
  if(FAILED(D3DCompile(code,strlen(code),"PaybackPostFX",nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&errors)))return false;
  if(FAILED(d->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader)))return false;
  D3D11_BUFFER_DESC b{};b.ByteWidth=16;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
  if(FAILED(d->CreateBuffer(&b,nullptr,&settings)))return false;
  for(UINT i=0;i<2;++i){
   auto& s=slots[i];D3D11_BUFFER_DESC rd{};rd.ByteWidth=i?512:256;
   rd.BindFlags=D3D11_BIND_UNORDERED_ACCESS;rd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
   if(FAILED(d->CreateBuffer(&rd,nullptr,&s.scratch)))return false;
   D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};ud.Format=DXGI_FORMAT_R32_TYPELESS;ud.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
   ud.Buffer.NumElements=rd.ByteWidth/4;ud.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;
   if(FAILED(d->CreateUnorderedAccessView(s.scratch.Get(),&ud,&s.uav)))return false;
   rd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;rd.MiscFlags=0;
   if(FAILED(d->CreateBuffer(&rd,nullptr,&s.constant)))return false;
  }
  return true;
 }
 template<class Issue> bool apply(ID3D11DeviceContext* ctx,Kind kind,int percent,Issue issue,int radius=100,int bloom=100){
  if(percent==100&&(kind!=Kind::Grain||bloom==100))return false;
  const bool ps=kind==Kind::Grain;const UINT size=kind==Kind::Sharpen?512:256;
  ComPtr<ID3D11DeviceContext1> c;if(FAILED(ctx->QueryInterface(IID_PPV_ARGS(&c))))return false;
  ComPtr<ID3D11Buffer> orig;UINT first=0,count=0;
  if(ps)c->PSGetConstantBuffers1(0,1,&orig,&first,&count);else c->CSGetConstantBuffers1(0,1,&orig,&first,&count);
  if(!orig||count!=size/16)return false;
  D3D11_BUFFER_DESC d{};orig->GetDesc(&d);
  if(uint64_t(first)*16+size>d.ByteWidth)return false;
  ComPtr<ID3D11Device> dev;c->GetDevice(&dev);
  if(!init(dev.Get())){*this=Patch{};return false;}
  auto& slot=slots[size==512?1:0];
  {
   HeatBridge::ContextStateGuard guard(c.Get(),isolated.Get());
   // Work on an isolated context state; the original render targets, shader
   // and dynamic constant-buffer range are restored before issuing the draw.
   c->ClearState();
   D3D11_BOX box{};box.left=first*16;box.right=box.left+size;box.bottom=box.back=1;
   c->CopySubresourceRegion(slot.scratch.Get(),0,0,0,0,orig.Get(),0,&box);
   struct {UINT kind;float scale,radius,bloom;} v{static_cast<UINT>(kind),std::clamp(percent,0,200)/100.0f,1.0f,std::clamp(bloom,0,300)/100.0f};
   c->UpdateSubresource(settings.Get(),0,nullptr,&v,0,0);
   c->CSSetShader(shader.Get(),nullptr,0);c->CSSetConstantBuffers(0,1,settings.GetAddressOf());
   c->CSSetUnorderedAccessViews(0,1,slot.uav.GetAddressOf(),nullptr);c->Dispatch(1,1,1);
   ID3D11UnorderedAccessView* none=nullptr;c->CSSetUnorderedAccessViews(0,1,&none,nullptr);
   c->CopyResource(slot.constant.Get(),slot.scratch.Get());
  }
  struct Restore{
   ID3D11DeviceContext1* c;ID3D11Buffer* original;UINT first,count;bool ps;
   ~Restore(){if(ps)c->PSSetConstantBuffers1(0,1,&original,&first,&count);else c->CSSetConstantBuffers1(0,1,&original,&first,&count);}
  } restore{c.Get(),orig.Get(),first,count,ps};
  ID3D11Buffer* replacement=slot.constant.Get();UINT zero=0,num=size/16;
  if(ps)c->PSSetConstantBuffers1(0,1,&replacement,&zero,&num);else c->CSSetConstantBuffers1(0,1,&replacement,&zero,&num);
  issue();
  return true;
 }
};
}
