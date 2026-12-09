#pragma once
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstring>
#include "../../enhanced/src/state-guard-test/HeatContextStateGuard.h"
namespace PaybackRockport {
using Microsoft::WRL::ComPtr;
// Display-referred scene grade, AFTER original LUT/tonemap, BEFORE UI composite.
// No swapchain interception, format upgrades, sharpening or HDR conversion.
struct Params {
 float intensity,contrast,saturation,vibrancy;
 float temperature,shadowTint,highlightWarmth,crush;
 float vignette,pad[3];
};
struct State {
 ComPtr<ID3D11Device> device;
 ComPtr<ID3DDeviceContextState> isolated;
 ComPtr<ID3D11VertexShader> vs;
 ComPtr<ID3D11PixelShader> ps;
 ComPtr<ID3D11RasterizerState> raster;
 ComPtr<ID3D11Buffer> cb;
 ComPtr<ID3D11Texture2D> scene;
 ComPtr<ID3D11ShaderResourceView> srv;
 UINT width=0,height=0;
 bool init(ID3D11Device* d) {
  if(device.Get()==d&&isolated&&vs&&ps&&raster&&cb)return true;
  *this=State{};device=d;
  if(FAILED(HeatBridge::CreateIsolatedContextState(d,&isolated)))return false;
  const char* code=R"(
Texture2D<float4> scene : register(t0);
cbuffer Grade : register(b0) {
 float intensity, contrast, saturation, vibrancy;
 float temperature, shadowTint, highlightWarmth, crush;
 float vignette; float3 padding;
};
float4 vert(uint id:SV_VertexID):SV_Position{
 float2 uv=float2((id<<1)&2,id&2);
 return float4(uv*float2(2,-2)+float2(-1,1),0,1);
}
float4 pixel(float4 pos:SV_Position):SV_Target{
 float4 src=scene.Load(int3(int2(pos.xy),0));
 if(intensity<=0)return src;
 const float3 luma=float3(.212671,.715160,.072169);
 float3 c=src.rgb;
 float y=dot(c,luma);
 // Gentle contrast with a soft highlight shoulder, no added detail sharpening.
 float l=lerp(y,smoothstep(0,1,y),saturate((contrast-1)*2));
 if(contrast<1)l=lerp(y,.5,saturate(1-contrast));
 c*=max(0,l)/max(y,1e-5);
 y=dot(c,luma);
 float chroma=max(c.r,max(c.g,c.b))-min(c.r,min(c.g,c.b));
 float sat=saturation*(1+(vibrancy-1)*(1-saturate(chroma)));
 c=lerp(y.xxx,c,sat);
 float shadows=(1-smoothstep(.08,.55,y))*smoothstep(0,.06,y);
 float highlights=smoothstep(.45,.95,y);
 c*=1+temperature*float3(.40,.03,-.40);
 c+=shadows*shadowTint*float3(-.13,.035,.15);
 c+=highlights*highlightWarmth*float3(.12,.025,-.10);
 // Keep near-black detail: darken with a continuous toe rather than clipping.
 c*=1-crush*(1-smoothstep(.02,.38,y));
 uint w,h;scene.GetDimensions(w,h);
 float2 uv=pos.xy/float2(w,h)*2-1;
 float edge=smoothstep(.25,1.45,dot(uv,uv));
 c*=1-vignette*.45*edge;
 c=saturate(lerp(src.rgb,c,intensity));
 // Original tonemap alpha is Rec.709 luminance, not opacity.
 return float4(c,dot(c,luma));
})";
  ComPtr<ID3DBlob> blob,errors;
  if(FAILED(D3DCompile(code,strlen(code),"PaybackRockport",nullptr,nullptr,"vert","vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&errors)))return false;
  if(FAILED(d->CreateVertexShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&vs)))return false;
  blob.Reset();errors.Reset();
  if(FAILED(D3DCompile(code,strlen(code),"PaybackRockport",nullptr,nullptr,"pixel","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&errors)))return false;
  if(FAILED(d->CreatePixelShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&ps)))return false;
  D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
  if(FAILED(d->CreateRasterizerState(&rd,&raster)))return false;
  D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(Params);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
  return SUCCEEDED(d->CreateBuffer(&bd,nullptr,&cb));
 }
 // The verified final composite consumes t0 scene, t1 UI and t2 calibration LUT.
 // Grade a private scene texture immediately before that dispatch. The original
 // tone mapper (including any alternate nitrous pass) and UI remain untouched.
 ComPtr<ID3D11Texture2D> graded;
 ComPtr<ID3D11RenderTargetView> gradedRT;
 ComPtr<ID3D11ShaderResourceView> gradedSRV;
 UINT gradedW=0,gradedH=0;
 template<class Issue> bool composite(ID3D11DeviceContext* ctx, const Params& p,UINT x,UINT y,Issue issue){
  if(p.intensity<=0)return false;
  ComPtr<ID3D11DeviceContext1> c;if(FAILED(ctx->QueryInterface(IID_PPV_ARGS(&c))))return false;
  ComPtr<ID3D11ShaderResourceView> in,ui,lut;c->CSGetShaderResources(0,1,&in);c->CSGetShaderResources(1,1,&ui);c->CSGetShaderResources(2,1,&lut);
  if(!in||!ui||!lut)return false;
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{},ud{},ld{};in->GetDesc(&sd);ui->GetDesc(&ud);lut->GetDesc(&ld);
  if(sd.Format!=DXGI_FORMAT_R10G10B10A2_UNORM||sd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||sd.Texture2D.MostDetailedMip!=0||ud.Format!=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB||ld.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE1D)return false;
  ComPtr<ID3D11Resource> ir;in->GetResource(&ir);ComPtr<ID3D11Texture2D> input;if(FAILED(ir.As(&input)))return false;
  D3D11_TEXTURE2D_DESC d{};input->GetDesc(&d);
  if(d.ArraySize!=1||d.MipLevels!=1||d.SampleDesc.Count!=1||d.Width<64||d.Height<64||d.Width>8192||d.Height>8192)return false;
  ComPtr<ID3D11UnorderedAccessView> out;c->CSGetUnorderedAccessViews(0,1,&out);if(!out)return false;
  D3D11_UNORDERED_ACCESS_VIEW_DESC od{};out->GetDesc(&od);
  if(od.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||od.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||od.Texture2D.MipSlice!=0)return false;
  ComPtr<ID3D11Resource> orr;out->GetResource(&orr);ComPtr<ID3D11Texture2D> ot;if(FAILED(orr.As(&ot)))return false;
  D3D11_TEXTURE2D_DESC o{};ot->GetDesc(&o);
  if(o.Width!=d.Width||o.Height!=d.Height||x!=(o.Width+63)/64||y!=o.Height)return false;
  ComPtr<ID3D11Device> dev;c->GetDevice(&dev);if(!init(dev.Get()))return false;
  if(!graded||!gradedRT||!gradedSRV||gradedW!=d.Width||gradedH!=d.Height){
   graded.Reset();gradedRT.Reset();gradedSRV.Reset();gradedW=d.Width;gradedH=d.Height;
   d.Format=DXGI_FORMAT_R10G10B10A2_UNORM;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;d.CPUAccessFlags=0;d.MiscFlags=0;
   if(FAILED(dev->CreateTexture2D(&d,nullptr,&graded))||FAILED(dev->CreateRenderTargetView(graded.Get(),nullptr,&gradedRT))||FAILED(dev->CreateShaderResourceView(graded.Get(),nullptr,&gradedSRV)))return false;
  }
  {
   HeatBridge::ContextStateGuard guard(c.Get(),isolated.Get());c->ClearState();
   D3D11_VIEWPORT vp{0,0,float(d.Width),float(d.Height),0,1};
   c->UpdateSubresource(cb.Get(),0,nullptr,&p,0,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
   c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
   c->PSSetShaderResources(0,1,in.GetAddressOf());c->PSSetConstantBuffers(0,1,cb.GetAddressOf());
   c->RSSetState(raster.Get());c->RSSetViewports(1,&vp);c->OMSetRenderTargets(1,gradedRT.GetAddressOf(),nullptr);
   c->Draw(3,0);c->ClearState();
  }
  struct Restore{ID3D11DeviceContext1* c;ID3D11ShaderResourceView* v;~Restore(){c->CSSetShaderResources(0,1,&v);}} restore{c.Get(),in.Get()};
  c->CSSetShaderResources(0,1,gradedSRV.GetAddressOf());issue();return true;
 }
 bool apply(ID3D11DeviceContext* ctx,const Params& p){
  if(p.intensity<=0)return false;
  ComPtr<ID3D11DeviceContext1> c;if(FAILED(ctx->QueryInterface(IID_PPV_ARGS(&c))))return false;
  ComPtr<ID3D11RenderTargetView> target;c->OMGetRenderTargets(1,&target,nullptr);
  if(!target)return false;
  D3D11_RENDER_TARGET_VIEW_DESC rd{};target->GetDesc(&rd);
  if(rd.Format!=DXGI_FORMAT_R10G10B10A2_UNORM||rd.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||rd.Texture2D.MipSlice!=0)return false;
  ComPtr<ID3D11Resource> res;target->GetResource(&res);
  ComPtr<ID3D11Texture2D> tex;if(FAILED(res.As(&tex)))return false;
  D3D11_TEXTURE2D_DESC d{};tex->GetDesc(&d);
  if(d.ArraySize!=1||d.MipLevels!=1||d.SampleDesc.Count!=1||d.Width<64||d.Height<64||d.Width>8192||d.Height>8192)return false;
  if(d.Format!=DXGI_FORMAT_R10G10B10A2_TYPELESS&&d.Format!=DXGI_FORMAT_R10G10B10A2_UNORM)return false;
  D3D11_VIEWPORT vp{};UINT n=1;c->RSGetViewports(&n,&vp);
  if(n!=1||vp.TopLeftX!=0||vp.TopLeftY!=0||vp.Width!=float(d.Width)||vp.Height!=float(d.Height))return false;
  ComPtr<ID3D11Device> dev;c->GetDevice(&dev);
  if(!init(dev.Get()))return false;
  if(!scene||!srv||width!=d.Width||height!=d.Height){
   scene.Reset();srv.Reset();width=d.Width;height=d.Height;
   d.Format=DXGI_FORMAT_R10G10B10A2_UNORM;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;d.CPUAccessFlags=0;d.MiscFlags=0;
   if(FAILED(dev->CreateTexture2D(&d,nullptr,&scene))||FAILED(dev->CreateShaderResourceView(scene.Get(),nullptr,&srv)))return false;
  }
  // Isolated pipeline: unbind the game's RTV before copying, restore everything
  // after our draw. The copy is GPU-only, with no readback.
  HeatBridge::ContextStateGuard guard(c.Get(),isolated.Get());
  c->ClearState();c->CopyResource(scene.Get(),tex.Get());
  c->UpdateSubresource(cb.Get(),0,nullptr,&p,0,0);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
  c->PSSetShaderResources(0,1,srv.GetAddressOf());c->PSSetConstantBuffers(0,1,cb.GetAddressOf());
  c->RSSetState(raster.Get());c->RSSetViewports(1,&vp);
  c->OMSetRenderTargets(1,target.GetAddressOf(),nullptr);
  c->Draw(3,0);
  c->ClearState();
  return true;
 }
};
}
