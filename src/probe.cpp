#include <windows.h>
#include <d3dcompiler.h>
#include <imgui.h>
#include <include/reshade.hpp>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <stdexcept>
namespace {
using namespace reshade::api;
using Event = reshade::addon_event;
namespace fs = std::filesystem;
std::mutex mutex;
fs::path output;
std::unordered_set<std::string> dumped;
std::unordered_map<uint64_t, std::vector<std::string>> pipelines;
std::unordered_map<std::string, uint64_t> hits;
const char* phase = "startup";
bool capture = false;
uint32_t crc32(const void* data, size_t size) {
    uint32_t crc = ~0u;
    auto bytes = static_cast<const unsigned char*>(data);
    for (size_t i=0; i<size; ++i) {
        crc ^= bytes[i];
        for (int j=0; j<8; ++j) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}
const char* stage(pipeline_subobject_type t) {
    switch(t) {
    case pipeline_subobject_type::pixel_shader: return "ps";
    case pipeline_subobject_type::compute_shader: return "cs";
    case pipeline_subobject_type::vertex_shader: return "vs";
    case pipeline_subobject_type::geometry_shader: return "gs";
    case pipeline_subobject_type::hull_shader: return "hs";
    case pipeline_subobject_type::domain_shader: return "ds";
    default: return nullptr;
    }
}
void InitPipeline(device* dev, pipeline_layout, uint32_t count, const pipeline_subobject* objects, pipeline pso) {
    if (dev->get_api() != device_api::d3d11) return;
    std::scoped_lock lock(mutex);
    try {
        auto& keys = pipelines[pso.handle];
        keys.clear();
        for (uint32_t i=0; i<count; ++i) {
            const char* kind = stage(objects[i].type);
            if (!kind || !objects[i].data) continue;
            const auto* shaders = static_cast<const shader_desc*>(objects[i].data);
            for (uint32_t j=0; j<objects[i].count; ++j) {
                const auto& s = shaders[j];
                if (!s.code || s.code_size < 4 || std::memcmp(s.code,"DXBC",4)!=0) continue;
                char name[96]; std::snprintf(name,sizeof(name),"%s_%08X_%zu",kind,crc32(s.code,s.code_size),s.code_size);
                keys.emplace_back(name);
                if (dumped.contains(name)) continue;
                std::ofstream binary(output / (std::string(name)+".cso"), std::ios::binary);
                binary.write(static_cast<const char*>(s.code),static_cast<std::streamsize>(s.code_size));
                if (!binary) continue;
                dumped.insert(name);
                ID3DBlob* disassembly = nullptr;
                if (SUCCEEDED(D3DDisassemble(s.code,s.code_size,D3D_DISASM_ENABLE_INSTRUCTION_NUMBERING,nullptr,&disassembly))) {
                    std::ofstream asmfile(output / (std::string(name)+".asm"),std::ios::binary);
                    asmfile.write(static_cast<const char*>(disassembly->GetBufferPointer()),static_cast<std::streamsize>(disassembly->GetBufferSize()));
                    disassembly->Release();
                }
            }
        }
    } catch (...) { reshade::log::message(reshade::log::level::warning,"[NFSProbe] Shader dump failed."); }
}
void DestroyPipeline(device*, pipeline pso) { std::scoped_lock lock(mutex); pipelines.erase(pso.handle); }
void BindPipeline(command_list*, pipeline_stage, pipeline pso) {
    std::scoped_lock lock(mutex);
    if (!capture) return;
    auto it=pipelines.find(pso.handle);
    if (it != pipelines.end()) for (const auto& key:it->second) ++hits[key];
}
void Save() {
    std::ofstream f(output / "phase_counts.csv",std::ios::app);
    for (const auto& [key,n]:hits) f << phase << ',' << key << ',' << n << '\n';
    hits.clear();
}
void Overlay(effect_runtime*) {
    std::scoped_lock lock(mutex);
    ImGui::Text("DX11 shaders dumped: %zu",dumped.size());
    ImGui::Text("Active capture: %s",capture?phase:"none");
    ImGui::TextUnformatted("Choose a phase, close the overlay, then drive for 10-20 seconds.");
    auto begin=[](const char* name) { Save(); phase=name; capture=true; };
    if(ImGui::Button("Stationary")) begin("stationary");
    if(ImGui::Button("High speed")) begin("high_speed");
    if(ImGui::Button("Camera rotation")) begin("camera_rotation");
    if(ImGui::Button("Motion blur off")) begin("blur_off");
    if(ImGui::Button("Motion blur on")) begin("blur_on");
    if(ImGui::Button("Stop and save")) { Save(); capture=false; }
    ImGui::TextUnformatted("Output: %LOCALAPPDATA%\\NFSShaderProbe\\<game executable>");
}
}
extern "C" __declspec(dllexport) const char* NAME="NFS DX11 Shader Probe";
extern "C" __declspec(dllexport) const char* DESCRIPTION="Read-only DXBC capture and phase binding counts for Heat and Payback.";
extern "C" __declspec(dllexport) bool AddonInit(HMODULE addon, HMODULE reshade_module) {
    if(!reshade::register_addon(addon,reshade_module)) return false;
    try {
        wchar_t local[32768], exe[32768];
        const DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",local,32768);
        const DWORD m=GetModuleFileNameW(nullptr,exe,32768);
        if(!n || n>=32768 || !m || m>=32768) throw std::runtime_error("path");
        output=fs::path(local)/L"NFSShaderProbe"/fs::path(exe).stem();
        fs::create_directories(output);
        if(!fs::exists(output/"phase_counts.csv")) {std::ofstream f(output/"phase_counts.csv"); f<<"phase,shader,bind_count\n";}
    } catch (...) { reshade::unregister_addon(addon,reshade_module); return false; }
    reshade::register_event<Event::init_pipeline>(InitPipeline);
    reshade::register_event<Event::destroy_pipeline>(DestroyPipeline);
    reshade::register_event<Event::bind_pipeline>(BindPipeline);
    reshade::register_overlay("NFS Shader Probe",Overlay);
    reshade::log::message(reshade::log::level::info,"[NFSProbe] v0.1 loaded. DX11 read-only capture enabled.");
    return true;
}
extern "C" __declspec(dllexport) void AddonUninit(HMODULE addon, HMODULE reshade_module) {
    reshade::unregister_overlay("NFS Shader Probe",Overlay);
    reshade::unregister_event<Event::bind_pipeline>(BindPipeline);
    reshade::unregister_event<Event::destroy_pipeline>(DestroyPipeline);
    reshade::unregister_event<Event::init_pipeline>(InitPipeline);
    {std::scoped_lock lock(mutex); try {Save();} catch (...) {} }
    reshade::unregister_addon(addon,reshade_module);
}
