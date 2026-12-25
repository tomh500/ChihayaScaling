// 此文件仅供 P0 实验构建替换 Render12.obj，不能和原 Render12.cpp 同时链接。
#include "Render12.cpp"
#include "P0GhostFlow.h"

namespace chihaya {
namespace {
std::vector<float> p0GhostReadArena(Render12 &renderer) {
    auto &a = *renderer.data;
    const UINT64 bytes = a.arena->GetDesc().Width;
    auto copy = a.buffer(bytes, D3D12_HEAP_TYPE_READBACK, dest);
    a.begin();
    a.barrier(a.arena);
    a.transition(a.arena, uav, D3D12_RESOURCE_STATE_COPY_SOURCE);
    a.cmd->CopyBufferRegion(copy.get(), 0, a.arena.get(), 0, bytes);
    a.transition(a.arena, D3D12_RESOURCE_STATE_COPY_SOURCE, uav);
    a.submit();
    a.wait(a.serial);
    void *mapped = nullptr;
    D3D12_RANGE range{0, SIZE_T(bytes)};
    check(copy->Map(0, &range, &mapped));
    std::vector<float> values(size_t(bytes / sizeof(float)));
    std::memcpy(values.data(), mapped, size_t(bytes));
    D3D12_RANGE written{0, 0};
    copy->Unmap(0, &written);
    return values;
}
void p0GhostInstallProtectionMode(Render12 &renderer, const wchar_t *path, bool branches) {
    auto &a = *renderer.data;
    com_ptr<ID3DBlob> ps;
    com_ptr<ID3DBlob> errors;
    std::vector<D3D_SHADER_MACRO> options{{"OUTPUT_PIXEL", "1"}};
    if (branches) {
        options.push_back({"P0_PATCH_BRANCHES", "1"});
    }
    options.push_back({nullptr, nullptr});
    wchar_t patch[2]{};
    const char *entry = "p0Generate";
    if (GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_PATCH", patch, 2) == 1 && patch[0] == L'1') {
        entry = "p0PatchGenerate";
    }
    auto hr = D3DCompileFromFile(path, options.data(), D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, "ps_5_0",
                                D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, ps.put(), errors.put());
    if (errors && FAILED(hr)) {
        fprintf(stderr, "%s\n", static_cast<const char *>(errors->GetBufferPointer()));
    }
    check(hr);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.pRootSignature = a.graph.get();
    p.VS = {a.vs->GetBufferPointer(), a.vs->GetBufferSize()};
    p.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.RasterizerState.DepthClipEnable = TRUE;
    p.BlendState.RenderTarget[0] = {FALSE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA,
        D3D12_BLEND_OP_ADD, D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_OP_ADD,
        D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL};
    p.SampleMask = ~0u;
    p.SampleDesc.Count = p.NumRenderTargets = 1;
    p.RTVFormats[0] = bgra;
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    Pipeline candidate;
    check(a.d->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(candidate.put())));
    renderer.finish();
    a.generate = std::move(candidate);
}
void p0GhostInstallProtection(Render12 &renderer, const wchar_t *path) {
    p0GhostInstallProtectionMode(renderer, path, false);
}
#include "P0GhostTiming12.h"
#include "P0GhostPatch12.h"
int p0GhostRegisterFlow = [] {
    p0GhostFlowReader = p0GhostReadArena;
    p0GhostProtectionInstaller = p0GhostInstallProtection;
    p0GhostPatchPreparer = p0GhostPreparePatch;
    p0GhostProtectionMeasure = p0GhostMeasureProtection;
    p0GhostProtectionBranches = p0GhostDrawBranches;
    return 0;
}();
}
}
