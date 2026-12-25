#pragma once

namespace chihaya {
// Performance 的 13 tap 最终层候选独立选择，不复用 Standard 的 9 tap 分派。
inline int frayxelPerformanceAnchorMode(const Config &c, ID3D12Device *d, const fs::path &root, int w, int h) {
    if (c.fxBalanced) {
        return 0;
    }
    std::string_view model = "standard";
    if (c.fxAi) {
        model = "ai";
    } else if (c.fxPerformance) {
        model = "performance";
    }
    if (model == "standard") {
        return 0;
    } else if (model == "performance") {
        if (c.plusOptimizations || c.implementationStandard != 2147483647 || c.renderer != "dx12" ||
            c.factor != 2 || c.adaptive || c.fx11 || c.hdr || c.nativeHdr || c.fxWide || c.fxPixel ||
            w != 1280 || h != 720) {
            return 0;
        }
    } else if (model == "ai") {
        return 0;
    }
    wchar_t option[2]{};
    if (GetEnvironmentVariableW(L"CHIHAYA_FRAY_PERFORMANCE_ANCHOR", option, 2) != 1 || option[0] != L'1' ||
        GetEnvironmentVariableW(L"CHIHAYA_FRAY_PERFORMANCE", nullptr, 0) != 0) {
        return 0;
    }
    com_ptr<IDXGIFactory4> factory;
    com_ptr<IDXGIAdapter1> adapter;
    DXGI_ADAPTER_DESC1 gpu{};
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.put()))) ||
        FAILED(factory->EnumAdapterByLuid(d->GetAdapterLuid(), IID_PPV_ARGS(adapter.put()))) ||
        FAILED(adapter->GetDesc1(&gpu)) || gpu.VendorId != 0x10de || gpu.DeviceId != 0x2f04) {
        return 0;
    }
    if (!frayxelFineFile(root / "frayxel_d3d12.dll",
                        "1C0866B94A38C2E49A6C1DC467D5B68FA2850AD0C6FA06704FF002DBBB05FBF7") ||
        !frayxelFineFile(root / "frayxel_performance_anchor.dll",
                        "34D03E6BBBF9598DD797C81269F306932C02E3541A7D9198AB8A487645EE2709")) {
        return 0;
    }
    return 1;
}
} // namespace chihaya
