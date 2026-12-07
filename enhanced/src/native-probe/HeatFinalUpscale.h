#pragma once
// Experimental late linear-LDR SR: preserve original UI composition, and
// replace original temporal AA color only while a bounded test is armed.
#include "HeatShadowBackend.h"
#include "../state-guard-test/ComputeBindings.h"
namespace HeatFinal {
using Microsoft::WRL::ComPtr;
using HeatShadow::check;
// Heat's menu uses 10% increments. Permit both conventional Quality
// resolution and the nearest selectable 70%, including alignment rounding.
// This is a requested Quality preset; NGX acceptance remains authoritative.
inline bool qualityDimensions(UINT w,UINT h,UINT ow,UINT oh){
 if(!w||!h||ow<=w||oh<=h)return false;
 auto near=[](float r){return r>=0.645f&&r<=0.715f;};
 return near(float(w)/ow)&&near(float(h)/oh)&&
        std::abs(float(w)/ow-float(h)/oh)<=0.02f;
}
// The bridge's ComputeBindings guard restores CS only. Never call ClearState
// here, which would erase the original PS, render targets and UI bindings.
inline void clearCompute(ID3D11DeviceContext* c){
 ID3D11ShaderResourceView* srvs[128]{};ID3D11UnorderedAccessView* uavs[64]{};
 ID3D11Buffer* cb[14]{};ID3D11SamplerState* samplers[16]{};
 c->CSSetShader(nullptr,nullptr,0);c->CSSetShaderResources(0,128,srvs);
 c->CSSetUnorderedAccessViews(0,64,uavs,nullptr);c->CSSetConstantBuffers(0,14,cb);c->CSSetSamplers(0,16,samplers);
}
struct Bridge {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11Texture2D> depth,motion;
    ComPtr<ID3D11ShaderResourceView> depthSrv,motionSrv,rawColor;
    ComPtr<ID3D11Buffer> taaConstants,finalReadback,finalConstants;
    ComPtr<ID3D11ComputeShader> rawCopy,rawCopy4;
    UINT width=0,height=0;
    bool pending=false;
    unsigned captures=0,composites=0,skipped=0,tonemapPasses=0;
    ComPtr<ID3D11Resource> tmRes; ComPtr<ID3D11ShaderResourceView> tmSrv; ComPtr<ID3D11Texture2D> tmOut; ComPtr<ID3D11UnorderedAccessView> tmOutUav;
    ComPtr<ID3D11ComputeShader> toUnorm;
    static D3D11_TEXTURE2D_DESC describe(ID3D11View* view) {
        if(!view)throw std::runtime_error("SR missing view");
        ComPtr<ID3D11Resource> r;ComPtr<ID3D11Texture2D> t;view->GetResource(&r);
        check(r.As(&t),"SR texture view");D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);return d;
    }
    void copyInput(ID3D11DeviceContext* c,ID3D11ShaderResourceView* src,
                   ComPtr<ID3D11Texture2D>& dst,ComPtr<ID3D11ShaderResourceView>& srv) {
        auto d=describe(src);
        if(d.Width!=width||d.Height!=height||d.ArraySize!=1||d.SampleDesc.Count!=1||d.MipLevels!=1)
            throw std::runtime_error("SR auxiliary resource layout changed");
        if(!dst){d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;d.MiscFlags=0;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            check(device->CreateTexture2D(&d,nullptr,&dst),"SR auxiliary copy texture");
            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};src->GetDesc(&sd);
            check(device->CreateShaderResourceView(dst.Get(),&sd,&srv),"SR auxiliary copy SRV");}
        ComPtr<ID3D11Resource> resource;src->GetResource(&resource);c->CopyResource(dst.Get(),resource.Get());
    }
    void capture(ID3D11DeviceContext1* c) {
        pending=false;ComPtr<ID3D11ShaderResourceView> ds,mv,color;
        c->CSGetShaderResources(0,1,&ds);c->CSGetShaderResources(1,1,&mv);c->CSGetShaderResources(3,1,&color);
        auto cd=describe(color.Get());
        if((cd.Format!=DXGI_FORMAT_R11G11B10_FLOAT&&cd.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT&&cd.Format!=DXGI_FORMAT_R16G16B16A16_TYPELESS)||cd.Width<64||cd.Height<64||cd.Width>4096||cd.Height>4096)
            throw std::runtime_error("SR unrecognized main color fmt="+std::to_string(cd.Format)+" "+std::to_string(cd.Width)+"x"+std::to_string(cd.Height));
        if(!device){c->GetDevice(&device);width=cd.Width;height=cd.Height;
            D3D11_BUFFER_DESC bd{};bd.ByteWidth=512;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            check(device->CreateBuffer(&bd,nullptr,&taaConstants),"SR TAA constants");
            bd.ByteWidth=256;check(device->CreateBuffer(&bd,nullptr,&finalConstants),"SR final constants");
            bd.BindFlags=0;bd.Usage=D3D11_USAGE_STAGING;bd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            check(device->CreateBuffer(&bd,nullptr,&finalReadback),"SR final readback");
            const char* code=R"(Texture2D<float3> inputColor:register(t0);RWTexture2D<float3> outputColor:register(u0);
                [numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID){uint w,h;outputColor.GetDimensions(w,h);if(p.x<w&&p.y<h)outputColor[p.xy]=inputColor.Load(int3(p.xy,0));})";
            ComPtr<ID3DBlob> blob,error;check(D3DCompile(code,strlen(code),"HeatRawTAA",nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&error),"SR raw shader compile");
            check(device->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&rawCopy),"SR raw shader");
            const char* code4=R"(Texture2D<float4> inputColor:register(t0);RWTexture2D<float4> outputColor:register(u0);
                [numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID){uint w,h;outputColor.GetDimensions(w,h);if(p.x<w&&p.y<h)outputColor[p.xy]=inputColor.Load(int3(p.xy,0));})";
            blob.Reset();error.Reset();check(D3DCompile(code4,strlen(code4),"HeatRawTAA4",nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&error),"SR raw4 shader compile");
            check(device->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&rawCopy4),"SR raw4 shader");
        }
        if(cd.Width!=width||cd.Height!=height)throw std::runtime_error("SR render size changed");
        ComPtr<ID3D11Buffer> cb;UINT first=0,count=0;c->CSGetConstantBuffers1(0,1,&cb,&first,&count);
        if(!cb||count<32)throw std::runtime_error("SR missing temporal constants");
        D3D11_BUFFER_DESC bd{};cb->GetDesc(&bd);if(uint64_t(first)*16+512>bd.ByteWidth)throw std::runtime_error("SR temporal constants bounds");
        D3D11_BOX box{first*16,0,0,first*16+512,1,1};c->CopySubresourceRegion(taaConstants.Get(),0,0,0,0,cb.Get(),0,&box);
        copyInput(c,ds.Get(),depth,depthSrv);copyInput(c,mv.Get(),motion,motionSrv);
        rawColor=color;pending=true;++captures;
    }
    void rawAfterTaa(ID3D11DeviceContext1* c) {
        if(!pending)return;
        ComPtr<ID3D11UnorderedAccessView> target,history;c->CSGetUnorderedAccessViews(2,1,&target);c->CSGetUnorderedAccessViews(3,1,&history);
        auto td=describe(target.Get());D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};target->GetDesc(&ud);
        const bool r11=ud.Format==DXGI_FORMAT_R11G11B10_FLOAT,f16=ud.Format==DXGI_FORMAT_R16G16B16A16_FLOAT;
        if(td.Width!=width||td.Height!=height||(!r11&&!f16))throw std::runtime_error("SR raw output mismatch fmt="+std::to_string(ud.Format));
        ComPtr<ID3D11Resource> tr,hr;target->GetResource(&tr);if(history)history->GetResource(&hr);
        if(!history||tr.Get()==hr.Get())throw std::runtime_error("SR refusing to alter TAA history");
        HeatBridge::ComputeBindings guard(c);clearCompute(c);
        c->CSSetShader(r11?rawCopy.Get():rawCopy4.Get(),nullptr,0);c->CSSetShaderResources(0,1,rawColor.GetAddressOf());
        c->CSSetUnorderedAccessViews(0,1,target.GetAddressOf(),nullptr);c->Dispatch((width+7)/8,(height+7)/8,1);
    }
    // Caller invokes the original final draw while this restores PS state via RAII.
    template<class Draw> std::string compose(ID3D11DeviceContext1* c,const std::wstring& runtime,Draw draw) {
        if(!pending)return {};
        ComPtr<ID3D11ShaderResourceView> input;c->PSGetShaderResources(0,1,&input);
        ComPtr<ID3D11RenderTargetView> target;c->OMGetRenderTargets(1,&target,nullptr);
        auto id=describe(input.Get()),od=describe(target.Get());
        if(id.Width!=width||id.Height!=height||od.Width<=width||od.Height<=height||od.Width>4096||od.Height>4096){
            ++skipped; if(skipped<=5||skipped%600==0) return "FINAL_SKIP dims input="+std::to_string(id.Width)+"x"+std::to_string(id.Height)+" fmt="+std::to_string(id.Format)
                +" target="+std::to_string(od.Width)+"x"+std::to_string(od.Height)+" taa="+std::to_string(width)+"x"+std::to_string(height)+" n="+std::to_string(skipped);
            return "SKIP"; }   // e.g. the same shader's half-res copy for bloom: keep waiting for the full-size pass
        pending=false;
        // Quality: allow small rounding differences in the game render scale, never native/downscale.
        if(!qualityDimensions(width,height,od.Width,od.Height))throw std::runtime_error("SR expected 67-70% render scale (70% in Heat menu)");
        D3D11_SHADER_RESOURCE_VIEW_DESC inputView{};input->GetDesc(&inputView);
        if(inputView.Format!=DXGI_FORMAT_R10G10B10A2_UNORM)throw std::runtime_error("SR requires captured linear LDR tonemap format, got "+std::to_string(inputView.Format));
        auto& b=HeatShadow::instance();std::string result;
        {
            HeatBridge::ComputeBindings saved(c);clearCompute(c);
            c->CSSetShaderResources(0,1,depthSrv.GetAddressOf());c->CSSetShaderResources(1,1,motionSrv.GetAddressOf());
            c->CSSetShaderResources(3,1,input.GetAddressOf());UINT zero=0,count=32;
            c->CSSetConstantBuffers1(0,1,taaConstants.GetAddressOf(),&zero,&count);
            result=b.run(c,runtime,od.Width,od.Height,true);
        }
        struct RestorePS {
            ID3D11DeviceContext1* c;ComPtr<ID3D11ShaderResourceView> srv;ComPtr<ID3D11Buffer> cb;UINT first=0,count=0;
            explicit RestorePS(ID3D11DeviceContext1* context):c(context){c->PSGetShaderResources(0,1,&srv);c->PSGetConstantBuffers1(0,1,&cb,&first,&count);}
            ~RestorePS(){c->PSSetShaderResources(0,1,srv.GetAddressOf());c->PSSetConstantBuffers1(0,1,cb.GetAddressOf(),&first,&count);}
        } restore(c);
        if(!restore.cb||restore.count<16)throw std::runtime_error("SR final CB missing");
        D3D11_BUFFER_DESC bd{};restore.cb->GetDesc(&bd);if(uint64_t(restore.first)*16+256>bd.ByteWidth)throw std::runtime_error("SR final CB bounds");
        D3D11_BOX box{restore.first*16,0,0,restore.first*16+256,1,1};c->CopySubresourceRegion(finalReadback.Get(),0,0,0,0,restore.cb.Get(),0,&box);
        D3D11_MAPPED_SUBRESOURCE map{};check(c->Map(finalReadback.Get(),0,D3D11_MAP_READ,0,&map),"SR final CB map");
        float values[64]{};memcpy(values,map.pData,sizeof(values));c->Unmap(finalReadback.Get(),0);
        if(std::abs(values[0]-float(width))>.5f||std::abs(values[1]-float(height))>.5f)throw std::runtime_error("SR final shader CB layout unrecognized");
        values[0]=float(od.Width);values[1]=float(od.Height);values[2]=1.0f/od.Width;values[3]=1.0f/od.Height;
        c->UpdateSubresource(finalConstants.Get(),0,nullptr,values,0,0);UINT zero=0,count=16;
        c->PSSetConstantBuffers1(0,1,finalConstants.GetAddressOf(),&zero,&count);c->PSSetShaderResources(0,1,b.outputSrv.GetAddressOf());
        draw();++composites;
        if(composites==1||composites%30==0)result+=" FINAL_SR_COMPOSE count="+std::to_string(composites)+" input="+std::to_string(width)+"x"+std::to_string(height)+" output="+std::to_string(od.Width)+"x"+std::to_string(od.Height)+" originalUiPreserved=1";
        return result;
    }
};
inline Bridge& instance(){static Bridge* b=new Bridge;return *b;}
}
