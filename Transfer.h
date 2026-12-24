#pragma once
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <winrt/base.h>

namespace chihaya {
using winrt::com_ptr;
struct Lane {
    com_ptr<ID3D12Device> device;
    com_ptr<ID3D12Device5> recovery;
    com_ptr<ID3D12Heap> heap;
    com_ptr<ID3D12Resource> buffer, shared;
    com_ptr<ID3D12CommandQueue> queue;
    com_ptr<ID3D12CommandAllocator> alloc;
    com_ptr<ID3D12GraphicsCommandList> commands;
    com_ptr<ID3D12Fence> fence;
    com_ptr<ID3D11Texture2D> texture;
    com_ptr<ID3D11Fence> ready;
    com_ptr<ID3D11DeviceContext4> ctx;
};
struct Transfer {
    Lane source, destination;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT64 serial = 0;
    com_ptr<ID3D11Texture2D> staging;
    bool direct = false;
    int copyImplementation = 1;
    void (*copy)(Lane&, D3D12_PLACED_SUBRESOURCE_FOOTPRINT, bool, UINT64){};
};
void prepare(Transfer&, ID3D11Device*, ID3D11Device*, ID3D11Texture2D*, bool, int standard = 1);
void transferFrame(Transfer&, ID3D11DeviceContext*, ID3D11DeviceContext*, ID3D11Texture2D*, ID3D11Texture2D*);
} // namespace chihaya
