// Standalone MSVC: cl /std:c++20 /EHsc /utf-8 tests/Transfer.cpp /link d3d11.lib d3d12.lib dxgi.lib windowsapp.lib
#include "../Transfer.cpp"
#include <iostream>
#include <vector>

using namespace chihaya;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

void testCopy(IDXGIAdapter* a, IDXGIAdapter* b, int implementation) {
    com_ptr<ID3D11Device> src, dst;
    com_ptr<ID3D11DeviceContext> sc, dc;
    check(D3D11CreateDevice(a, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                           src.put(), nullptr, sc.put()));
    check(D3D11CreateDevice(b, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                           dst.put(), nullptr, dc.put()));
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = 63;
    desc.Height = 37;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    std::vector<uint32_t> pixels(desc.Width * desc.Height);
    for (size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = 0xff000000u | uint32_t(i * 17131) % 0x1000000u;
    }
    D3D11_SUBRESOURCE_DATA initial{pixels.data(), desc.Width * 4, 0};
    com_ptr<ID3D11Texture2D> input, output, staging;
    check(src->CreateTexture2D(&desc, &initial, input.put()));
    check(dst->CreateTexture2D(&desc, nullptr, output.put()));
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check(dst->CreateTexture2D(&desc, nullptr, staging.put()));
    Transfer link;
    prepare(link, src.get(), dst.get(), input.get(), true, implementation);
    require(link.copyImplementation == implementation, "wrong selected implementation");
    for (int i = 0; i < 3; ++i) {
        transferFrame(link, sc.get(), dc.get(), input.get(), output.get());
    }
    dc->CopyResource(staging.get(), output.get());
    D3D11_MAPPED_SUBRESOURCE data{};
    check(dc->Map(staging.get(), 0, D3D11_MAP_READ, 0, &data));
    bool equal = true;
    for (UINT y = 0; y < desc.Height; ++y) {
        auto row = reinterpret_cast<const uint32_t*>(static_cast<const char*>(data.pData) + y * data.RowPitch);
        for (UINT x = 0; x < desc.Width; ++x) {
            if (row[x] != pixels[y * desc.Width + x]) {
                equal = false;
            }
        }
    }
    dc->Unmap(staging.get(), 0);
    require(equal, "copy pixels differ");
}

void testRecovery(IDXGIAdapter* adapter) {
    Lane lane;
    check(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(lane.device.put())));
    check(lane.device->QueryInterface(IID_PPV_ARGS(lane.recovery.put())));
    check(lane.device->CreateFence(4, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(lane.fence.put())));
    failedCopy(lane, 4);
    require(SUCCEEDED(lane.device->GetDeviceRemovedReason()), "completed copy removed device");
    bool lost = false;
    try {
        // Inject an uncompleted submitted serial into the actual cleanup path.
        failedCopy(lane, 5);
    } catch (const std::runtime_error& error) {
        lost = std::string_view(error.what()) == "engine.lost";
    }
    require(lost, "unfinished copy did not request complete render recovery");
    require(FAILED(lane.device->GetDeviceRemovedReason()), "unfinished copy did not remove device");
    lost = false;
    try {
        failedCopy(lane, 5);
    } catch (const std::runtime_error& error) {
        lost = std::string_view(error.what()) == "engine.lost";
    }
    require(lost, "removed device did not propagate device loss");
    lane = {};
    check(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(lane.device.put())));
    require(SUCCEEDED(lane.device->GetDeviceRemovedReason()), "device could not be recreated");
}

int main() try {
    com_ptr<IDXGIFactory1> factory;
    check(CreateDXGIFactory1(IID_PPV_ARGS(factory.put())));
    std::vector<com_ptr<IDXGIAdapter1>> adapters;
    for (UINT i = 0;; ++i) {
        com_ptr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i, adapter.put()) == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        DXGI_ADAPTER_DESC1 desc{};
        check(adapter->GetDesc1(&desc));
        if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            std::wcout << L"adapter " << adapters.size() << L": " << desc.Description << L"\n";
            adapters.push_back(std::move(adapter));
        }
    }
    require(!adapters.empty(), "no hardware adapter");
    for (int implementation = 0; implementation <= 1; ++implementation) {
        testCopy(adapters[0].get(), adapters[0].get(), implementation);
        std::cout << "same-adapter copy implementation=" << implementation << " PASS\n";
        if (adapters.size() >= 2) {
            testCopy(adapters[0].get(), adapters[1].get(), implementation);
            std::cout << "cross-adapter copy implementation=" << implementation << " PASS\n";
            testCopy(adapters[1].get(), adapters[0].get(), implementation);
            std::cout << "reverse cross-adapter copy implementation=" << implementation << " PASS\n";
        }
    }
    // Recovery intentionally removes only an isolated software device.
    com_ptr<IDXGIFactory4> factory4;
    check(factory->QueryInterface(IID_PPV_ARGS(factory4.put())));
    com_ptr<IDXGIAdapter> warp;
    check(factory4->EnumWarpAdapter(IID_PPV_ARGS(warp.put())));
    testRecovery(warp.get());
    std::cout << "completed/pending/lost cleanup and device recreation PASS\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << "\n";
    return 1;
}
