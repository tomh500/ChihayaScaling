#pragma once
#include <fstream>

namespace chihaya {
// 只为精确 Standard 普通组合启用 V2 三槽。文件与设备不匹配时保持 slot0。
inline int frayxelStandardRingMode(const Config &c, ID3D12Device *d, HMODULE library, int w, int h) {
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
    if (GetEnvironmentVariableW(L"CHIHAYA_FRAY_STANDARD_RING3", option, 2) != 1 || option[0] != L'1' ||
        GetEnvironmentVariableW(L"CHIHAYA_FRAY_STANDARD", nullptr, 0) != 0 ||
        GetEnvironmentVariableW(L"CHIHAYA_FRAY_STANDARD_V2", nullptr, 0) != 0) {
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
    wchar_t path[32768]{};
    DWORD length = GetModuleFileNameW(library, path, 32768);
    if (!length || length >= 32768) {
        return 0;
    }
    std::ifstream input(fs::path(path), std::ios::binary | std::ios::ate);
    if (!input) {
        return 0;
    }
    auto size = input.tellg();
    if (size <= 0 || size > 32 * 1024 * 1024) {
        return 0;
    }
    std::string bytes(size_t(size), '\0');
    input.seekg(0);
    if (!input.read(bytes.data(), std::streamsize(size))) {
        return 0;
    }
    if (sha256(bytes) != "1C0866B94A38C2E49A6C1DC467D5B68FA2850AD0C6FA06704FF002DBBB05FBF7") {
        return 0;
    }
    return 1;
}
} // namespace chihaya
