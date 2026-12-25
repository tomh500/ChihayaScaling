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
struct P0GhostRegisterFlow {
    P0GhostRegisterFlow() {
        p0GhostFlowReader = p0GhostReadArena;
    }
};
P0GhostRegisterFlow p0GhostRegisterFlow;
}
}
