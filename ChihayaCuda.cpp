#include "pch.h"
#include "ChihayaScaling.h"

#if defined(_WIN32) && defined(CHI_PREVIEW_BUILD)
#include <fstream>
#include <iostream>
#include <map>
#include <fcntl.h>
#include <io.h>
#if defined(CHI_CUDA12)
#include <cuda.h>
#include <nvrtc.h>
#include <DirectXPackedVector.h>
#endif

namespace chihaya {
namespace {
using std::string;
using std::to_string;

void check(bool ok, const string &what) {
    if (!ok) {
        throw std::runtime_error(what);
    }
}

string verified(const fs::path &path, string hash) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    auto n = f.tellg();
    check(n > 0 && n <= 64 * 1024 * 1024, "missing or invalid " + path.filename().string());
    string bytes(size_t(n), '\0');
    f.seekg(0);
    for (char &c : hash) {
        if (c >= 'a' && c <= 'f') {
            c -= 'a' - 'A';
        }
    }
    check(f.read(bytes.data(), n) && sha256(bytes) == hash, "digest " + path.filename().string());
    return bytes;
}

struct Plan {
    int w = 0, h = 0, factor = 0, scale = 0;
    RtGrid grid;
    string model, graph, kernel, source, compose, motion, sr, side;
    Json layers, srInfo, sideInfo, key;
};

void bindMotion(Plan &p, const string &graph, const string &manifest, string weights) {
    Json m = Json::parse(manifest);
    check(m.at("model") == p.model && Json::parse(graph).at("prepool") == p.grid.stride, "motion ABI");
    p.layers = m.at("layers");
    p.motion = std::move(weights);
    p.key["motion"] = sha256(p.motion);
}

void focus(Plan &p, const fs::path &root, const string &kernel) {
    const auto index = Json::parse(verified(root / "index.json",
        "F57C37ACB9F786DA5BFB298007809AB4D660711E7900D76DAAB85F050963C16A"));
    string file = "graphs/" + p.graph + ".json";
    string hash = index.at("graphs").at(file);
    auto g = Json::parse(verified(root / file, hash));
    check(g.at("standard") == 2147483647 && g.at("id") == "chihaya.focus.20261226." + p.graph &&
          g.at("model") == p.model && g.at("factor") == p.factor && g.at("scale") == p.scale &&
          g.at("kernel") == kernel && g.at("backend") == "CUDA" && g.at("precision") == "FP16", "graph ABI");
    p.kernel = kernel;
    p.key["graph_sha256"] = hash;
    bool found = false;
    for (const auto &s : g.at("shapes")) {
        if (s.at("input_wh") == Json::array({p.w, p.h}) &&
            s.at("output_wh") == Json::array({p.w * p.scale, p.h * p.scale})) {
            p.grid.w = s.at("motion_wh")[0];
            p.grid.h = s.at("motion_wh")[1];
            found = true;
            break;
        }
    }
    check(found, "unsupported focus size");
    std::map<string, string> data;
    for (const auto &[name, digest] : g.at("resources").items()) {
        data.emplace(name, verified(root / name, digest));
    }
    string dir = g.at("motion_dir"), aux = g.at("aux_dir");
    bindMotion(p, data.at(dir + "graph.json"), data.at(dir + "manifest.json"), std::move(data.at(dir + "weights.bin")));
    string name = "CUDA/" + kernel + "/kernel.cu";
    if (p.factor == 4) {
        p.sideInfo = Json::parse(data.at(aux + "quarter.json"));
        check(p.sideInfo.at("midpoint_sha256") == g.at("resources").at(dir + "weights.bin"), "quarter pairing");
        p.side = std::move(data.at(aux + "quarter.bin"));
        p.source = std::move(data.at(name));
    } else if (p.factor == 2) {
        p.srInfo = Json::parse(data.at(aux + "sr2x.json"));
        p.sr = std::move(data.at(aux + "sr2x.bin"));
        p.source = std::move(data.at("CUDA/MotionSR/kernel.cu"));
        p.compose = std::move(data.at(name));
    }
}

void base(Plan &p, const fs::path &root, const string &mid) {
    if (p.factor == 2) {
        check(p.graph == mid, "unsupported base x2 graph for " + p.model);
    } else if (p.factor == 4) {
        check(p.graph == "swift" || p.graph == "quarter", "unsupported base x4 graph for " + p.model);
    }
    const string hash = "AE35E46ACE563FEAD90E7AFEA3DC3DB064887546315E86AF7227898D8E988A1B";
    auto catalog = Json::parse(verified(root / "catalog.json", hash));
    auto &model = catalog.at("models").at(p.model);
    auto &digests = model.at("sha256");
    auto read = [&](const string &name) {
        return verified(root / p.model / name, digests.at(name));
    };
    string dir = mid + "/";
    p.key["catalog"] = hash;
    p.key["graph_sha256"] = digests.at(dir + "graph.json");
    read("LICENSE-RIFE.txt");
    bindMotion(p, read(dir + "graph.json"), read(dir + "manifest.json"), read(dir + "weights.bin"));
    if (p.factor == 2) {
        check(model.at("x2_preferred") == mid, "base x2");
        p.kernel = "MotionSR";
        p.source = verified(root / "CUDA/MotionSR/kernel.cu",
            "5249aa1bfb7517d3b60465853f9254c68a83eb678c0a5e1fb1d385cc2ea40e11");
    } else if (p.factor == 4) {
        check(model.at("exact_x4_midpoint") == mid, "base x4");
        if (p.graph == "swift") {
            p.kernel = "Swift";
            p.sideInfo = Json::parse(read("swift.json"));
            p.source = verified(root / "CUDA/Swift/kernel.cu",
                "de16ea4ac2be561764f4bc0dbb05e40f4f6f84004ea7e74343e470a65aa171c7");
        } else if (p.graph == "quarter") {
            p.kernel = "Quarter";
            p.sideInfo = Json::parse(read("quarter.json"));
            p.side = read("quarter.bin");
            p.source = verified(root / "CUDA/Quarter/kernel.cu",
                "8560f806c269b8b7b3ea16fdc98b904516a994cc8325e6ee7c35669b7bb52346");
        }
        check(!p.source.empty() && p.sideInfo.at("midpoint_sha256") == digests.at(dir + "weights.bin"), "base pairing");
    }
    if (p.scale == 2) {
        p.srInfo = Json::parse(read("sr2x.json"));
        p.sr = read("sr2x.bin");
    }
}

void selectGraph(Plan &p, const fs::path &root) {
    auto dir = root / "base/Chihaya-CUDA";
    if (p.model == "Chihaya-sq") {
        base(p, dir, "midpoint-x4");
    } else if (p.model == "Chihaya-lemoe") {
        if (p.factor == 2) {
            base(p, dir, "temporal-x2");
        } else if (p.factor == 4) {
            base(p, dir, "midpoint-x4");
        }
    } else if (p.model == "Chihaya-yaoxi") {
        if (p.graph == "bolt375") {
            focus(p, root / "focus", "Needle");
        } else if (p.graph == "bolt344") {
            focus(p, root / "focus", "Needle");
        } else if (p.graph == "gate425") {
            focus(p, root / "focus", "Split");
        } else if (p.factor == 2) {
            base(p, dir, "temporal-x2");
        } else if (p.factor == 4) {
            base(p, dir, "midpoint-x4");
        }
    } else if (p.model == "Chihaya-tsuki") {
        if (p.graph == "veil875") {
            focus(p, root / "focus", "veil");
        } else if (p.graph == "veil750") {
            focus(p, root / "focus", "veil");
        } else if (p.graph == "relax875") {
            focus(p, root / "focus", "relax");
        } else if (p.factor == 2) {
            base(p, dir, "temporal-x2");
        } else if (p.factor == 4) {
            base(p, dir, "midpoint-x4");
        }
    }
    check(!p.source.empty(), "unsupported graph");
}

Plan prepare(const Json &q) {
    check(q.at("standard") == 2147483647 && q.at("standard").is_number_integer(), "Latest only");
    Plan p;
    p.model = q.at("model");
    p.graph = q.at("graph");
    auto integer = [&](const char *name, int limit) {
        auto &x = q.at(name);
        check(x.is_number_integer() && x > 0 && x <= limit, name);
        return x.get<int>();
    };
    p.w = integer("width", 2560);
    p.h = integer("height", 1440);
    p.factor = integer("factor", 4);
    p.scale = integer("scale", 2);
    check(p.factor == 2 || p.factor == 4, "factor");
    p.grid = rtGrid(2147483647, p.model, p.w, p.h);
    check(p.grid.w && p.w >= 32 && p.h >= 32, "unsupported input");
    check(q.at("surface") == "SDR RGBA8", "surface");
    // 这里只接收紧排的离线帧对。渲染器名用于隔离会话，不能据此导入游戏纹理。
    string renderer = q.at("renderer");
    if (renderer == "dx11") {
        check(q.at("backend") == "cuda", "DX11 backend");
    } else if (renderer == "dx11-enhanced") {
        check(q.at("backend") == "cuda", "DX11 Enhanced backend");
    } else if (renderer == "dx12") {
        check(q.at("backend") == "cuda", "DX12 backend");
    } else if (renderer == "vulkan") {
        check(q.at("backend") == "cuda", "Vulkan backend");
    } else {
        throw std::runtime_error("renderer");
    }
    wchar_t exe[32768];
    DWORD n = GetModuleFileNameW(nullptr, exe, 32768);
    check(n > 0 && n < 32768, "host path");
    auto root = fs::path(exe).parent_path() / "ChihayaCUDA";
    p.key = {{"standard", 2147483647}, {"renderer", renderer}, {"backend", "cuda"}, {"model", p.model},
             {"graph", p.graph}, {"input", {p.w, p.h}}, {"factor", p.factor}, {"scale", p.scale},
             {"precision", "FP16"}, {"interop", false}};
    if (q.at("plus") == false) {
        p.key["plus"] = false;
        selectGraph(p, root);
    } else if (q.at("plus") == true) {
        p.key["plus"] = true;
        selectGraph(p, root);
    } else {
        throw std::runtime_error("plus");
    }
    p.key["kernel"] = sha256(p.source);
    p.key["grid"] = {p.grid.w, p.grid.h};
    if (!p.compose.empty()) {
        p.key["compose"] = sha256(p.compose);
    }
    if (!p.side.empty()) {
        p.key["quarter"] = sha256(p.side);
    }
    if (!p.sr.empty()) {
        p.key["sr"] = sha256(p.sr);
    }
    return p;
}

#if defined(CHI_CUDA12)
using Ptr = CUdeviceptr;
using namespace DirectX::PackedVector;

// 每个线程算一个像素的四个输出通道。转置卷积只访问可整除的输入坐标。
constexpr char convolution[] = R"cu(
extern "C" __global__ void conv(const half *in, const half *weights, const half *bias, half *out,
    int n, int w, int h, int ow, int oh, int ci, int pitch, int co, int k, int stride, int residual, float slope) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n * ow * oh * (co / 4)) {
        return;
    }
    int g = i % (co / 4), j = i / (co / 4);
    int x = j % ow, y = j / ow % oh, b = j / (ow * oh);
    float acc[4] = {};
    for (int ky = 0; ky < k; ++ky) {
        int v;
        if (stride == -2) {
            v = y + 1 - ky;
            if (v & 1) {
                continue;
            }
            v /= 2;
        } else {
            v = y * stride + ky - k / 2;
        }
        if (v < 0 || v >= h) {
            continue;
        }
        for (int kx = 0; kx < k; ++kx) {
            int u = x * stride + kx - k / 2;
            if (stride == -2) {
                u = x + 1 - kx;
                if (u & 1) {
                    continue;
                }
                u /= 2;
            }
            if (u < 0 || u >= w) {
                continue;
            }
            const half *a = in + ((b * h + v) * w + u) * pitch;
            const half *f = weights + ((g * k + ky) * k + kx) * ci * 4;
            for (int c = 0; c < ci; c += 4) {
                #pragma unroll
                for (int t = 0; t < 4; ++t) {
                    float z = __half2float(a[c + t]);
                    #pragma unroll
                    for (int d = 0; d < 4; ++d) {
                        acc[d] = fmaf(z, __half2float(f[c * 4 + d * 4 + t]), acc[d]);
                    }
                }
            }
        }
    }
    #pragma unroll
    for (int d = 0; d < 4; ++d) {
        half z = __float2half(acc[d] + __half2float(bias[g * 4 + d]));
        if (residual) {
            z = __hadd(z, in[i * 4 + d]);
        }
        if (slope && __half2float(z) < 0) {
            z = __float2half(__half2float(z) * slope);
        }
        out[i * 4 + d] = z;
    }
}
)cu";

void ok(CUresult r) {
    check(r == CUDA_SUCCESS, "CUDA " + to_string(r));
}
void ok(nvrtcResult r) {
    check(r == NVRTC_SUCCESS, "NVRTC " + to_string(r));
}

struct Library {
    HMODULE dll = nullptr;
    ~Library() {
        if (dll) {
            FreeLibrary(dll);
        }
    }
    FARPROC get(const char *name) {
        auto fn = GetProcAddress(dll, name);
        check(fn != nullptr, name);
        return fn;
    }
};

struct Layer {
    int ci, co, k;
    Ptr weights, bias;
};

struct Session {
    Plan &p;
    Library driver, compiler;
    fs::path sdk;
    string arch;
    CUcontext ctx = nullptr;
    CUstream stream = nullptr;
    CUmodule main = nullptr, high = nullptr;
    CUgraphExec replay[2][2] = {};
    std::map<string, CUfunction> functions;
    std::map<string, Layer> layers;
    Ptr time = 0, slots[2] = {}, side[4] = {}, scratch[2] = {};
    int last = -1, slot = 0;
    explicit Session(Plan &plan) : p(plan) {}
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

#define DRIVER(name) decltype(&name) fn_##name = nullptr
    DRIVER(cuInit);
    DRIVER(cuDeviceGet);
    DRIVER(cuDeviceGetAttribute);
    DRIVER(cuDeviceGetUuid);
    DRIVER(cuDriverGetVersion);
    DRIVER(cuCtxCreate);
    DRIVER(cuCtxDestroy);
    DRIVER(cuStreamCreate);
    DRIVER(cuStreamSynchronize);
    DRIVER(cuStreamDestroy);
    DRIVER(cuModuleLoadData);
    DRIVER(cuModuleGetFunction);
    DRIVER(cuMemAlloc);
    DRIVER(cuMemcpyHtoD);
    DRIVER(cuMemcpyDtoH);
    DRIVER(cuLaunchKernel);
    DRIVER(cuStreamBeginCapture);
    DRIVER(cuStreamEndCapture);
    DRIVER(cuGraphInstantiateWithFlags);
    DRIVER(cuGraphDestroy);
    DRIVER(cuGraphLaunch);
    DRIVER(cuGraphExecDestroy);
#undef DRIVER
    ~Session() {
        if (ctx) {
            if (stream) {
                fn_cuStreamSynchronize(stream);
                for (auto &row : replay) {
                    for (auto exec : row) {
                        if (exec) {
                            fn_cuGraphExecDestroy(exec);
                        }
                    }
                }
                fn_cuStreamDestroy(stream);
            }
            // 离线宿主独占上下文，销毁时一并释放模块和所有设备内存。
            fn_cuCtxDestroy(ctx);
        }
    }

    CUmodule compile(const string &src, int w, int h) {
#define COMPILER(name) auto fn_##name = reinterpret_cast<decltype(&name)>(compiler.get(#name))
        COMPILER(nvrtcCreateProgram);
        COMPILER(nvrtcCompileProgram);
        COMPILER(nvrtcGetProgramLogSize);
        COMPILER(nvrtcGetProgramLog);
        COMPILER(nvrtcGetCUBINSize);
        COMPILER(nvrtcGetCUBIN);
        COMPILER(nvrtcDestroyProgram);
#undef COMPILER
        string opts[] = {"--gpu-architecture=" + arch, "--std=c++17", "--use_fast_math",
                         "-I" + (sdk / "include").string(), "-DW=" + to_string(p.grid.w),
                         "-DH=" + to_string(p.grid.h), "-DFW=" + to_string(w), "-DFH=" + to_string(h),
                         "-DSTRIDE=" + to_string(p.grid.stride)};
        std::vector<const char *> args;
        for (auto &s : opts) {
            args.push_back(s.c_str());
        }
        nvrtcProgram prog = nullptr;
        ok(fn_nvrtcCreateProgram(&prog, src.c_str(), "chihaya.cu", 0, nullptr, nullptr));
        CUmodule mod = nullptr;
        try {
            size_t n = 0;
            if (fn_nvrtcCompileProgram(prog, int(args.size()), args.data()) != NVRTC_SUCCESS) {
                ok(fn_nvrtcGetProgramLogSize(prog, &n));
                string log(n, '\0');
                ok(fn_nvrtcGetProgramLog(prog, log.data()));
                throw std::runtime_error(log);
            }
            ok(fn_nvrtcGetCUBINSize(prog, &n));
            string bytes(n, '\0');
            ok(fn_nvrtcGetCUBIN(prog, bytes.data()));
            ok(fn_cuModuleLoadData(&mod, bytes.data()));
        } catch (...) {
            fn_nvrtcDestroyProgram(&prog);
            throw;
        }
        ok(fn_nvrtcDestroyProgram(&prog));
        return mod;
    }

    Ptr alloc(size_t bytes, const void *data = nullptr) {
        Ptr ptr = 0;
        ok(fn_cuMemAlloc(&ptr, bytes));
        if (data) {
            ok(fn_cuMemcpyHtoD(ptr, data, bytes));
        }
        return ptr;
    }

    void upload(const Json &list, const string &data, bool sr) {
        for (const auto &[name, l] : list.items()) {
            int k = l.at("shape")[2], a = l.at("w_offset"), b = l.at("b_offset");
            int co = l.at("b_bytes").get<int>() / 4;
            int ci = l.at("w_bytes").get<int>() / (2 * co * k * k);
            int n = co * ci * k * k;
            check(ci % 4 == 0 && co % 4 == 0 && a >= 0 && a + 2 * n == b &&
                  size_t(b + 4 * co) <= data.size(), "weights " + name);
            std::vector<HALF> v(n + co);
            memcpy(v.data(), data.data() + a, n * 2);
            if (sr && name.starts_with("layers.")) {
                for (int c = 0; c < co; ++c) {
                    int j = ((c / 4 * 9 + 4) * (ci / 4) + c / 4) * 16 + c % 4 * 5;
                    v[j] = XMConvertFloatToHalf(1.f + XMConvertHalfToFloat(v[j]));
                }
            }
            for (int c = 0; c < co; ++c) {
                float bias;
                memcpy(&bias, data.data() + b + 4 * c, 4);
                v[n + c] = XMConvertFloatToHalf(bias);
            }
            for (auto x : v) {
                check((x & 0x7c00) != 0x7c00, "nonfinite");
            }
            Ptr mem = alloc(v.size() * 2, v.data());
            layers[name] = {ci, co, k, mem, mem + 2 * n};
        }
    }

    void init(int ordinal) {
        wchar_t path[32768];
        DWORD n = GetEnvironmentVariableW(L"CUDA_PATH", path, 32768);
        check(n > 0 && n < 32768 && fs::path(path).is_absolute(), "CUDA_PATH");
        sdk = path;
        driver.dll = LoadLibraryExW(L"nvcuda.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        compiler.dll = LoadLibraryExW((sdk / "bin/nvrtc64_120_0.dll").c_str(), nullptr,
                                     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        check(driver.dll && compiler.dll, "CUDA 12 driver or NVRTC unavailable");
#define EXPAND_SYMBOL(x) #x
#define LOAD(name) fn_##name = reinterpret_cast<decltype(&name)>(driver.get(EXPAND_SYMBOL(name)))
        LOAD(cuInit);
        LOAD(cuDeviceGet);
        LOAD(cuDeviceGetAttribute);
        LOAD(cuDeviceGetUuid);
        LOAD(cuDriverGetVersion);
        LOAD(cuCtxCreate);
        LOAD(cuCtxDestroy);
        LOAD(cuStreamCreate);
        LOAD(cuStreamSynchronize);
        LOAD(cuStreamDestroy);
        LOAD(cuModuleLoadData);
        LOAD(cuModuleGetFunction);
        LOAD(cuMemAlloc);
        LOAD(cuMemcpyHtoD);
        LOAD(cuMemcpyDtoH);
        LOAD(cuLaunchKernel);
        LOAD(cuStreamBeginCapture);
        LOAD(cuStreamEndCapture);
        LOAD(cuGraphInstantiateWithFlags);
        LOAD(cuGraphDestroy);
        LOAD(cuGraphLaunch);
        LOAD(cuGraphExecDestroy);
#undef LOAD
#undef EXPAND_SYMBOL
        ok(fn_cuInit(0));
        CUdevice dev;
        ok(fn_cuDeviceGet(&dev, ordinal));
        int a, b, version;
        CUuuid id;
        ok(fn_cuDeviceGetUuid(&id, dev));
        ok(fn_cuDriverGetVersion(&version));
        ok(fn_cuDeviceGetAttribute(&a, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, dev));
        ok(fn_cuDeviceGetAttribute(&b, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, dev));
        arch = "sm_" + to_string(a) + to_string(b);
        p.key["gpu"] = sha256({id.bytes, sizeof(id.bytes)});
        p.key["driver"] = version;
        p.key["arch"] = arch;
        ok(fn_cuCtxCreate(&ctx, 0, dev));
        ok(fn_cuStreamCreate(&stream, CU_STREAM_DEFAULT));
        main = compile(p.source + "\n" + convolution, p.w, p.h);
        if (!p.compose.empty()) {
            high = compile(p.compose, p.w * 2, p.h * 2);
        }
        float t = .5f;
        time = alloc(4, &t);
        upload(p.layers, p.motion, false);
        if (!p.sr.empty()) {
            upload(p.srInfo.at("layers"), p.sr, true);
        }
        if (!p.side.empty()) {
            const auto &list = p.sideInfo.at("layers");
            auto ptr = alloc(p.side.size(), p.side.data());
            for (size_t j = 0; j < list.size(); ++j) {
                size_t off = list[j].at("offset"), bytes = list[j].at("bytes");
                check(off + bytes <= p.side.size(), "quarter offset");
                if (p.kernel == "Quarter") {
                    if (j % 2 == 0) {
                        auto shape = list[j].at("shape");
                        int co = shape[0], ci = shape[1], k = shape[2];
                        std::vector<HALF> v(co * ci * k * k);
                        for (int y = 0; y < co; ++y) {
                            for (int x = 0; x < ci; ++x) {
                                for (int i = 0; i < k * k; ++i) {
                                    int dst = ((y / 4 * k * k + i) * (ci / 4) + x / 4) * 16 + y % 4 * 4 + x % 4;
                                    memcpy(&v[dst], p.side.data() + off + ((y * ci + x) * k * k + i) * 2, 2);
                                }
                            }
                        }
                        layers["side" + to_string(j / 2)] = {ci, co, k, alloc(bytes, v.data()),
                                                             ptr + list[j + 1].at("offset").get<size_t>()};
                    }
                } else {
                    check(j < 4, "quarter ABI");
                    side[j] = ptr + off;
                }
            }
        }
    }

    // 记录固定的调用序列，连续帧复用同一组设备缓冲。
    template<class... A>
    void run(string name, int count, A... args) {
        auto &fn = functions[name];
        if (!fn) {
            CUmodule mod = main;
            if (name == "high") {
                name = "compose";
                mod = high;
            }
            ok(fn_cuModuleGetFunction(&fn, mod, name.c_str()));
        }
        void *params[] = {&args...};
        ok(fn_cuLaunchKernel(fn, (count + 255) / 256, 1, 1, 256, 1, 1, 0, stream, params, nullptr));
    }

    struct Image {
        Ptr ptr;
        int n, w, h, c;
    };

    Image conv(const string &name, Image in, int stride, float slope, int residual = 0, Ptr target = 0) {
        auto &l = layers.at(name);
        int w = in.w / stride, h = in.h / stride;
        if (stride == -2) {
            w = in.w * 2;
            h = in.h * 2;
        }
        check(l.ci == in.c || (l.ci == 28 && in.c == 32), "channels " + name);
        if (!target) {
            target = scratch[0];
            if (target == in.ptr) {
                target = scratch[1];
            }
        }
        int count = in.n * w * h * l.co;
        check(count <= capacity, "scratch " + name);
        run("conv", count / 4, in.ptr, l.weights, l.bias, target, in.n, in.w, in.h, w, h, l.ci, in.c,
            l.co, l.k, stride, residual, slope);
        return {target, in.n, w, h, l.co};
    }

    int capacity = 0;
    Ptr raw = 0, image = 0, enc = 0, feat = 0, prev[4] = {}, field = 0, mask = 0, uv = 0, alpha = 0;
    Ptr low[3] = {}, out[4] = {};

    void reserve() {
        int m = p.grid.w * p.grid.h, n = p.w * p.h;
        capacity = 32 * m;
        if (!p.sr.empty()) {
            capacity = (std::max)(capacity, n * p.srInfo.at("channels").get<int>());
            capacity = (std::max)(capacity, n * 12);
        }
        for (auto &v : scratch) {
            v = alloc(2 * capacity);
        }
        raw = alloc(8 * n);
        image = alloc(16 * m);
        enc = alloc(16 * m);
        feat = alloc(64 * m);
        field = alloc(16 * m);
        mask = alloc(4 * m);
        for (int i = 0; i < 4; ++i) {
            int s = 8 >> i;
            prev[i] = alloc(32 * (m / (s * s)));
        }
        if (p.factor == 4) {
            uv = alloc(32 * m);
            alpha = alloc(8 * m);
        }
        if (high) {
            slots[0] = alloc(16 * n);
            slots[1] = alloc(16 * n);
            out[0] = alloc(16 * n);
        } else {
            for (int i = 0; i < p.factor - 1; ++i) {
                low[i] = alloc(4 * n);
                out[i] = low[i];
            }
            if (p.scale == 2) {
                for (int i = 0; i < p.factor; ++i) {
                    out[i] = alloc(16 * n);
                }
            }
        }
    }

    void flow() {
        int w = p.grid.w, h = p.grid.h;
        run("reduce", 2 * w * h, raw, image);
        auto x = conv("encode.cnn0", {image, 2, w, h, 4}, 2, .2f);
        x = conv("encode.cnn1", x, 1, .2f);
        x = conv("encode.cnn2", x, 1, .2f);
        conv("encode.cnn3", x, -2, 0, 0, enc);
        Ptr inputs[4] = {image, image, image, image};
        for (int i = 0; i < 4; ++i) {
            int s = 8 >> i, c = 32;
            if (i == 0) {
                c = 16;
            }
            run("f" + to_string(s), w * h / (s * s), image, enc, time, inputs[0], inputs[1], inputs[2], feat);
            string key = "block" + to_string(i) + ".";
            x = conv(key + "conv0.0", {feat, 1, w / s, h / s, c}, 2, .2f);
            x = conv(key + "conv0.1", x, 2, .2f);
            for (int j = 0; j < 8; ++j) {
                x = conv(key + "res." + to_string(j), x, 1, .2f, 1);
            }
            conv(key + "lastconv", x, -2, 0, 0, prev[i]);
            inputs[i] = prev[i];
        }
        run("motion", w * h, prev[0], prev[1], prev[2], prev[3], field, mask);
    }

    void upscale(Ptr src, Ptr dst) {
        int n = p.w * p.h;
        run("sr_input", n, src, scratch[0]);
        auto x = conv("head", {scratch[0], 1, p.w, p.h, 4}, 1, .1f);
        for (int j = 0; j < p.srInfo.at("residual_layers").get<int>(); ++j) {
            x = conv("layers." + to_string(j), x, 1, .1f);
        }
        x = conv("tail", x, 1, 0);
        run("sr_output", 4 * n, src, x.ptr, dst);
    }

    void interpolate() {
        int n = p.w * p.h, m = p.grid.w * p.grid.h;
        if (p.factor == 2) {
            run("compose", n, raw, field, mask, low[0]);
        } else if (p.factor == 4) {
            if (p.kernel == "Swift") {
                run("quarter_flow", m, field, mask, uv, alpha);
            } else if (p.kernel == "Quarter") {
                run("phase_input", 2 * m, raw, field, mask, feat);
                auto x = conv("side0", {feat, 2, p.grid.w, p.grid.h, 16}, 1, .2f);
                x = conv("side1", x, 1, .2f);
                x = conv("side2", x, 1, 0);
                run("phase_motion", 2 * m, feat, x.ptr, uv, alpha);
            } else if (p.kernel == "Needle") {
                run("fused", 2 * m, raw, field, mask, side[0], side[1], side[2], side[3], uv, alpha);
            } else if (p.kernel == "Split") {
                run("fused", 2 * m, raw, field, mask, side[0], side[1], side[2], side[3], uv, alpha);
            }
            run("compose", n, raw, uv, alpha, low[0]);
            run("compose", n, raw, field, mask, low[1]);
            run("compose", n, raw, uv + 16 * m, alpha + 4 * m, low[2]);
        }
        if (p.scale == 2) {
            for (int i = 0; i < p.factor - 1; ++i) {
                upscale(low[i], out[i]);
            }
            upscale(raw + 4 * n, out[p.factor - 1]);
        }
    }

    void capture(CUgraphExec &exec, bool cold) {
        int n = p.w * p.h;
        CUgraph graph = nullptr;
        ok(fn_cuStreamBeginCapture(stream, CU_STREAM_CAPTURE_MODE_THREAD_LOCAL));
        try {
            if (high) {
                if (cold) {
                    upscale(raw, slots[slot]);
                }
                upscale(raw + 4 * n, slots[1 - slot]);
                flow();
                run("high", 4 * n, slots[slot], field, mask, out[0], slots[1 - slot]);
            } else {
                flow();
                interpolate();
            }
        } catch (...) {
            fn_cuStreamEndCapture(stream, &graph);
            if (graph) {
                fn_cuGraphDestroy(graph);
            }
            throw;
        }
        ok(fn_cuStreamEndCapture(stream, &graph));
        auto status = fn_cuGraphInstantiateWithFlags(&exec, graph, 0);
        fn_cuGraphDestroy(graph);
        ok(status);
    }

    void pair(int left, bool reset, const string &bytes, string &result) {
        int n = p.w * p.h;
        // 捕获的指针不可换槽。冷启动图重算两个端点，连续图只算右端。
        bool cold = high && (reset || left != last);
        auto &exec = replay[slot][cold];
        if (!exec) {
            capture(exec, cold);
        }
        ok(fn_cuMemcpyHtoD(raw, bytes.data(), bytes.size()));
        ok(fn_cuGraphLaunch(exec, stream));
        if (high) {
            slot = 1 - slot;
            out[1] = slots[slot];
            last = left + 1;
        }
        ok(fn_cuStreamSynchronize(stream));
        int size = n * 4 * p.scale * p.scale;
        for (size_t j = 0; j < result.size() / size; ++j) {
            ok(fn_cuMemcpyDtoH(result.data() + j * size, out[j], size));
        }
    }
};
#endif

Json header() {
    char line[4096];
    check(bool(std::cin.getline(line, sizeof(line))), "invalid host header");
    return Json::parse(line);
}
} // namespace

int chihayaCudaHost() {
    try {
        check(_setmode(_fileno(stdin), _O_BINARY) >= 0 && _setmode(_fileno(stdout), _O_BINARY) >= 0, "pipes");
        auto q = header();
        auto p = prepare(q);
        if (q.value("inspect", false)) {
            std::cout << p.key.dump() << std::endl;
            return 0;
        }
#if defined(CHI_CUDA12)
        Session s(p);
        const auto &device = q.at("device");
        check(device.is_number_integer() && device >= 0 && device < INT_MAX, "CUDA ordinal");
        s.init(device.get<int>());
        s.reserve();
        int count = p.factor - 1;
        if (p.scale == 2) {
            count = p.factor;
        }
        int bytes = 4 * p.w * p.h;
        string input(2 * bytes, '\0'), output(count * bytes * p.scale * p.scale, '\0');
        p.key["output_bytes"] = output.size();
        std::cout << p.key.dump() << std::endl;
        while (std::cin.peek() != EOF) {
            auto pair = header();
            if (pair.value("cut", false)) {
                s.last = -1;
                continue;
            }
            const auto &left = pair.at("left");
            check(left.is_number_integer() && left >= 0 && left < INT_MAX, "frame index");
            check(bool(std::cin.read(input.data(), input.size())), "truncated RGBA8 pair");
            s.pair(left.get<int>(), pair.at("reset").get<bool>(), input, output);
            std::cout.write(output.data(), output.size()).flush();
            check(bool(std::cout), "output pipe");
        }
        return 0;
#else
        throw std::runtime_error("CUDA 12 SDK unavailable at build time");
#endif
    } catch (const std::exception &e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
} // namespace chihaya
#endif
