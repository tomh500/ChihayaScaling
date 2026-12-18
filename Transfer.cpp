// FluxScale capture/relay.rs and capture/bridge.rs, D3D11 endpoints.
#include "pch.h"
#include "Transfer.h"

namespace chihaya {
namespace {
void check(HRESULT hr) {
    if (FAILED(hr)) throw std::runtime_error("engine.transfer");
}
void initLane(Lane& lane, ID3D11Device* d, D3D11_TEXTURE2D_DESC desc) {
    com_ptr<IDXGIDevice> dxgi;
    check(d->QueryInterface(IID_PPV_ARGS(dxgi.put())));
    com_ptr<IDXGIAdapter> adapter;
    check(dxgi->GetAdapter(adapter.put()));
    check(D3D12CreateDevice(adapter.get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(lane.device.put())));
    auto device = lane.device.get();
    D3D12_COMMAND_QUEUE_DESC queue{};
    queue.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    check(device->CreateCommandQueue(&queue, IID_PPV_ARGS(lane.queue.put())));
    check(device->CreateCommandAllocator(queue.Type, IID_PPV_ARGS(lane.alloc.put())));
    check(device->CreateCommandList(0, queue.Type, lane.alloc.get(), nullptr, IID_PPV_ARGS(lane.commands.put())));
    check(lane.commands->Close());
    check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(lane.fence.put())));
    com_ptr<ID3D11Device5> dev;
    check(d->QueryInterface(IID_PPV_ARGS(dev.put())));
    com_ptr<ID3D11DeviceContext> immediate;
    d->GetImmediateContext(immediate.put());
    check(immediate->QueryInterface(IID_PPV_ARGS(lane.ctx.put())));
    check(dev->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(lane.ready.put())));
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    check(d->CreateTexture2D(&desc, nullptr, lane.texture.put()));
    winrt::handle shared;
    check(lane.texture.as<IDXGIResource1>()->CreateSharedHandle(
        nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, shared.put()));
    check(device->OpenSharedHandle(shared.get(), IID_PPV_ARGS(lane.shared.put())));
}
void connect(Transfer& link, ID3D11Device* src, ID3D11Device* dst, D3D11_TEXTURE2D_DESC desc) {
    if (!GetModuleHandleW(L"d3d12.dll") && !LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
        throw std::runtime_error("engine.transfer");
    auto& a = link.source;
    auto& b = link.destination;
    initLane(a, src, desc);
    initLane(b, dst, desc);
    // Both GPUs see the same row-major allocation. D3D12 requires 256-byte row alignment.
    UINT pitch = (desc.Width * (desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4) + 255) & ~255u;
    link.layout.Footprint = {desc.Format, desc.Width, desc.Height, 1, pitch};
    D3D12_RESOURCE_DESC buf{};
    buf.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buf.Width = UINT64(pitch) * desc.Height;
    buf.Height = buf.DepthOrArraySize = buf.MipLevels = buf.SampleDesc.Count = 1;
    buf.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    buf.Flags = D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER;
    D3D12_HEAP_DESC heap{};
    heap.SizeInBytes = (buf.Width + 65535) & ~65535ull;
    heap.Properties = {D3D12_HEAP_TYPE_CUSTOM, D3D12_CPU_PAGE_PROPERTY_NOT_AVAILABLE, D3D12_MEMORY_POOL_L0, 1, 1};
    heap.Flags = D3D12_HEAP_FLAG_SHARED | D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER;
    check(a.device->CreateHeap(&heap, IID_PPV_ARGS(a.heap.put())));
    winrt::handle handle;
    check(a.device->CreateSharedHandle(a.heap.get(), nullptr, GENERIC_ALL, nullptr, handle.put()));
    check(b.device->OpenSharedHandle(handle.get(), IID_PPV_ARGS(b.heap.put())));
    for (auto lane : {&a, &b})
        check(lane->device->CreatePlacedResource(lane->heap.get(), 0, &buf, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                 IID_PPV_ARGS(lane->buffer.put())));
    link.direct = true;
}

template <class Fence> void waitFor(Fence* fence, UINT64 serial) {
    if (fence->GetCompletedValue() < serial) {
        winrt::handle event(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        if (!event) throw std::runtime_error("engine.transfer");
        check(fence->SetEventOnCompletion(serial, event.get()));
        if (WaitForSingleObject(event.get(), 2000) != WAIT_OBJECT_0) throw std::runtime_error("engine.timeout");
    }
    if (fence->GetCompletedValue() == UINT64_MAX) throw std::runtime_error("engine.lost");
}
void copy(Lane& lane, D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout, bool upload, UINT64 serial) {
    // Wait for the D3D11 producer or the previous D3D11 consumer before reusing the texture.
    check(lane.ctx->Signal(lane.ready.get(), serial));
    lane.ctx->Flush();
    waitFor(lane.ready.get(), serial);
    check(lane.alloc->Reset());
    check(lane.commands->Reset(lane.alloc.get(), nullptr));
    D3D12_TEXTURE_COPY_LOCATION tex{}, buf{};
    tex.pResource = lane.shared.get();
    tex.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    buf.pResource = lane.buffer.get();
    buf.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    buf.PlacedFootprint = layout;
    lane.commands->CopyTextureRegion(upload ? &buf : &tex, 0, 0, 0, upload ? &tex : &buf, nullptr);
    check(lane.commands->Close());
    ID3D12CommandList* list = lane.commands.get();
    lane.queue->ExecuteCommandLists(1, &list);
    check(lane.queue->Signal(lane.fence.get(), serial));
    waitFor(lane.fence.get(), serial);
}
} // namespace
void prepare(Transfer& link, ID3D11Device* src, ID3D11Device* dst, ID3D11Texture2D* texture, bool direct) {
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    if (direct) {
        connect(link, src, dst, desc);
        return;
    }
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check(src->CreateTexture2D(&desc, nullptr, link.staging.put()));
}
void transferFrame(Transfer& link, ID3D11DeviceContext* src, ID3D11DeviceContext* dst, ID3D11Texture2D* input,
                   ID3D11Texture2D* output) {
    if (link.direct) {
        ++link.serial;
        src->CopyResource(link.source.texture.get(), input);
        copy(link.source, link.layout, true, link.serial);
        copy(link.destination, link.layout, false, link.serial);
        dst->CopyResource(output, link.destination.texture.get());
    } else {
        src->CopyResource(link.staging.get(), input);
        D3D11_MAPPED_SUBRESOURCE data{};
        check(src->Map(link.staging.get(), 0, D3D11_MAP_READ, 0, &data));
        dst->UpdateSubresource(output, 0, nullptr, data.pData, data.RowPitch, 0);
        src->Unmap(link.staging.get(), 0);
    }
}
} // namespace chihaya
