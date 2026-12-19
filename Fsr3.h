#pragma once
#include <d3d12.h>
#include <memory>

namespace chihaya {
// 纹理和围栏归 Render12 管理，SDK 只在渲染线程创建和调度。
struct Fsr3 {
    struct Data;
    std::unique_ptr<Data> data;
    Fsr3(ID3D12Device*, UINT w, UINT h, UINT ow, UINT oh, bool upscale, bool generate);
    ~Fsr3();
    void dispatch(ID3D12GraphicsCommandList*, ID3D12Resource* input, ID3D12Resource* depth,
                  ID3D12Resource* motion, ID3D12Resource* scaled, ID3D12Resource* middle,
                  float ms, float sharpness, bool reset);
};
}
