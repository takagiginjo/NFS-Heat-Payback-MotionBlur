#include <algorithm>
#pragma once
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdint>
#include <cstring>
#include "../../enhanced/src/state-guard-test/HeatContextStateGuard.h"
namespace PaybackNativeBlur {
using Microsoft::WRL::ComPtr;
// Keep the original PS C3C044E3 bytecode, tile selection, pair weights,
// depth tests and adaptive sampling. Only scale its input velocity lengths.
// At 100% with stock sample count no intervention is necessary.
struct Surface {
 ComPtr<ID3D11Texture2D> tex;
 ComPtr<ID3D11ShaderResourceView> srv;
 ComPtr<ID3D11UnorderedAccessView> uav;
 UINT w=0,h=0;
 bool ensure(ID3D11Device* d,UINT width,UINT height,DXGI_FORMAT f){
  if(tex&&srv&&uav&&w==width&&h==height)return true;
  *this=Surface{};
  D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=height;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
  td.Format=f;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
  if(FAILED(d->CreateTexture2D(&td,nullptr,&tex))||FAILED(d->CreateShaderResourceView(tex.Get(),nullptr,&srv))||FAILED(d->CreateUnorderedAccessView(tex.Get(),nullptr,&uav)))return false;
  w=width;h=height;return true;
 }
};
struct State {
 ComPtr<ID3D11Device> device;
 ComPtr<ID3DDeviceContextState> isolated;
 ComPtr<ID3D11ComputeShader> scaleShader,cbShader;
 ComPtr<ID3D11Buffer> settings,raw,constant;
 ComPtr<ID3D11UnorderedAccessView> rawUAV;
 Surface tiles,velocityDepth;
 bool init(ID3D11Device* d){
  if(device.Get()==d&&isolated&&scaleShader&&cbShader&&settings&&raw&&constant&&rawUAV)return true;
  *this=State{};device=d;
  if(FAILED(HeatBridge::CreateIsolatedContextState(d,&isolated)))return false;
  const char* code=R"(
Texture2D<float4> srcTile:register(t0);
Texture2D<float2> srcVD:register(t1);
RWTexture2D<float4> dstTile:register(u0);
RWTexture2D<float2> dstVD:register(u1);
RWByteAddressBuffer dstCB:register(u2);
cbuffer Settings:register(b0){float shutter;uint samples;float density;uint pad;}
[numthreads(8,8,1)] void Scale(uint3 id:SV_DispatchThreadID){
 uint w,h;dstTile.GetDimensions(w,h);
 if(id.x<w&&id.y<h){float4 a=srcTile.Load(int3(id.xy,0));a.xyw*=shutter;dstTile[id.xy]=a;}
 dstVD.GetDimensions(w,h);
 if(id.x<w&&id.y<h){float2 v=srcVD.Load(int3(id.xy,0));v.x*=shutter;dstVD[id.xy]=v;}
}
[numthreads(1,1,1)]void Constants(){
 dstCB.Store(12,asuint(asfloat(dstCB.Load(12))*shutter));
 if(samples!=0){dstCB.Store(0,samples);dstCB.Store(16,asuint(asfloat(dstCB.Load(16))*density));}
}
)";
  auto compile=[&](const char* entry,ComPtr<ID3D11ComputeShader>& dst){
   ComPtr<ID3DBlob> b,e;
   return SUCCEEDED(D3DCompile(code,strlen(code),"PaybackNativeBlur",nullptr,nullptr,entry,"cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&b,&e))&&SUCCEEDED(d->CreateComputeShader(b->GetBufferPointer(),b->GetBufferSize(),nullptr,&dst));
  };
  if(!compile("Scale",scaleShader)||!compile("Constants",cbShader))return false;
  D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
  if(FAILED(d->CreateBuffer(&bd,nullptr,&settings)))return false;
  bd.ByteWidth=64;bd.BindFlags=D3D11_BIND_UNORDERED_ACCESS;bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
  if(FAILED(d->CreateBuffer(&bd,nullptr,&raw)))return false;
  D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};ud.Format=DXGI_FORMAT_R32_TYPELESS;ud.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;ud.Buffer.NumElements=16;ud.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;
  if(FAILED(d->CreateUnorderedAccessView(raw.Get(),&ud,&rawUAV)))return false;
  bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;bd.MiscFlags=0;
  return SUCCEEDED(d->CreateBuffer(&bd,nullptr,&constant));
 }
 template<class Issue> bool apply(ID3D11DeviceContext* ctx,int percent,bool quality,Issue issue){
  if(percent==100&&!quality)return false;
  ComPtr<ID3D11DeviceContext1> c;if(FAILED(ctx->QueryInterface(IID_PPV_ARGS(&c))))return false;
  ComPtr<ID3D11ShaderResourceView> in[5];D3D11_TEXTURE2D_DESC td[5]{};
  const DXGI_FORMAT fmt[]={DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R16G16_FLOAT};
  for(UINT i=0;i<5;i++){
   c->PSGetShaderResources(i,1,&in[i]);if(!in[i])return false;
   D3D11_SHADER_RESOURCE_VIEW_DESC sd{};in[i]->GetDesc(&sd);
   if(sd.Format!=fmt[i]||sd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||sd.Texture2D.MostDetailedMip!=0)return false;
   ComPtr<ID3D11Resource> r;in[i]->GetResource(&r);ComPtr<ID3D11Texture2D> t;if(FAILED(r.As(&t)))return false;
   t->GetDesc(&td[i]);if(td[i].ArraySize!=1||td[i].SampleDesc.Count!=1||!td[i].Width||!td[i].Height||td[i].Width>8192||td[i].Height>8192)return false;
  }
  for(UINT i:{0u,2u})if(td[i].Width!=td[1].Width||td[i].Height!=td[1].Height)return false;
  ComPtr<ID3D11Buffer> orig;UINT first=0,count=0;c->PSGetConstantBuffers1(0,1,&orig,&first,&count);
  if(!orig||(count&&count<4))return false;
  D3D11_BUFFER_DESC bd{};orig->GetDesc(&bd);if(uint64_t(first)*16+64>bd.ByteWidth)return false;
  ComPtr<ID3D11Device> dev;c->GetDevice(&dev);if(!init(dev.Get()))return false;
  if(!tiles.ensure(dev.Get(),td[3].Width,td[3].Height,fmt[3])||!velocityDepth.ensure(dev.Get(),td[4].Width,td[4].Height,fmt[4]))return false;
  {
   HeatBridge::ContextStateGuard guard(c.Get(),isolated.Get());c->ClearState();
   struct {float shutter;UINT samples;float density;UINT pad;} p{float(percent)/100.f,quality?32u:0u,quality?1.6f:1.f,0};
   c->UpdateSubresource(settings.Get(),0,nullptr,&p,0,0);
   D3D11_BOX box{};box.left=first*16;box.right=box.left+64;box.bottom=box.back=1;
   c->CopySubresourceRegion(raw.Get(),0,0,0,0,orig.Get(),0,&box);
   ID3D11ShaderResourceView* srvs[]={in[3].Get(),in[4].Get()};
   ID3D11UnorderedAccessView* uavs[]={tiles.uav.Get(),velocityDepth.uav.Get(),rawUAV.Get()};
   c->CSSetShaderResources(0,2,srvs);c->CSSetUnorderedAccessViews(0,3,uavs,nullptr);
   c->CSSetConstantBuffers(0,1,settings.GetAddressOf());c->CSSetShader(scaleShader.Get(),nullptr,0);
   c->Dispatch((std::max(td[3].Width,td[4].Width)+7)/8,(std::max(td[3].Height,td[4].Height)+7)/8,1);
   c->CSSetShader(cbShader.Get(),nullptr,0);c->Dispatch(1,1,1);
   c->ClearState();c->CopyResource(constant.Get(),raw.Get());
  }
  struct Restore{
   ID3D11DeviceContext1* c;ID3D11ShaderResourceView* views[2];ID3D11Buffer* cb;UINT first,count;
   ~Restore(){c->PSSetShaderResources(3,2,views);c->PSSetConstantBuffers1(0,1,&cb,&first,&count);}
  } restore{c.Get(),{in[3].Get(),in[4].Get()},orig.Get(),first,count};
  ID3D11ShaderResourceView* views[]={tiles.srv.Get(),velocityDepth.srv.Get()};
  c->PSSetShaderResources(3,2,views);c->PSSetConstantBuffers(0,1,constant.GetAddressOf());
  issue(ctx);return true;
 }
};
}
