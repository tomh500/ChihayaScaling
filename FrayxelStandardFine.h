#pragma once
#include <fstream>

namespace chihaya {
inline bool frayxelFineFile(const fs::path &path, std::string_view expected) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        return false;
    }
    auto size = input.tellg();
    if (size <= 0 || size > 32 * 1024 * 1024) {
        return false;
    }
    std::string bytes(size_t(size), '\0');
    input.seekg(0);
    if (!input.read(bytes.data(), std::streamsize(size))) {
        return false;
    }
    return sha256(bytes) == expected;
}

// 初始化时核对模型、设备及两个独立 DLL。未知文件保持原版实现。
inline int frayxelStandardFineMode(const Config &c, ID3D12Device *d, const fs::path &root, int w, int h) {
    std::string_view model = "standard";
    if (c.fxAi) {
        model = "ai";
    } else if (c.fxPerformance) {
        model = "performance";
    }
    if (model == "standard") {
        if (c.plusOptimizations || c.implementationStandard != 2147483647 || c.renderer != "dx12" ||
            c.factor != 2 || c.adaptive || c.fx11 || c.hdr || c.nativeHdr || c.fxWide || c.fxPixel ||
            w != 1280 || h != 720) {
            return 0;
        }
    } else if (model == "performance") {
        return 0;
    } else if (model == "ai") {
        return 0;
    }
    wchar_t option[2]{};
    if (GetEnvironmentVariableW(L"CHIHAYA_FRAY_STANDARD_ANCHOR", option, 2) != 1 || option[0] != L'1' ||
        GetEnvironmentVariableW(L"CHIHAYA_FRAY_STANDARD", nullptr, 0) != 0 ||
        GetEnvironmentVariableW(L"CHIHAYA_FRAY_STANDARD_V2", nullptr, 0) != 0) {
        return 0;
    }
    wchar_t ring[2]{};
    if (GetEnvironmentVariableW(L"CHIHAYA_FRAY_STANDARD_RING3", ring, 2) != 0 && ring[0] != L'0') {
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
        !frayxelFineFile(root / "frayxel_standard_anchor.dll",
                        "A9CF3D552D2C2C33639D45445FB04971E6DB1A662534590AA05FA9AA14646C5D")) {
        return 0;
    }
    return 1;
}
} // namespace chihaya
