#pragma once
#include <d3d11_1.h>
#include <wrl/client.h>
#include "payback_blur.inc"
namespace PaybackBlur {
using Microsoft::WRL::ComPtr;
struct State{
 ComPtr<ID3D11Device> device;
 ComPtr<ID3D11PixelShader> shader;
 ComPtr<ID3D11Buffer> controls;
 bool init(ID3D11Device* d){
  if(device.Get()==d&&shader&&controls)return true;
  *this=State{};device=d;
  if(FAILED(d->CreatePixelShader(kPaybackBlur,sizeof(kPaybackBlur),nullptr,&shader)))return false;
  D3D11_BUFFER_DESC bd{};bd.ByteWidth=32;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
  return SUCCEEDED(d->CreateBuffer(&bd,nullptr,&controls));
 }
 template<class Issue> bool apply(ID3D11DeviceContext* ctx,int shutter,int reject,int silhouette,int trails,int headlights,Issue issue){
  ComPtr<ID3D11DeviceContext1> c;if(FAILED(ctx->QueryInterface(IID_PPV_ARGS(&c))))return false;
  // Validate the capture's depth, HDR scene, local vectors, tiles, and vector/depth
  // resources before using the same native decoder. No assumptions about screen size.
  const DXGI_FORMAT fmt[]={DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,
    DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R16G16_FLOAT};
  D3D11_TEXTURE2D_DESC td[5]{};
  for(UINT i=0;i<5;++i){
   ComPtr<ID3D11ShaderResourceView> v;c->PSGetShaderResources(i,1,&v);
   if(!v)return false;D3D11_SHADER_RESOURCE_VIEW_DESC vd{};v->GetDesc(&vd);
   if(vd.Format!=fmt[i]||vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||vd.Texture2D.MostDetailedMip!=0)return false;
   ComPtr<ID3D11Resource> r;v->GetResource(&r);ComPtr<ID3D11Texture2D> t;if(FAILED(r.As(&t)))return false;
   t->GetDesc(&td[i]);if(td[i].ArraySize!=1||td[i].SampleDesc.Count!=1)return false;
  }
  for(UINT i:{0u,2u})if(td[i].Width!=td[1].Width||td[i].Height!=td[1].Height)return false;
  ComPtr<ID3D11Buffer> native;UINT nf=0,nc=0;c->PSGetConstantBuffers1(0,1,&native,&nf,&nc);
  if(!native||nc!=16)return false;
  D3D11_BUFFER_DESC nd{};native->GetDesc(&nd);if(uint64_t(nf)*16+256>nd.ByteWidth)return false;
  ComPtr<ID3D11RenderTargetView> rt;c->OMGetRenderTargets(1,&rt,nullptr);
  if(!rt)return false;D3D11_RENDER_TARGET_VIEW_DESC rd{};rt->GetDesc(&rd);
  if(rd.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT||rd.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||rd.Texture2D.MipSlice!=0)return false;
  ComPtr<ID3D11Resource> rr;rt->GetResource(&rr);ComPtr<ID3D11Texture2D> dst;if(FAILED(rr.As(&dst)))return false;
  D3D11_TEXTURE2D_DESC dd{};dst->GetDesc(&dd);if(dd.Width!=td[1].Width||dd.Height!=td[1].Height)return false;
  ComPtr<ID3D11Device> dev;c->GetDevice(&dev);if(!init(dev.Get()))return false;
  ComPtr<ID3D11PixelShader> original;c->PSGetShader(&original,nullptr,nullptr);
  ComPtr<ID3D11Buffer> old;UINT first=0,count=0;c->PSGetConstantBuffers1(13,1,&old,&first,&count);
  struct Restore{
   ID3D11DeviceContext1* c;ID3D11PixelShader* ps;ID3D11Buffer* cb;UINT first,count;
   ~Restore(){c->PSSetShader(ps,nullptr,0);if(cb)c->PSSetConstantBuffers1(13,1,&cb,&first,&count);else c->PSSetConstantBuffers(13,1,&cb);}
  } restore{c.Get(),original.Get(),old.Get(),first,count};
  // Heat's centered vector path; 32 taps, shutter percentage scales span.
  const float v[8]={float(shutter)*2.0f,100.0f,32.0f,float(reject),1.0f,float(silhouette),float(trails),float(headlights)};
  c->UpdateSubresource(controls.Get(),0,nullptr,v,0,0);
  c->PSSetShader(shader.Get(),nullptr,0);c->PSSetConstantBuffers(13,1,controls.GetAddressOf());
  issue(ctx);return true;
 }
};
}
