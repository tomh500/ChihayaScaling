// 仅 --p0-ghost-evidence 进入。包含在 Render.cpp 的 chihaya 命名空间末尾，
// 复用真实图与公开 DX12 输入/输出接口，不改变产品会话或模型的默认路径。
static std::vector<UINT> p0GhostPixels(int w, int h, int cx, int u, int fixture, int n) {
    std::vector<UINT> pixels(size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int v = 32;
            if (((x + u) / 16 + y / 16) % 2) {
                v = 96;
            }
            if (fixture == 1) {
                int wx = x + u;
                UINT z = UINT(wx / 67) * 73856093u ^ UINT(y / 43) * 19349663u;
                z ^= z >> 13;
                v = 40 + int(z % 112);
                if (wx % 67 < 3 || y % 43 < 3) {
                    v = 16;
                }
            }
            UINT rgb = UINT(v) * 0x010101;
            if (x >= cx - 20 && x <= cx + 20 && y >= 236 && y <= 420) {
                rgb = 0x404890;
            }
            int dx = x - cx;
            int dy = y - 220;
            int r = dx * dx + dy * dy;
            if (r <= 196) {
                rgb = 0;
            }
            if (r <= 144) {
                rgb = 0xf0d220;
            }
            if (fixture == 1) {
                int pole = 568 + 24 * n;
                if (n >= 6) {
                    pole = 688 - 24 * (n - 5);
                }
                // 杆宽仅10像素，小于直径24的标记，不会将正确遮挡误报成整标记消失。
                if (x >= pole - 5 && x < pole + 5 && y >= 100 && y <= 440) {
                    rgb = 0x949494;
                }
            }
            pixels[size_t(y) * w + x] = rgb | 0xff000000;
        }
    }
    return pixels;
}

#include "P0GhostTextured.h"

static void p0GhostParameters(int scene, int n, int fixture, int &x, int &u) {
    x = 640;
    u = 0;
    if (scene == 1) {
        x += 16 * n;
        u = 16 * n;
    } else if (scene == 2) {
        u = 8 * n;
        if (n >= 6) {
            x += 16 * (n - 5);
            u = 40 - 8 * (n - 5);
        }
        if (fixture == 1) {
            x = 640;
            u = 192 * n;
            if (n >= 6) {
                x = 644;
                u = 960 - 192 * (n - 5);
                if (n == 7) {
                    x = 640;
                }
            }
        }
    }
}

static Json p0GhostSave(const fs::path &dir, const std::string &name, const std::vector<UINT> &p, int w, int h) {
    std::ofstream raw(dir / (name + ".bgra"), std::ios::binary);
    raw.write(reinterpret_cast<const char *>(p.data()), std::streamsize(p.size() * 4));
    std::ofstream ppm(dir / (name + ".ppm"), std::ios::binary);
    ppm << "P6\n" << w << ' ' << h << "\n255\n";
    for (auto rgb : p) {
        char c[3] = {char(rgb >> 16), char(rgb >> 8), char(rgb)};
        ppm.write(c, 3);
    }
    if (!raw || !ppm) {
        throw std::runtime_error("Cannot save P0 evidence");
    }
    return {{"raw", name + ".bgra"}, {"image", name + ".ppm"},
            {"sha256", sha256(std::string_view(reinterpret_cast<const char *>(p.data()), p.size() * 4))}};
}

static Json p0GhostMetrics(const std::vector<UINT> &p, int w, int a, int b) {
    std::vector<double> columns(w);
    double mass = 0;
    double outside = 0;
    double moment = 0;
    for (int y = 180; y <= 250; ++y) {
        for (int x = 0; x < w; ++x) {
            UINT rgb = p[size_t(y) * w + x];
            int r = (rgb >> 16) & 255;
            int g = (rgb >> 8) & 255;
            int blue = rgb & 255;
            double v = std::max(0, std::min(r, g) - blue);
            mass += v;
            moment += x * v;
            columns[x] += v;
            bool inside = false;
            for (int cx : {a, b}) {
                int dx = x - cx;
                int dy = y - 220;
                if (dx * dx + dy * dy <= 225) {
                    inside = true;
                }
            }
            if (!inside) {
                outside += v;
            }
        }
    }
    Json centroid = nullptr;
    Json fraction = nullptr;
    if (mass > 0) {
        centroid = moment / mass;
        fraction = outside / mass;
    }
    return {{"yellow_mass", mass}, {"centroid_x", centroid}, {"outside_mass", outside},
            {"outside_fraction", fraction}, {"columns", columns},
            {"support", Json::array({a, b})}, {"support_radius", 15}};
}

static std::vector<UINT> p0GhostRead(Render12 &renderer, int w, int h) {
    renderer.finish();
    auto swap = renderer.chain.as<IDXGISwapChain3>();
    com_ptr<ID3D12Resource> source;
    check(swap->GetBuffer(swap->GetCurrentBackBufferIndex(), __uuidof(ID3D12Resource), source.put_void()));
    com_ptr<ID3D12Device> d;
    check(source->GetDevice(__uuidof(ID3D12Device), d.put_void()));
    auto desc = source->GetDesc();
    if (desc.Width != UINT64(w) || desc.Height != UINT(h) || desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
        throw std::runtime_error("Unexpected P0 backbuffer layout");
    }
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT64 bytes = 0;
    d->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, &bytes);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = bytes;
    buffer.Height = 1;
    buffer.DepthOrArraySize = 1;
    buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    com_ptr<ID3D12Resource> readback;
    check(d->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                     nullptr, __uuidof(ID3D12Resource), readback.put_void()));
    D3D12_COMMAND_QUEUE_DESC q{};
    q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    com_ptr<ID3D12CommandQueue> queue;
    check(d->CreateCommandQueue(&q, __uuidof(ID3D12CommandQueue), queue.put_void()));
    com_ptr<ID3D12CommandAllocator> allocator;
    check(d->CreateCommandAllocator(q.Type, __uuidof(ID3D12CommandAllocator), allocator.put_void()));
    com_ptr<ID3D12GraphicsCommandList> cmd;
    check(d->CreateCommandList(0, q.Type, allocator.get(), nullptr, __uuidof(ID3D12GraphicsCommandList), cmd.put_void()));
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = source.get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    cmd->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = source.get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = readback.get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint = layout;
    cmd->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
    cmd->ResourceBarrier(1, &barrier);
    check(cmd->Close());
    ID3D12CommandList *lists[] = {cmd.get()};
    queue->ExecuteCommandLists(1, lists);
    com_ptr<ID3D12Fence> fence;
    check(d->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), fence.put_void()));
    winrt::handle event(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!event) {
        throw std::runtime_error("Cannot create P0 readback event");
    }
    check(queue->Signal(fence.get(), 1));
    check(fence->SetEventOnCompletion(1, event.get()));
    if (WaitForSingleObject(event.get(), 10000) != WAIT_OBJECT_0) {
        throw std::runtime_error("P0 readback timeout");
    }
    void *mapped = nullptr;
    D3D12_RANGE range{0, size_t(bytes)};
    check(readback->Map(0, &range, &mapped));
    std::vector<UINT> pixels(size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        std::memcpy(pixels.data() + size_t(y) * w,
                    static_cast<const BYTE *>(mapped) + layout.Offset + size_t(y) * layout.Footprint.RowPitch, w * 4);
    }
    D3D12_RANGE written{0, 0};
    readback->Unmap(0, &written);
    return pixels;
}

// 此头在 chihaya 命名空间内包含，声明留在独立公共头中。
void p0GhostFlowSave(Render12 &renderer, const Network &net, const fs::path &output, int w, int h) {
    if (!p0GhostFlowReader) {
        throw std::runtime_error("P0 flow readback requires the independent diagnostic wrapper");
    }
    auto values = p0GhostFlowReader(renderer);
    std::ofstream raw(output / "pair0-phase2-arena.f32", std::ios::binary);
    raw.write(reinterpret_cast<const char *>(values.data()), std::streamsize(values.size() * sizeof(float)));
    if (!raw) {
        throw std::runtime_error("Cannot save P0 arena");
    }
    const auto &r = net.render;
    auto at = [&](int base, float x, float y, int c) {
        x = std::clamp(x, 0.f, float(r.iw - 1));
        y = std::clamp(y, 0.f, float(r.ih - 1));
        int x0 = int(x);
        int y0 = int(y);
        int x1 = std::min(x0 + 1, r.iw - 1);
        int y1 = std::min(y0 + 1, r.ih - 1);
        float fx = x - x0;
        float fy = y - y0;
        auto read = [&](int px, int py) {
            return values.at(size_t(base + c * r.iw * r.ih + py * r.iw + px));
        };
        float a = read(x0, y0) * (1 - fx) + read(x1, y0) * fx;
        float b = read(x0, y1) * (1 - fx) + read(x1, y1) * fx;
        return a * (1 - fy) + b * fy;
    };
    Json rows = Json::array();
    // 覆盖三处数字副影、中心标记及周围背景。phase2 t=.5，k=0，无固定点反查。
    for (int y = 180; y <= 260; y += 4) {
        for (int x = 480; x <= 816; x += 2) {
            float px = (float(x) + .5f) / w * r.sx * .25f - .5f;
            float py = (float(y) + .5f) / h * r.sy * .25f - .5f;
            float qx = std::clamp(px, 4.f, float(r.iw - 5));
            float qy = std::clamp(py, 4.f, float(r.ih - 5));
            Json flow = Json::array();
            Json logits = Json::array();
            for (int c = 0; c < 4; ++c) {
                flow.push_back(at(r.a, qx, qy, c));
            }
            float maximum = -1e20f;
            for (int c = 0; c < r.channels; ++c) {
                float z = at(r.b, qx, qy, c);
                logits.push_back(z);
                maximum = std::max(maximum, z);
            }
            Json shares = Json::array();
            double sum = 0;
            for (const auto &z : logits) {
                sum += std::exp(z.get<double>() - maximum);
            }
            for (const auto &z : logits) {
                shares.push_back(std::exp(z.get<double>() - maximum) / sum);
            }
            rows.push_back(Json{{"x", x}, {"y", y}, {"map_xy", {qx, qy}}, {"flow_internal_px", flow},
                                {"a_source_xy", {x + flow[0].get<float>() * w / r.sx,
                                                 y + flow[1].get<float>() * h / r.sy}},
                                {"b_source_xy", {x + flow[2].get<float>() * w / r.sx,
                                                 y + flow[3].get<float>() * h / r.sy}},
                                {"visibility_logits", logits}, {"visibility_shares", shares}});
        }
    }
    Json data{{"phase", 2}, {"factor", 4}, {"t", .5}, {"linear_phase", net.linear},
              {"flow_base_float_index", r.a}, {"visibility_base_float_index", r.b},
              {"residual_base_float_index", r.param}, {"flow_w", r.iw}, {"flow_h", r.ih},
              {"visibility_channels", r.channels}, {"internal_w", r.sx}, {"internal_h", r.sy},
              {"output_w", w}, {"output_h", h}, {"render_op", r.op},
              {"arena_float_count", values.size()}, {"map_scale", .25},
              {"flow_units", "internal input pixels; source displacement = flow * output/internal"},
              {"arena_sha256", sha256(std::string_view(reinterpret_cast<const char *>(values.data()), values.size() * 4))},
              {"rows", rows}};
    std::ofstream report(output / "pair0-phase2-flow.json");
    report << data.dump(2);
    if (!report) {
        throw std::runtime_error("Cannot save P0 flow metadata");
    }
}

static bool p0GhostStableCPU(const std::vector<UINT> &a, const std::vector<UINT> &b, int w, int h, int x, int y) {
    auto at = [&](const std::vector<UINT> &v, int px, int py) {
        px = std::clamp(px, 0, w - 1);
        py = std::clamp(py, 0, h - 1);
        return v[size_t(py) * w + px];
    };
    auto difference = [&](UINT u, UINT v) {
        int d = 0;
        for (int c = 0; c < 3; ++c) {
            d = std::max(d, std::abs(int((u >> (8 * c)) & 255) - int((v >> (8 * c)) & 255)));
        }
        return d;
    };
    auto agrees = [&](int px, int py) {
        for (int ky = -1; ky <= 1; ++ky) {
            for (int kx = -1; kx <= 1; ++kx) {
                if (difference(at(a, px + kx, py + ky), at(b, px + kx, py + ky)) > 2) {
                    return false;
                }
            }
        }
        return true;
    };
    if (!agrees(x, y)) {
        return false;
    }
    UINT c = at(a, x, y);
    int hits = 0;
    for (int j = 0; j < 9; ++j) {
        if (j == 4) {
            continue;
        }
        int dx = j % 3 - 1;
        int dy = j / 3 - 1;
        for (int r = 4; r <= 16; r += 4) {
            int px = x + dx * r;
            int py = y + dy * r;
            int contrast = 0;
            for (int ky = -1; ky <= 1; ++ky) {
                for (int kx = -1; kx <= 1; ++kx) {
                    contrast = std::max(contrast, difference(c, at(a, px + kx, py + ky)));
                }
            }
            if (contrast > .08 * 255 && agrees(px, py)) {
                ++hits;
                break;
            }
        }
        if (hits >= 2) {
            return true;
        }
    }
    return false;
}

static Json p0GhostProtectionOracle(int w, int h) {
    Json rows = Json::array();
    for (int test = 0; test < 5; ++test) {
        auto a = p0GhostPixels(w, h, 640, 0, 1, 0);
        int cx = 640;
        if (test == 1) {
            cx = 644;
        } else if (test == 2) {
            cx = 656;
        }
        auto b = p0GhostPixels(w, h, cx, 192, 1, 1);
        if (test == 3) {
            for (int y = 200; y <= 240; ++y) {
                for (int x = 640; x < 650; ++x) {
                    b[size_t(y) * w + x] = 0xff949494;
                }
            }
        } else if (test == 4) {
            // 故意制造中心同色，周围不同，不能因中心相等判成固定结构。
            for (int y = 204; y <= 236; ++y) {
                for (int x = 624; x <= 656; ++x) {
                    b[size_t(y) * w + x] = 0xff686868;
                    if (x >= 637 && x <= 643 && y >= 217 && y <= 223) {
                        a[size_t(y) * w + x] = 0xff949494;
                        b[size_t(y) * w + x] = 0xff949494;
                    }
                }
            }
        }
        int stable = 0;
        int changed = 0;
        int wrong = 0;
        for (int y = 204; y <= 236; y += 2) {
            for (int x = 620; x <= 676; x += 2) {
                bool held = p0GhostStableCPU(a, b, w, h, x, y);
                bool moving = a[size_t(y) * w + x] != b[size_t(y) * w + x];
                stable += int(held);
                changed += int(moving);
                wrong += int(held && moving);
            }
        }
        rows.push_back(Json{{"test", test}, {"marker_a", 640}, {"marker_b", cx},
                            {"stable_at_a_center", p0GhostStableCPU(a, b, w, h, 640, 220)},
                            {"stable_at_b_center", p0GhostStableCPU(a, b, w, h, cx, 220)},
                            {"stable_samples", stable}, {"changed_samples", changed},
                            {"held_changed_samples", wrong}, {"cpu_oracle_only", true}});
    }
    return rows;
}

int p0GhostEvidence() {
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    wchar_t path[32768]{};
    DWORD length = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_DIR", path, 32768);
    if (!length || length >= 32768) {
        throw std::runtime_error("CHIHAYA_P0_GHOST_DIR must name a new directory");
    }
    fs::path output(path);
    int fixture = 0;
    wchar_t selection[4]{};
    DWORD selectionLength = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_CASE", selection, 4);
    if (selectionLength) {
        if (selectionLength == 1 && selection[0] == L'1') {
            fixture = 1;
        } else if (selectionLength != 1 || selection[0] != L'0') {
            throw std::runtime_error("CHIHAYA_P0_GHOST_CASE must be 0 or 1");
        }
    }
    wchar_t asyncOption[4]{};
    DWORD asyncLength = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_ASYNC", asyncOption, 4);
    bool asynchronous = asyncLength == 1 && asyncOption[0] == L'1';
    wchar_t flowOption[4]{};
    DWORD flowLength = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_FLOW", flowOption, 4);
    bool dumpFlow = flowLength == 1 && flowOption[0] == L'1';
    if (dumpFlow && (fixture != 1 || asynchronous || !p0GhostFlowReader)) {
        throw std::runtime_error("Flow evidence requires serial case1 and the diagnostic wrapper");
    }
    wchar_t controlOption[4]{};
    DWORD controlLength = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_CONTROL", controlOption, 4);
    int control = 0;
    if (controlLength) {
        if (controlLength != 1 || controlOption[0] < L'0' || controlOption[0] > L'5' || fixture != 1 || asynchronous) {
            throw std::runtime_error("P0 control must be 0..5 within serial case1");
        }
        control = controlOption[0] - L'0';
    }
    if (asyncLength && !asynchronous && (asyncLength != 1 || asyncOption[0] != L'0')) {
        throw std::runtime_error("CHIHAYA_P0_GHOST_ASYNC must be 0 or 1");
    }
    fs::path reference;
    if (asynchronous) {
        if (fixture != 1) {
            throw std::runtime_error("Asynchronous P0 evidence is restricted to new fixture 1");
        }
        wchar_t expected[32768]{};
        DWORD expectedLength = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_REFERENCE", expected, 32768);
        if (!expectedLength || expectedLength >= 32768 || !fs::is_regular_file(expected)) {
            throw std::runtime_error("Asynchronous P0 evidence requires the serial tail BGRA reference");
        }
        reference = expected;
    }
    if (fs::exists(output)) {
        throw std::runtime_error("P0 evidence directory must be new");
    }
    fs::create_directories(output);
    std::ofstream report(output / "results.jsonl");
    auto emit = [&](Json row) {
        report << row.dump() << '\n';
        report.flush();
        std::cout << row.dump() << std::endl;
        if (!report) {
            throw std::runtime_error("Cannot write P0 report");
        }
    };
    int w = 1280;
    int h = 720;
    emit(Json{{"kind", "protection_math_oracle"}, {"cases", p0GhostProtectionOracle(w, h)}});
    ui::Application app;
    ui::Window window("P0 digital evidence", {w, h});
    HWND hwnd = static_cast<HWND>(ui::native::handle(window));
    com_ptr<IDXGIFactory2> factory;
    check(CreateDXGIFactory1(__uuidof(IDXGIFactory2), factory.put_void()));
    com_ptr<IDXGIAdapter1> adapter;
    check(factory->EnumAdapters1(0, adapter.put()));
    DXGI_ADAPTER_DESC1 gpu{};
    check(adapter->GetDesc1(&gpu));
    com_ptr<ID3D11Device> d;
    com_ptr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                           nullptr, 0, D3D11_SDK_VERSION, d.put(), nullptr, ctx.put()));
    Json request{{"fg", true}, {"model", "flyhighfg2"}, {"renderer", "dx12"}, {"factor", 4},
                 {"implementation_standard", 2147483647}, {"plus_optimizations", false}, {"fast", false},
                 {"fast_render", false}, {"linear", false}, {"static_hud", false}, {"anchor", "contours"},
                 {"pin", true}, {"contrail", "off"}, {"scene", false}, {"internal", 0},
                 {"filter", 1}, {"sharp", false}, {"ratio", 1}, {"osd", 0}, {"independent", false},
                 {"autotune", false}, {"pacer", false}};
    Config c(request);
    auto net = loadNetwork(nullptr, w, h, c, &gpu);
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = w;
    desc.Height = h;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    Render12 renderer(factory.get(), adapter.get(), d.get(), hwnd, desc, w, h, c);
    renderer.model(net);
    wchar_t protectionPath[32768]{};
    DWORD protectionLength = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_PROTECTION", protectionPath, 32768);
    wchar_t patchOption[2]{};
    bool patchCandidate = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_PATCH", patchOption, 2) == 1 && patchOption[0] == L'1';
    wchar_t timingOption[2]{};
    bool timingCandidate = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_TIMING", timingOption, 2) == 1 && timingOption[0] == L'1';
    wchar_t branchOption[2]{};
    bool branchCandidate = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_BRANCHES", branchOption, 2) == 1 && branchOption[0] == L'1';
    if (protectionLength) {
        if (protectionLength >= 32768 || !p0GhostProtectionInstaller || fixture != 1 || asynchronous ||
            c.model != "flyhighfg2" || net.model != "FlyHighFG2" ||
            net.weightHash != "75AEDC9222EE928BCD89C1EBCF8D2E53615902675CF03FB33A38C047ED0F2CB0" ||
            net.width != 856 || net.height != 480 || net.render.op != 10) {
            throw std::runtime_error("P0 protection does not support this exact diagnostic configuration");
        }
        p0GhostProtectionInstaller(renderer, protectionPath);
    }
    if (patchCandidate && (!protectionLength || !p0GhostPatchPreparer)) {
        throw std::runtime_error("GPU patch requires the explicit P0 protection configuration");
    }
    if (timingCandidate && (!patchCandidate || !p0GhostProtectionMeasure)) {
        throw std::runtime_error("P0 GPU timing requires the explicit patch candidate");
    }
    if (branchCandidate && (!patchCandidate || !p0GhostProtectionBranches)) {
        throw std::runtime_error("P0 branch replay requires the explicit patch candidate");
    }
    auto input = image(d.get(), w, h);
    Overlay overlay;
    emit(Json{{"kind", "scope"}, {"request", request}, {"fixture", fixture}, {"asynchronous", asynchronous},
              {"effective_anchor", c.anchor}, {"protection_candidate", protectionLength > 0},
              {"patch_candidate", patchCandidate}, {"control", control},
              {"gpu", utf8(gpu.Description)}, {"weight_hash", net.weightHash},
              {"render_op", net.render.op}, {"internal_w", net.width}, {"internal_h", net.height},
              {"performance_measured", false}, {"capture_used", false}, {"phone_used", false}});
    int generated = 0;
    int saved = 0;
    bool stop = false;
    int firstScene = 0;
    if (fixture == 1) {
        firstScene = 2;
    }
    for (int scene = firstScene; scene < 3 && !stop; ++scene) {
        renderer.finish();
        renderer.reset();
        net.previousPair = false;
        int count = 2;
        if (scene == 2) {
            count = 8;
        }
        if (protectionLength || control) {
            count = 2;
        }
        std::vector<std::vector<UINT>> prepared;
        if (asynchronous) {
            // 先生成、保存全部CPU原帧。入队期间不写大图、投影或逐行flush，避免磁盘等待替代GPU并发。
            for (int n = 0; n < count; ++n) {
                int x = 0;
                int u = 0;
                p0GhostParameters(scene, n, fixture, x, u);
                auto pixels = p0GhostPixels(w, h, x, u, fixture, n);
                std::string name = "scene" + std::to_string(scene) + "-source" + std::to_string(n);
                emit(Json{{"kind", "source"}, {"scene", scene}, {"source", n}, {"x", x}, {"background", u},
                          {"file", p0GhostSave(output, name, pixels, w, h)},
                          {"metrics", p0GhostMetrics(pixels, w, x, x)}});
                prepared.push_back(std::move(pixels));
            }
        }
        int previousX = 640;
        for (int n = 0; n < count && !stop; ++n) {
            int x = 0;
            int u = 0;
            p0GhostParameters(scene, n, fixture, x, u);
            if (control == 1 || control == 4) {
                // 小幅真实前景运动，不能按同位结构错误锁住。
                x = 640 + 4 * n;
            } else if (control == 5) {
                x = 640 + 3 * n;
            }
            if (asynchronous) {
                ctx->UpdateSubresource(input.texture.get(), 0, nullptr, prepared[n].data(), w * 4, 0);
                renderer.input(input.texture.get());
                if (n > 0) {
                    for (int phase = 1; phase < 4; ++phase) {
                        double pair = 0;
                        double mid = 0;
                        renderer.generate(net, phase, 4, pair, mid, nullptr, false);
                        renderer.output(true, overlay, hwnd, true);
                        ++generated;
                    }
                    net.previousPair = true;
                }
                // 与真实native主循环相同，在三个生成相位之后输出真实B帧。
                renderer.output(false, overlay, hwnd, true);
                continue;
            }
            auto pixels = p0GhostPixels(w, h, x, u, fixture, n);
            if (control == 4) {
                pixels = p0GhostTexturedPixels(w, h, x, u, n);
            } else if (control == 5) {
                pixels = p0GhostTexturedPixels(w, h, x, u, n, nullptr, 2 * n);
            }
            if (control == 2 && n == 1) {
                // 新遮挡边界，与原首pair远处遮挡杆不同。
                for (int y = 200; y <= 240; ++y) {
                    for (int px = 640; px < 650; ++px) {
                        pixels[size_t(y) * w + px] = 0xff949494;
                    }
                }
            }
            if (control == 3) {
                // 同色巧合：只让局部中心3x3相等，周围结构保持不一致。
                for (int y = 217; y <= 223; ++y) {
                    for (int px = 637; px <= 643; ++px) {
                        pixels[size_t(y) * w + px] = 0xff949494;
                    }
                }
                if (n == 1) {
                    for (int y = 204; y <= 236; ++y) {
                        for (int px = 624; px <= 656; ++px) {
                            if (px < 637 || px > 643 || y < 217 || y > 223) {
                                pixels[size_t(y) * w + px] = 0xff686868;
                            }
                        }
                    }
                }
            }
            std::string prefix = "scene" + std::to_string(scene) + "-source" + std::to_string(n);
            emit(Json{{"kind", "source"}, {"scene", scene}, {"source", n}, {"x", x}, {"background", u},
                      {"file", p0GhostSave(output, prefix, pixels, w, h)},
                      {"metrics", p0GhostMetrics(pixels, w, x, x)}});
            ctx->UpdateSubresource(input.texture.get(), 0, nullptr, pixels.data(), w * 4, 0);
            renderer.input(input.texture.get());
            // 先核验真实跨 API 输入与 1:1 输出，避免把上传或读回错误误算成模型多影。
            renderer.output(false, overlay, hwnd, true);
            auto uploaded = p0GhostRead(renderer, w, h);
            int maximum = 0;
            for (size_t i = 0; i < pixels.size(); ++i) {
                for (int k = 0; k < 4; ++k) {
                    int expected = (pixels[i] >> (8 * k)) & 255;
                    int actual = (uploaded[i] >> (8 * k)) & 255;
                    maximum = std::max(maximum, std::abs(expected - actual));
                }
            }
            emit(Json{{"kind", "uploaded"}, {"scene", scene}, {"source", n}, {"max_byte_error", maximum},
                      {"file", p0GhostSave(output, prefix + "-uploaded", uploaded, w, h)}});
            if (maximum > 1) {
                stop = true;
                emit(Json{{"kind", "early_stop"}, {"scene", scene}, {"source", n},
                          {"reason", "input bridge or 1:1 output mismatch; no following model generation"}});
                break;
            }
            if (n == 0) {
                continue;
            }
            if (patchCandidate) {
                p0GhostPatchPreparer(renderer, protectionPath);
            }
            bool suspect = false;
            for (int phase = 1; phase < 4; ++phase) {
                double pair = 0;
                double mid = 0;
                renderer.generate(net, phase, 4, pair, mid, nullptr, false);
                if (timingCandidate && phase == 2) {
                    p0GhostProtectionMeasure(renderer, net, phase);
                }
                if (dumpFlow && n == 1 && phase == 2) {
                    p0GhostFlowSave(renderer, net, output, w, h);
                }
                renderer.output(true, overlay, hwnd, true);
                auto result = p0GhostRead(renderer, w, h);
                if (control == 4 || control == 5) {
                    std::vector<float> coverage;
                    double cx = 640 + phase;
                    double vertical = 0;
                    if (control == 5) {
                        cx = 640 + .75 * phase;
                        vertical = .5 * phase;
                    }
                    auto truth = p0GhostTexturedPixels(w, h, cx, 48 * phase, double(phase) / 4, &coverage, vertical);
                    int maximum = 0;
                    int count = 0;
                    int outside = 0;
                    double error = 0;
                    for (size_t i = 0; i < result.size(); ++i) {
                        if (coverage[i] == 1) {
                            ++count;
                            for (int c = 0; c < 3; ++c) {
                                int a = int((truth[i] >> (8 * c)) & 255);
                                int b = int((result[i] >> (8 * c)) & 255);
                                int d = std::abs(a - b);
                                error += d;
                                maximum = std::max(maximum, d);
                            }
                        } else if (coverage[i] == 0) {
                            int a = result[i] & 255;
                            int b = (result[i] >> 8) & 255;
                            int c = (result[i] >> 16) & 255;
                            if (std::max({a, b, c}) - std::min({a, b, c}) > 1) {
                                ++outside;
                            }
                        }
                    }
                    emit(Json{{"kind", "textured_truth"}, {"phase", phase}, {"aa_samples", 16},
                              {"file", p0GhostSave(output, "truth-phase" + std::to_string(phase), truth, w, h)},
                              {"fully_covered_pixels", count}, {"foreground_max_byte_error", maximum},
                              {"foreground_mae_bytes", error / std::max(1, count * 3)},
                              {"colored_pixels_outside_foreground", outside},
                              {"background_quality_verdict", "not inferred from foreground metrics"}});
                }
                Json metrics = p0GhostMetrics(result, w, previousX, x);
                std::string name = "scene" + std::to_string(scene) + "-pair" + std::to_string(n - 1) +
                                   "-phase" + std::to_string(phase);
                bool anomaly = metrics["yellow_mass"].get<double>() <= 0;
                if (!metrics["outside_fraction"].is_null() && metrics["outside_fraction"].get<double>() > .1) {
                    anomaly = true;
                }
                suspect = suspect || anomaly;
                emit(Json{{"kind", "generated"}, {"scene", scene}, {"a", n - 1}, {"b", n},
                          {"phase", phase}, {"factor", 4}, {"metrics", metrics},
                          {"file", p0GhostSave(output, name, result, w, h)}, {"diagnostic_anomaly", anomaly}});
                if (branchCandidate && phase == 2) {
                    p0GhostProtectionBranches(renderer, net, phase, protectionPath);
                    renderer.output(true, overlay, hwnd, true);
                    auto branches = p0GhostRead(renderer, w, h);
                    emit(Json{{"kind", "protection_branches"}, {"phase", phase},
                              {"file", p0GhostSave(output, "protection-branches-phase2", branches, w, h)},
                              {"channel", "R byte"}, {"codes", {"0 original generate", "1 short trajectory",
                                  "2 reject both raw", "3 reject A use B", "4 reject B use A", "5 local visibility blend"}},
                              {"model_rerun", false}, {"timing_sample", false}});
                }
                ++generated;
                ++saved;
            }
            net.previousPair = true;
            previousX = x;
            if (suspect) {
                stop = true;
                emit(Json{{"kind", "early_stop"}, {"scene", scene}, {"pair", n - 1},
                          {"reason", "yellow support anomaly; inspect saved inputs and outputs"}});
            }
        }
    }
    renderer.finish();
    if (asynchronous) {
        // 批处理结束才等待。此后只重画已保留的最后中间帧，不再执行模型或推进输入。
        renderer.output(true, overlay, hwnd, true);
        auto tail = p0GhostRead(renderer, w, h);
        if (fs::file_size(reference) != tail.size() * 4) {
            throw std::runtime_error("Serial P0 tail size does not match");
        }
        std::vector<UINT> expected(tail.size());
        std::ifstream source(reference, std::ios::binary);
        if (!source.read(reinterpret_cast<char *>(expected.data()), std::streamsize(expected.size() * 4))) {
            throw std::runtime_error("Cannot read serial P0 tail");
        }
        int maximum = 0;
        size_t different = 0;
        for (size_t i = 0; i < tail.size(); ++i) {
            if (tail[i] != expected[i]) {
                ++different;
            }
            for (int k = 0; k < 4; ++k) {
                int a = (tail[i] >> (8 * k)) & 255;
                int b = (expected[i] >> (8 * k)) & 255;
                maximum = std::max(maximum, std::abs(a - b));
            }
        }
        emit(Json{{"kind", "asynchronous_tail"}, {"scene", 2}, {"a", 6}, {"b", 7}, {"phase", 3},
                  {"file", p0GhostSave(output, "asynchronous-tail", tail, w, h)},
                  {"metrics", p0GhostMetrics(tail, w, 644, 640)},
                  {"reference_sha256", sha256(std::string_view(reinterpret_cast<const char *>(expected.data()), expected.size() * 4))},
                  {"different_pixels", different}, {"max_byte_error", maximum}, {"bit_identical", different == 0},
                  {"intermediate_readbacks", 0}, {"present_called", false}});
        ++saved;
    }
    emit(Json{{"kind", "summary"}, {"generated_images", saved}, {"generated_phases", generated},
              {"asynchronous", asynchronous}, {"early_stop", stop},
              {"model", "flyhighfg2"}, {"factor", 4}, {"backend", "dx12"},
              {"synthetic_only", true}, {"performance_measured", false}, {"user_issue_fixed", false}});
    return 0;
}
