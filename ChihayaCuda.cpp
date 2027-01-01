#include "pch.h"
#include "ChihayaScaling.h"
#include "ChihayaCudaInterop.h"

#if defined(_WIN32) && defined(CHI_PREVIEW_BUILD)
#include <fstream>
#include <iostream>
#include <map>
#include <chrono>
#include <cmath>
#include <fcntl.h>
#include <io.h>
#if defined(CHI_CUDA12)
#include <d3d11.h>
#include <dxgi.h>
#include <cuda.h>
#include <cudaD3D11.h>
#include <nvrtc.h>
#include <DirectXPackedVector.h>
#include <wrl/client.h>
#if defined(CHI_CUDNN9)
#include <cudnn.h>
static_assert(CUDNN_VERSION == 90701, "Chihaya CUDA requires cuDNN 9.7.1 headers");
#endif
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
    int convolution = 0, srFusion = 0;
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

void extraSr(Plan &p, const fs::path &root) {
    string name, infoHash, weightHash;
    if (p.model == "Chihaya-sq") {
        name = "sq";
        infoHash = "15A057965118D661F1D2611962D5BEA84B40DB3C629FA6039324636BABEAC89B";
        weightHash = "c94b66dca839f0a0b23a407bdc10e751f336b21569042ba7ab58f296715cce0e";
    } else if (p.model == "Chihaya-lemoe") {
        name = "lemoe";
        infoHash = "AB2C58D036421DC0DCBEDAD13BEB1F82FAB4F26410CDE62FC26DC4FB90E6AA14";
        weightHash = "681e33bc0e7fe8105be41c081b321340b0b05a746966285586cebce4678e4f64";
    } else if (p.model == "Chihaya-yaoxi") {
        name = "yaoxi";
        infoHash = "726B885D7380F3BA3BA62B3BA490C4338B0CC4897889A89CF09BB6AC1F6AD1E5";
        weightHash = "d88da6e54bf6a73952f30682e3d777b65cb1133a5e7ef5dfaf2c2621dc8872cb";
    } else if (p.model == "Chihaya-tsuki") {
        name = "tsuki";
        infoHash = "AF932FDC8AE0F9CD045F5B7EAC2E26616DF3FC79DB6674BF20D1A7950275ADBE";
        weightHash = "67cc368f0856c86e1b8128dd84427100d59f02b3c77b9777a4a95b095d5d2dbd";
    }
    check(!name.empty() && p.scale == 2, "extra8 pairing");
    auto dir = root / "extra8" / name;
    auto info = Json::parse(verified(dir / "sr2x.json", infoHash));
    check(info.at("standard") == 2147483647 && info.at("name") == p.model &&
          info.at("stage") == "extra8" && info.at("default_enabled") == false &&
          info.at("scale") == 2 && info.at("sha256") == weightHash, "extra8 ABI");
    p.sr = verified(dir / "sr2x.bin", weightHash);
    p.srInfo = std::move(info);
    p.key["sr_manifest"] = infoHash;
}

void stillsSr(Plan &p, const fs::path &root) {
    if (p.model == "Chihaya-tsuki") {
        check(p.scale == 2, "stills-only pairing");
        string infoHash = "D9BE04833491ED4756F1735BF435A7A440B955436D0E94253AAD01174D4A87B2";
        string weightHash = "9a1e93884c6956a07c5085ab7f2479d2feff44e418abfd2eeaf16b71f0521f77";
        auto dir = root / "stills-only-addition" / "tsuki";
        auto info = Json::parse(verified(dir / "sr2x.json", infoHash));
        check(info.at("standard") == 2147483647 && info.at("name") == p.model &&
              info.at("stage") == "stills-only-addition" && info.at("default_enabled") == false &&
              info.at("scale") == 2 && info.at("sha256") == weightHash, "stills-only ABI");
        p.sr = verified(dir / "sr2x.bin", weightHash);
        p.srInfo = std::move(info);
        p.key["sr_manifest"] = infoHash;
    } else {
        throw std::runtime_error("stills-only model");
    }
}

Plan prepare(const Json &q) {
    int standard = readImplementationStandard(q.at("standard"), -1);
    check(executionImplementationStandard(standard) == 2147483647, "Latest only");
    Plan p;
    p.model = q.at("model");
    auto convolution = q.value("convolution", Json(0));
    check(convolution.is_number_integer(), "convolution selection");
    p.convolution = convolution.get<int>();
    check(p.convolution == 0 || p.convolution == 1, "unsupported convolution selection");
#if !defined(CHI_CUDNN9) || !defined(CHI_CUDA12)
    check(p.convolution != 1, "requested cuDNN convolution 1 unsupported: matching CUDA/cuDNN SDK not enabled at build time");
#endif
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
             {"precision", "FP16"}, {"interop", false}, {"requested_convolution", p.convolution}};
    if (q.at("plus") == false) {
        p.key["plus"] = false;
        selectGraph(p, root);
    } else if (q.at("plus") == true) {
        p.key["plus"] = true;
        selectGraph(p, root);
    } else {
        throw std::runtime_error("plus");
    }
    string srWeights = q.value("sr_weights", string("base"));
    if (srWeights == "base") {
        p.key["sr_weights"] = "base";
    } else if (srWeights == "extra8") {
        p.key["requested_sr_weights"] = "extra8";
        if (p.scale == 2) {
            extraSr(p, root);
            p.key["sr_weights"] = "extra8";
        } else if (p.scale == 1) {
            p.key["sr_weights"] = "inactive";
        }
    } else if (srWeights == "stills-only-addition") {
        p.key["requested_sr_weights"] = "stills-only-addition";
        if (p.scale == 2) {
            stillsSr(p, root);
            p.key["sr_weights"] = "stills-only-addition";
        } else if (p.scale == 1) {
            p.key["sr_weights"] = "inactive";
        }
    } else {
        throw std::runtime_error("SR weights");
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
    auto fusion = q.value("sr_fusion", Json(0));
    check(fusion.is_number_integer(), "SR fusion selection");
    p.srFusion = fusion.get<int>();
    check(p.srFusion == 0 || p.srFusion == 1, "unsupported SR fusion selection");
    if (p.srFusion == 1) {
        check(p.model == "Chihaya-tsuki", "SR fusion requires Tsuki");
        check(q.at("plus") == false, "SR fusion requires ordinary mode");
        check(p.graph == "swift" && p.kernel == "Swift", "SR fusion requires exact Swift graph");
        check(p.factor == 4 && p.scale == 2, "SR fusion requires FG4 SR2");
        check(p.w == 1280 && p.h == 720, "SR fusion requires 1280x720 input");
        check(p.convolution == 1, "SR fusion requires cuDNN convolution 1");
        check(srWeights == "base", "SR fusion requires base weights");
        check(p.key.at("motion") == "6707D5EDD323395B301D1B9EFA32D19EFBB37157BE71A1207067DBFEE87BAACE",
            "SR fusion exact motion weights");
        check(p.key.at("sr") == "8BA96C6328196B3833A9F118D0A9FEABBC5C678B4968B73B234D2932715548D3",
            "SR fusion exact SR weights");
        check(p.key.at("kernel") == "DE16EA4AC2BE561764F4BC0DBB05E40F4F6F84004EA7E74343E470A65AA171C7",
            "SR fusion exact Swift kernel");
        p.key["sr_fusion"] = 1;
        p.key["sr_fusion_rounding_verified"] = false;
        p.key["sr_fusion_scope"] = "five SR 32x32 layers; HALF virtual conv/bias; FP32 compute";
    }
    return p;
}

#if defined(CHI_CUDA12)
using Ptr = CUdeviceptr;
using namespace DirectX::PackedVector;

// 每个线程算一个像素的四个输出通道。转置卷积只访问可整除的输入坐标。
constexpr char convolution[] = R"cu(
extern "C" __global__ void swap_bgra(const uchar4 *in, uchar4 *out, int n) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) {
        return;
    }
    uchar4 x = in[i];
    out[i] = make_uchar4(x.z, x.y, x.x, x.w);
}
extern "C" __global__ void conv_finish(half *out, const half *bias, const half *in,
    int count, int channels, int residual, float slope) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= count) {
        return;
    }
    half z = __hadd(out[i], bias[i % channels]);
    if (residual) {
        z = __hadd(z, in[i]);
    }
    if (slope && __half2float(z) < 0) {
        z = __float2half(__half2float(z) * slope);
    }
    out[i] = z;
}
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
    std::vector<HMODULE> dependencies;
    ~Library() {
        if (dll) {
            FreeLibrary(dll);
        }
        for (auto i = dependencies.rbegin(); i != dependencies.rend(); ++i) {
            FreeLibrary(*i);
        }
    }
    string loadDependency(const fs::path &path) {
        HMODULE module = LoadLibraryExW(path.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        DWORD error = GetLastError();
        check(module != nullptr, "cuDNN dependency " + path.string() + " Win32 " + to_string(error));
        try {
            dependencies.push_back(module);
        } catch (...) {
            FreeLibrary(module);
            throw;
        }
        wchar_t actual[32768];
        DWORD length = GetModuleFileNameW(module, actual, 32768);
        error = GetLastError();
        check(length > 0 && length < 32768, "cuDNN module path Win32 " + to_string(error));
        check(fs::equivalent(fs::path(actual), path), "cuDNN module path mismatch " + path.string());
        auto utf8 = fs::path(actual).u8string();
        return string(utf8.begin(), utf8.end());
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
    std::vector<HALF> packed;
    Ptr dnnWeights = 0;
};

#if defined(CHI_CUDNN9)
struct DnnPlan {
    cudnnTensorDescriptor_t input = nullptr, output = nullptr;
    cudnnFilterDescriptor_t filter = nullptr;
    cudnnConvolutionDescriptor_t convolution = nullptr;
    cudnnConvolutionFwdAlgo_t forward = CUDNN_CONVOLUTION_FWD_ALGO_IMPLICIT_GEMM;
    cudnnConvolutionBwdDataAlgo_t backward = CUDNN_CONVOLUTION_BWD_DATA_ALGO_0;
    bool transpose = false;
    size_t workspace = 0;
};

struct DnnFusionPlan {
    std::vector<cudnnBackendDescriptor_t> owned;
    cudnnBackendDescriptor_t execution = nullptr;
    std::map<std::pair<Ptr, Ptr>, cudnnBackendDescriptor_t> variants;
    size_t workspace = 0;
};
#endif

struct Session {
    Plan &p;
    Library driver, compiler;
    fs::path sdk;
    string arch;
    CUcontext ctx = nullptr;
    CUcontext previousCtx = nullptr;
    CUstream stream = nullptr;
    CUevent elapsedStart = nullptr, elapsedEnd = nullptr;
    CUevent inputEnd = nullptr, inferenceEnd = nullptr;
    CUevent flowStart = nullptr, flowEnd = nullptr;
    CUevent composeStart = nullptr, composeEnd = nullptr;
    CUevent srStart = nullptr, srEnd = nullptr;
    std::uint64_t completedPairs = 0;
    CUmodule main = nullptr, high = nullptr;
    CUgraphExec replay[2][2] = {};
    CUgraphExec endpointReplay[2] = {};
    int graphBuilds = 0;
    double graphBuildMs = 0;
    bool planning = false;
    bool graphRecording = false;
    bool dnnEnabled = false;
#if defined(CHI_CUDNN9)
    Library dnnLibrary;
    cudnnHandle_t dnn = nullptr;
    std::map<string, DnnPlan> dnnPlans;
    std::map<string, DnnFusionPlan> dnnFusionPlans;
    Ptr dnnWorkspace = 0;
    size_t dnnWorkspaceBytes = 0;
#define DNN(name) decltype(&name) fn_##name = nullptr
    DNN(cudnnGetVersion);
    DNN(cudnnCreate);
    DNN(cudnnDestroy);
    DNN(cudnnSetStream);
    DNN(cudnnCreateTensorDescriptor);
    DNN(cudnnSetTensor4dDescriptorEx);
    DNN(cudnnDestroyTensorDescriptor);
    DNN(cudnnCreateFilterDescriptor);
    DNN(cudnnSetFilter4dDescriptor);
    DNN(cudnnDestroyFilterDescriptor);
    DNN(cudnnCreateConvolutionDescriptor);
    DNN(cudnnSetConvolution2dDescriptor);
    DNN(cudnnSetConvolutionMathType);
    DNN(cudnnDestroyConvolutionDescriptor);
    DNN(cudnnGetConvolutionForwardAlgorithm_v7);
    DNN(cudnnGetConvolutionBackwardDataAlgorithm_v7);
    DNN(cudnnConvolutionForward);
    DNN(cudnnConvolutionBackwardData);
    DNN(cudnnBackendCreateDescriptor);
    DNN(cudnnBackendDestroyDescriptor);
    DNN(cudnnBackendSetAttribute);
    DNN(cudnnBackendGetAttribute);
    DNN(cudnnBackendFinalize);
    DNN(cudnnBackendExecute);
#undef DNN
#endif
    std::map<string, CUfunction> functions;
    std::map<string, Layer> layers;
    Ptr time = 0, slots[2] = {}, side[4] = {}, scratch[2] = {};
    int last = -1, slot = 0;
    Ptr transfer = 0;
    std::array<char, 8> adapterLuid = {};
    struct ImportedImage {
        CUgraphicsResource graphics = nullptr;
        ID3D11Texture2D *texture = nullptr;
        CUexternalMemory memory = nullptr;
        Ptr pointer = 0;
        ChihayaCudaImage description;
    };
    std::map<void *, ImportedImage> images;
    struct ImportedSemaphore {
        CUexternalSemaphore semaphore = nullptr;
        int kind = 0;
    };
    std::map<void *, ImportedSemaphore> semaphores;
    explicit Session(Plan &plan) : p(plan) {}
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

#define DRIVER(name) decltype(&name) fn_##name = nullptr
    DRIVER(cuInit);
    DRIVER(cuDeviceGet);
    DRIVER(cuDeviceGetAttribute);
    DRIVER(cuDeviceGetUuid);
    DRIVER(cuDeviceGetCount);
    DRIVER(cuDeviceGetLuid);
    DRIVER(cuDriverGetVersion);
    DRIVER(cuCtxCreate);
    DRIVER(cuCtxDestroy);
    DRIVER(cuCtxGetCurrent);
    DRIVER(cuCtxSetCurrent);
    DRIVER(cuStreamCreate);
    DRIVER(cuStreamSynchronize);
    DRIVER(cuStreamDestroy);
    DRIVER(cuEventCreate);
    DRIVER(cuEventRecord);
    DRIVER(cuEventRecordWithFlags);
    DRIVER(cuEventElapsedTime);
    DRIVER(cuModuleLoadData);
    DRIVER(cuModuleGetFunction);
    DRIVER(cuMemAlloc);
    DRIVER(cuMemcpyHtoD);
    DRIVER(cuMemcpyDtoH);
    DRIVER(cuMemcpy2DAsync);
    DRIVER(cuMemFree);
    DRIVER(cuGraphicsD3D11RegisterResource);
    DRIVER(cuGraphicsUnregisterResource);
    DRIVER(cuGraphicsMapResources);
    DRIVER(cuGraphicsUnmapResources);
    DRIVER(cuGraphicsSubResourceGetMappedArray);
    DRIVER(cuImportExternalMemory);
    DRIVER(cuExternalMemoryGetMappedBuffer);
    DRIVER(cuDestroyExternalMemory);
    DRIVER(cuImportExternalSemaphore);
    DRIVER(cuWaitExternalSemaphoresAsync);
    DRIVER(cuSignalExternalSemaphoresAsync);
    DRIVER(cuDestroyExternalSemaphore);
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
            CUcontext old = nullptr;
            fn_cuCtxGetCurrent(&old);
            fn_cuCtxSetCurrent(ctx);
            if (stream) {
                fn_cuStreamSynchronize(stream);
                for (auto &[key, image] : images) {
                    if (image.graphics) {
                        fn_cuGraphicsUnregisterResource(image.graphics);
                    }
                    if (image.texture) {
                        image.texture->Release();
                    }
                    if (image.pointer) {
                        fn_cuMemFree(image.pointer);
                    }
                    if (image.memory) {
                        fn_cuDestroyExternalMemory(image.memory);
                    }
                }
                for (auto &[key, semaphore] : semaphores) {
                    fn_cuDestroyExternalSemaphore(semaphore.semaphore);
                }
                for (auto &row : replay) {
                    for (auto exec : row) {
                        if (exec) {
                            fn_cuGraphExecDestroy(exec);
                        }
                    }
                }
                for (auto exec : endpointReplay) {
                    if (exec) {
                        fn_cuGraphExecDestroy(exec);
                    }
                }
#if defined(CHI_CUDNN9)
                for (auto &[name, plan] : dnnFusionPlans) {
                    for (auto it = plan.owned.rbegin(); it != plan.owned.rend(); ++it) {
                        fn_cudnnBackendDestroyDescriptor(*it);
                    }
                }
                for (auto &[name, plan] : dnnPlans) {
                    if (plan.input) {
                        fn_cudnnDestroyTensorDescriptor(plan.input);
                    }
                    if (plan.output) {
                        fn_cudnnDestroyTensorDescriptor(plan.output);
                    }
                    if (plan.filter) {
                        fn_cudnnDestroyFilterDescriptor(plan.filter);
                    }
                    if (plan.convolution) {
                        fn_cudnnDestroyConvolutionDescriptor(plan.convolution);
                    }
                }
                if (dnn) {
                    fn_cudnnDestroy(dnn);
                }
#endif
                fn_cuStreamDestroy(stream);
            }
            // 离线宿主独占上下文，销毁时一并释放模块和所有设备内存。
            fn_cuCtxDestroy(ctx);
            if (old != ctx) {
                fn_cuCtxSetCurrent(old);
            }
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

#if defined(CHI_CUDNN9)
    void dnnOk(cudnnStatus_t status) {
        check(status == CUDNN_STATUS_SUCCESS, "cuDNN " + to_string(int(status)));
    }

    void initDnn() {
        wchar_t exe[32768];
        DWORD length = GetModuleFileNameW(nullptr, exe, 32768);
        check(length > 0 && length < 32768, "cuDNN executable path");
        auto directory = fs::path(exe).parent_path() / "ChihayaCUDA" / "cudnn";
        if (!fs::exists(directory / "cudnn64_9.dll")) {
            throw std::runtime_error("isolated cuDNN 9 runtime not installed");
        }
        // cuDNN入口库会按裸文件名延迟加载子库，先绝对路径持有整组依赖。
        p.key["cudnn_modules"] = Json::array();
        p.key["cudnn_modules"].push_back(dnnLibrary.loadDependency(directory / "cudart64_12.dll"));
        p.key["cudnn_modules"].push_back(dnnLibrary.loadDependency(directory / "cublasLt64_12.dll"));
        p.key["cudnn_modules"].push_back(dnnLibrary.loadDependency(directory / "cublas64_12.dll"));
        p.key["cudnn_modules"].push_back(dnnLibrary.loadDependency(directory / "nvrtc-builtins64_128.dll"));
        p.key["cudnn_modules"].push_back(dnnLibrary.loadDependency(directory / "nvrtc64_120_0.dll"));
        p.key["cudnn_modules"].push_back(dnnLibrary.loadDependency(directory / "cudnn_graph64_9.dll"));
        p.key["cudnn_modules"].push_back(dnnLibrary.loadDependency(directory / "cudnn_ops64_9.dll"));
        p.key["cudnn_modules"].push_back(dnnLibrary.loadDependency(directory / "cudnn_cnn64_9.dll"));
        p.key["cudnn_modules"].push_back(dnnLibrary.loadDependency(directory / "cudnn_adv64_9.dll"));
        p.key["cudnn_modules"].push_back(dnnLibrary.loadDependency(directory / "cudnn_heuristic64_9.dll"));
        p.key["cudnn_modules"].push_back(dnnLibrary.loadDependency(directory / "cudnn_engines_precompiled64_9.dll"));
        p.key["cudnn_modules"].push_back(dnnLibrary.loadDependency(directory / "cudnn_engines_runtime_compiled64_9.dll"));
        dnnLibrary.dll = LoadLibraryExW((directory / "cudnn64_9.dll").c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        DWORD loadError = GetLastError();
        check(dnnLibrary.dll != nullptr, "cuDNN 9 entry library Win32 " + to_string(loadError));
#define LOAD_DNN(name) fn_##name = reinterpret_cast<decltype(&name)>(dnnLibrary.get(#name))
        LOAD_DNN(cudnnGetVersion);
        LOAD_DNN(cudnnCreate);
        LOAD_DNN(cudnnDestroy);
        LOAD_DNN(cudnnSetStream);
        LOAD_DNN(cudnnCreateTensorDescriptor);
        LOAD_DNN(cudnnSetTensor4dDescriptorEx);
        LOAD_DNN(cudnnDestroyTensorDescriptor);
        LOAD_DNN(cudnnCreateFilterDescriptor);
        LOAD_DNN(cudnnSetFilter4dDescriptor);
        LOAD_DNN(cudnnDestroyFilterDescriptor);
        LOAD_DNN(cudnnCreateConvolutionDescriptor);
        LOAD_DNN(cudnnSetConvolution2dDescriptor);
        LOAD_DNN(cudnnSetConvolutionMathType);
        LOAD_DNN(cudnnDestroyConvolutionDescriptor);
        LOAD_DNN(cudnnGetConvolutionForwardAlgorithm_v7);
        LOAD_DNN(cudnnGetConvolutionBackwardDataAlgorithm_v7);
        LOAD_DNN(cudnnConvolutionForward);
        LOAD_DNN(cudnnConvolutionBackwardData);
        if (p.srFusion == 1) {
            LOAD_DNN(cudnnBackendCreateDescriptor);
            LOAD_DNN(cudnnBackendDestroyDescriptor);
            LOAD_DNN(cudnnBackendSetAttribute);
            LOAD_DNN(cudnnBackendGetAttribute);
            LOAD_DNN(cudnnBackendFinalize);
            LOAD_DNN(cudnnBackendExecute);
        }
#undef LOAD_DNN
        auto version = fn_cudnnGetVersion();
        check(CUDNN_VERSION == 90701 && version == CUDNN_VERSION, "cuDNN header/runtime must both be 9.7.1");
        dnnOk(fn_cudnnCreate(&dnn));
        dnnOk(fn_cudnnSetStream(dnn, stream));
        dnnEnabled = true;
        p.key["convolution_backend"] = "cuDNN-NHWC-FP16";
        p.key["convolution_fallback_reason"] = nullptr;
        p.key["cudnn_runtime_version"] = version;
        p.key["cudnn_header_version"] = CUDNN_VERSION;
        p.key["tensor_core_execution_verified"] = false;
    }
#endif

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
            if (dnnEnabled) {
                layers[name].packed = std::move(v);
            }
        }
    }

    void init(int ordinal, const ChihayaCudaConfig *interop = nullptr) {
        if (p.srFusion == 1) {
            if (interop) {
                check(interop->srFusion == 1, "SR fusion interop selection mismatch");
                check(interop->renderer == "dx11-enhanced", "SR fusion interop requires DX11 Enhanced");
                check(interop->backend == "cuda", "SR fusion interop requires CUDA");
            }
        }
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
        LOAD(cuDeviceGetCount);
        LOAD(cuDeviceGetLuid);
        LOAD(cuDriverGetVersion);
        LOAD(cuCtxCreate);
        LOAD(cuCtxDestroy);
        LOAD(cuCtxGetCurrent);
        LOAD(cuCtxSetCurrent);
        LOAD(cuStreamCreate);
        LOAD(cuStreamSynchronize);
        LOAD(cuStreamDestroy);
        LOAD(cuEventCreate);
        LOAD(cuEventRecord);
        LOAD(cuEventRecordWithFlags);
        LOAD(cuEventElapsedTime);
        LOAD(cuModuleLoadData);
        LOAD(cuModuleGetFunction);
        LOAD(cuMemAlloc);
        LOAD(cuMemcpyHtoD);
        LOAD(cuMemcpyDtoH);
        LOAD(cuMemcpy2DAsync);
        LOAD(cuMemFree);
        LOAD(cuGraphicsD3D11RegisterResource);
        LOAD(cuGraphicsUnregisterResource);
        LOAD(cuGraphicsMapResources);
        LOAD(cuGraphicsUnmapResources);
        LOAD(cuGraphicsSubResourceGetMappedArray);
        LOAD(cuImportExternalMemory);
        LOAD(cuExternalMemoryGetMappedBuffer);
        LOAD(cuDestroyExternalMemory);
        LOAD(cuImportExternalSemaphore);
        LOAD(cuWaitExternalSemaphoresAsync);
        LOAD(cuSignalExternalSemaphoresAsync);
        LOAD(cuDestroyExternalSemaphore);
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
        if (interop) {
            adapterLuid = interop->adapterLuid;
            check(interop->adapterNodeMask != 0, "renderer adapter identity missing");
            int count = 0;
            ok(fn_cuDeviceGetCount(&count));
            bool found = false;
            for (int i = 0; i < count; ++i) {
                CUdevice candidate;
                char luid[8] = {};
                unsigned int mask = 0;
                ok(fn_cuDeviceGet(&candidate, i));
                if (fn_cuDeviceGetLuid(luid, &mask, candidate) == CUDA_SUCCESS) {
                    if (memcmp(luid, interop->adapterLuid.data(), 8) == 0 &&
                        (mask & interop->adapterNodeMask) != 0) {
                        dev = candidate;
                        found = true;
                        break;
                    }
                }
            }
            check(found, "CUDA and renderer must use the same adapter");
        } else {
            ok(fn_cuDeviceGet(&dev, ordinal));
        }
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
        ok(fn_cuCtxGetCurrent(&previousCtx));
        ok(fn_cuCtxCreate(&ctx, 0, dev));
        ok(fn_cuStreamCreate(&stream, CU_STREAM_DEFAULT));
        p.key["convolution_backend"] = "scalar-fp32-fma";
        p.key["convolution_fallback_reason"] = "scalar convolution explicitly selected";
        if (p.convolution == 1) {
            p.key["convolution_fallback_reason"] = "cuDNN SDK not enabled at build time";
        }
#if defined(CHI_CUDNN9)
        if (p.convolution == 1) {
            try {
                initDnn();
            } catch (const std::exception &e) {
                throw std::runtime_error("requested cuDNN convolution 1 unavailable: " + string(e.what()));
            }
        }
#endif
        if (p.convolution == 1) {
            check(dnnEnabled, "requested cuDNN convolution 1 unavailable; scalar fallback is not allowed");
        }
        if (interop) {
            ok(fn_cuEventCreate(&elapsedStart, CU_EVENT_DEFAULT));
            ok(fn_cuEventCreate(&elapsedEnd, CU_EVENT_DEFAULT));
            ok(fn_cuEventCreate(&inputEnd, CU_EVENT_DEFAULT));
            ok(fn_cuEventCreate(&inferenceEnd, CU_EVENT_DEFAULT));
            ok(fn_cuEventCreate(&flowStart, CU_EVENT_DEFAULT));
            ok(fn_cuEventCreate(&flowEnd, CU_EVENT_DEFAULT));
            ok(fn_cuEventCreate(&composeStart, CU_EVENT_DEFAULT));
            ok(fn_cuEventCreate(&composeEnd, CU_EVENT_DEFAULT));
            ok(fn_cuEventCreate(&srStart, CU_EVENT_DEFAULT));
            ok(fn_cuEventCreate(&srEnd, CU_EVENT_DEFAULT));
        }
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
                        string name = "side" + to_string(j / 2);
                        layers[name] = {ci, co, k, alloc(bytes, v.data()),
                                        ptr + list[j + 1].at("offset").get<size_t>()};
                        if (dnnEnabled) {
                            layers[name].packed = std::move(v);
                        }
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
        if (planning) {
            return;
        }
        void *params[] = {&args...};
        ok(fn_cuLaunchKernel(fn, (count + 255) / 256, 1, 1, 256, 1, 1, 0, stream, params, nullptr));
    }

    struct Image {
        Ptr ptr;
        int n, w, h, c;
    };

#if defined(CHI_CUDNN9)
    void planDnn(const string &name, Image in, int ow, int oh, int stride) {
        if (dnnPlans.contains(name)) {
            return;
        }
        auto &layer = layers.at(name);
        auto &plan = dnnPlans[name];
        plan.transpose = stride == -2;
        dnnOk(fn_cudnnCreateTensorDescriptor(&plan.input));
        dnnOk(fn_cudnnCreateTensorDescriptor(&plan.output));
        dnnOk(fn_cudnnCreateFilterDescriptor(&plan.filter));
        dnnOk(fn_cudnnCreateConvolutionDescriptor(&plan.convolution));
        dnnOk(fn_cudnnSetTensor4dDescriptorEx(plan.input, CUDNN_DATA_HALF, in.n, in.c, in.h, in.w,
            in.h * in.w * in.c, 1, in.w * in.c, in.c));
        dnnOk(fn_cudnnSetTensor4dDescriptorEx(plan.output, CUDNN_DATA_HALF, in.n, layer.co, oh, ow,
            oh * ow * layer.co, 1, ow * layer.co, layer.co));
        int filterK = layer.co, filterC = in.c, step = stride, pad = layer.k / 2;
        if (plan.transpose) {
            filterK = in.c;
            filterC = layer.co;
            step = 2;
            pad = 1;
        }
        dnnOk(fn_cudnnSetFilter4dDescriptor(plan.filter, CUDNN_DATA_HALF, CUDNN_TENSOR_NHWC,
            filterK, filterC, layer.k, layer.k));
        dnnOk(fn_cudnnSetConvolution2dDescriptor(plan.convolution, pad, pad, step, step, 1, 1,
            CUDNN_CROSS_CORRELATION, CUDNN_DATA_FLOAT));
        dnnOk(fn_cudnnSetConvolutionMathType(plan.convolution, CUDNN_TENSOR_OP_MATH_ALLOW_CONVERSION));
        std::vector<HALF> weights(size_t(layer.co) * in.c * layer.k * layer.k);
        for (int o = 0; o < layer.co; ++o) {
            for (int q = 0; q < layer.k * layer.k; ++q) {
                for (int c = 0; c < layer.ci; ++c) {
                    size_t source = ((o / 4 * layer.k * layer.k + q) * layer.ci + c / 4 * 4) * 4
                        + o % 4 * 4 + c % 4;
                    size_t target = (size_t(o) * layer.k * layer.k + q) * in.c + c;
                    if (plan.transpose) {
                        target = (size_t(c) * layer.k * layer.k + q) * layer.co + o;
                    }
                    weights[target] = layer.packed[source];
                }
            }
        }
        layer.dnnWeights = alloc(weights.size() * sizeof(HALF), weights.data());
        int found = 0;
        bool selected = false;
        if (plan.transpose) {
            cudnnConvolutionBwdDataAlgoPerf_t choices[8] = {};
            dnnOk(fn_cudnnGetConvolutionBackwardDataAlgorithm_v7(dnn, plan.filter, plan.input,
                plan.convolution, plan.output, 8, &found, choices));
            for (int i = 0; i < found; ++i) {
                if (choices[i].status != CUDNN_STATUS_SUCCESS || choices[i].memory > 128 * 1024 * 1024) {
                    continue;
                }
                plan.backward = choices[i].algo;
                plan.workspace = choices[i].memory;
                dnnOk(fn_cudnnSetConvolutionMathType(plan.convolution, choices[i].mathType));
                selected = true;
                break;
            }
        } else {
            cudnnConvolutionFwdAlgoPerf_t choices[8] = {};
            dnnOk(fn_cudnnGetConvolutionForwardAlgorithm_v7(dnn, plan.input, plan.filter,
                plan.convolution, plan.output, 8, &found, choices));
            for (int i = 0; i < found; ++i) {
                if (choices[i].status != CUDNN_STATUS_SUCCESS || choices[i].memory > 128 * 1024 * 1024) {
                    continue;
                }
                plan.forward = choices[i].algo;
                plan.workspace = choices[i].memory;
                dnnOk(fn_cudnnSetConvolutionMathType(plan.convolution, choices[i].mathType));
                selected = true;
                break;
            }
        }
        check(selected, "cuDNN supported convolution algorithm " + name);
        dnnWorkspaceBytes = (std::max)(dnnWorkspaceBytes, plan.workspace);
    }

    void fusionOk(cudnnStatus_t status, const string &stage) {
        check(status == CUDNN_STATUS_SUCCESS,
            "SR fusion unsupported at " + stage + ": cuDNN " + to_string(int(status)));
    }

    cudnnBackendDescriptor_t fusionDescriptor(DnnFusionPlan &plan, cudnnBackendDescriptorType_t type) {
        cudnnBackendDescriptor_t descriptor = nullptr;
        fusionOk(fn_cudnnBackendCreateDescriptor(type, &descriptor), "create descriptor");
        plan.owned.push_back(descriptor);
        return descriptor;
    }

    void fusionSet(cudnnBackendDescriptor_t descriptor, cudnnBackendAttributeName_t attribute,
        cudnnBackendAttributeType_t type, int64_t count, const void *value) {
        fusionOk(fn_cudnnBackendSetAttribute(descriptor, attribute, type, count, value),
            "attribute " + to_string(int(attribute)));
    }

    void fusionGet(cudnnBackendDescriptor_t descriptor, cudnnBackendAttributeName_t attribute,
        cudnnBackendAttributeType_t type, int64_t count, int64_t &actual, void *value) {
        fusionOk(fn_cudnnBackendGetAttribute(descriptor, attribute, type, count, &actual, value),
            "query " + to_string(int(attribute)));
    }

    cudnnBackendDescriptor_t fusionTensor(DnnFusionPlan &plan, int64_t id,
        const std::array<int64_t, 4> &dimensions, const std::array<int64_t, 4> &strides, bool transient) {
        auto tensor = fusionDescriptor(plan, CUDNN_BACKEND_TENSOR_DESCRIPTOR);
        auto half = CUDNN_DATA_HALF;
        int64_t alignment = 16;
        fusionSet(tensor, CUDNN_ATTR_TENSOR_DATA_TYPE, CUDNN_TYPE_DATA_TYPE, 1, &half);
        fusionSet(tensor, CUDNN_ATTR_TENSOR_DIMENSIONS, CUDNN_TYPE_INT64, 4, dimensions.data());
        fusionSet(tensor, CUDNN_ATTR_TENSOR_STRIDES, CUDNN_TYPE_INT64, 4, strides.data());
        fusionSet(tensor, CUDNN_ATTR_TENSOR_UNIQUE_ID, CUDNN_TYPE_INT64, 1, &id);
        fusionSet(tensor, CUDNN_ATTR_TENSOR_BYTE_ALIGNMENT, CUDNN_TYPE_INT64, 1, &alignment);
        fusionSet(tensor, CUDNN_ATTR_TENSOR_IS_VIRTUAL, CUDNN_TYPE_BOOLEAN, 1, &transient);
        fusionOk(fn_cudnnBackendFinalize(tensor), "tensor " + to_string(id));
        return tensor;
    }

    void planFusion(const string &name, const Image &in) {
        if (dnnFusionPlans.contains(name)) {
            return;
        }
        auto &layer = layers.at(name);
        check(in.n == 1 && in.c == 32 && layer.ci == 32 && layer.co == 32 && layer.k == 3,
            "SR fusion exact 32x32 shape");
        auto &plan = dnnFusionPlans[name];
        std::array<int64_t, 4> dimensions{1, 32, in.h, in.w};
        std::array<int64_t, 4> strides{int64_t(in.h) * in.w * 32, 1, int64_t(in.w) * 32, 32};
        auto x = fusionTensor(plan, 1, dimensions, strides, false);
        auto w = fusionTensor(plan, 2, {32, 32, 3, 3}, {288, 1, 96, 32}, false);
        auto b = fusionTensor(plan, 3, {1, 32, 1, 1}, {32, 1, 32, 32}, false);
        auto c = fusionTensor(plan, 4, dimensions, strides, true);
        auto z = fusionTensor(plan, 5, dimensions, strides, true);
        auto y = fusionTensor(plan, 6, dimensions, strides, false);
        auto convolution = fusionDescriptor(plan, CUDNN_BACKEND_CONVOLUTION_DESCRIPTOR);
        auto fp32 = CUDNN_DATA_FLOAT;
        auto mode = CUDNN_CROSS_CORRELATION;
        int64_t spatial = 2, ones[2]{1, 1};
        fusionSet(convolution, CUDNN_ATTR_CONVOLUTION_COMP_TYPE, CUDNN_TYPE_DATA_TYPE, 1, &fp32);
        fusionSet(convolution, CUDNN_ATTR_CONVOLUTION_CONV_MODE, CUDNN_TYPE_CONVOLUTION_MODE, 1, &mode);
        fusionSet(convolution, CUDNN_ATTR_CONVOLUTION_SPATIAL_DIMS, CUDNN_TYPE_INT64, 1, &spatial);
        fusionSet(convolution, CUDNN_ATTR_CONVOLUTION_DILATIONS, CUDNN_TYPE_INT64, 2, ones);
        fusionSet(convolution, CUDNN_ATTR_CONVOLUTION_FILTER_STRIDES, CUDNN_TYPE_INT64, 2, ones);
        fusionSet(convolution, CUDNN_ATTR_CONVOLUTION_PRE_PADDINGS, CUDNN_TYPE_INT64, 2, ones);
        fusionSet(convolution, CUDNN_ATTR_CONVOLUTION_POST_PADDINGS, CUDNN_TYPE_INT64, 2, ones);
        fusionOk(fn_cudnnBackendFinalize(convolution), name + " convolution");
        auto conv = fusionDescriptor(plan, CUDNN_BACKEND_OPERATION_CONVOLUTION_FORWARD_DESCRIPTOR);
        float one = 1, zero = 0;
        double lowerClip = 0, slope = double(.1f);
        fusionSet(conv, CUDNN_ATTR_OPERATION_CONVOLUTION_FORWARD_CONV_DESC, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, &convolution);
        fusionSet(conv, CUDNN_ATTR_OPERATION_CONVOLUTION_FORWARD_X, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, &x);
        fusionSet(conv, CUDNN_ATTR_OPERATION_CONVOLUTION_FORWARD_W, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, &w);
        fusionSet(conv, CUDNN_ATTR_OPERATION_CONVOLUTION_FORWARD_Y, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, &c);
        fusionSet(conv, CUDNN_ATTR_OPERATION_CONVOLUTION_FORWARD_ALPHA, CUDNN_TYPE_FLOAT, 1, &one);
        fusionSet(conv, CUDNN_ATTR_OPERATION_CONVOLUTION_FORWARD_BETA, CUDNN_TYPE_FLOAT, 1, &zero);
        fusionOk(fn_cudnnBackendFinalize(conv), name + " convolution operation");
        auto addDescriptor = fusionDescriptor(plan, CUDNN_BACKEND_POINTWISE_DESCRIPTOR);
        auto addMode = CUDNN_POINTWISE_ADD;
        fusionSet(addDescriptor, CUDNN_ATTR_POINTWISE_MODE, CUDNN_TYPE_POINTWISE_MODE, 1, &addMode);
        fusionSet(addDescriptor, CUDNN_ATTR_POINTWISE_MATH_PREC, CUDNN_TYPE_DATA_TYPE, 1, &fp32);
        fusionOk(fn_cudnnBackendFinalize(addDescriptor), name + " bias descriptor");
        auto add = fusionDescriptor(plan, CUDNN_BACKEND_OPERATION_POINTWISE_DESCRIPTOR);
        fusionSet(add, CUDNN_ATTR_OPERATION_POINTWISE_PW_DESCRIPTOR, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, &addDescriptor);
        fusionSet(add, CUDNN_ATTR_OPERATION_POINTWISE_XDESC, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, &c);
        fusionSet(add, CUDNN_ATTR_OPERATION_POINTWISE_BDESC, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, &b);
        fusionSet(add, CUDNN_ATTR_OPERATION_POINTWISE_YDESC, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, &z);
        fusionSet(add, CUDNN_ATTR_OPERATION_POINTWISE_ALPHA1, CUDNN_TYPE_FLOAT, 1, &one);
        fusionSet(add, CUDNN_ATTR_OPERATION_POINTWISE_ALPHA2, CUDNN_TYPE_FLOAT, 1, &one);
        fusionOk(fn_cudnnBackendFinalize(add), name + " bias operation");
        auto activationDescriptor = fusionDescriptor(plan, CUDNN_BACKEND_POINTWISE_DESCRIPTOR);
        auto activationMode = CUDNN_POINTWISE_RELU_FWD;
        fusionSet(activationDescriptor, CUDNN_ATTR_POINTWISE_MODE, CUDNN_TYPE_POINTWISE_MODE, 1, &activationMode);
        fusionSet(activationDescriptor, CUDNN_ATTR_POINTWISE_MATH_PREC, CUDNN_TYPE_DATA_TYPE, 1, &fp32);
        fusionSet(activationDescriptor, CUDNN_ATTR_POINTWISE_RELU_LOWER_CLIP, CUDNN_TYPE_DOUBLE, 1, &lowerClip);
        fusionSet(activationDescriptor, CUDNN_ATTR_POINTWISE_RELU_LOWER_CLIP_SLOPE, CUDNN_TYPE_DOUBLE, 1, &slope);
        fusionOk(fn_cudnnBackendFinalize(activationDescriptor), name + " activation descriptor");
        auto activation = fusionDescriptor(plan, CUDNN_BACKEND_OPERATION_POINTWISE_DESCRIPTOR);
        fusionSet(activation, CUDNN_ATTR_OPERATION_POINTWISE_PW_DESCRIPTOR, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, &activationDescriptor);
        fusionSet(activation, CUDNN_ATTR_OPERATION_POINTWISE_XDESC, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, &z);
        fusionSet(activation, CUDNN_ATTR_OPERATION_POINTWISE_YDESC, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, &y);
        fusionSet(activation, CUDNN_ATTR_OPERATION_POINTWISE_ALPHA1, CUDNN_TYPE_FLOAT, 1, &one);
        fusionOk(fn_cudnnBackendFinalize(activation), name + " activation operation");
        auto graph = fusionDescriptor(plan, CUDNN_BACKEND_OPERATIONGRAPH_DESCRIPTOR);
        cudnnBackendDescriptor_t ops[]{conv, add, activation};
        fusionSet(graph, CUDNN_ATTR_OPERATIONGRAPH_HANDLE, CUDNN_TYPE_HANDLE, 1, &dnn);
        fusionSet(graph, CUDNN_ATTR_OPERATIONGRAPH_OPS, CUDNN_TYPE_BACKEND_DESCRIPTOR, 3, ops);
        fusionOk(fn_cudnnBackendFinalize(graph), name + " operation graph");
        auto heuristics = fusionDescriptor(plan, CUDNN_BACKEND_ENGINEHEUR_DESCRIPTOR);
        auto heuristicMode = CUDNN_HEUR_MODE_A;
        fusionSet(heuristics, CUDNN_ATTR_ENGINEHEUR_OPERATION_GRAPH, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, &graph);
        fusionSet(heuristics, CUDNN_ATTR_ENGINEHEUR_MODE, CUDNN_TYPE_HEUR_MODE, 1, &heuristicMode);
        fusionOk(fn_cudnnBackendFinalize(heuristics), name + " heuristics A");
        int64_t count = 0, actual = 0;
        fusionGet(heuristics, CUDNN_ATTR_ENGINEHEUR_RESULTS, CUDNN_TYPE_BACKEND_DESCRIPTOR, 0, count, nullptr);
        check(count > 0, "SR fusion unsupported: no heuristic A engine for " + name);
        count = (std::min)(count, int64_t(8));
        std::vector<cudnnBackendDescriptor_t> configurations;
        for (int64_t i = 0; i < count; ++i) {
            configurations.push_back(fusionDescriptor(plan, CUDNN_BACKEND_ENGINECFG_DESCRIPTOR));
        }
        fusionGet(heuristics, CUDNN_ATTR_ENGINEHEUR_RESULTS, CUDNN_TYPE_BACKEND_DESCRIPTOR,
            count, actual, configurations.data());
        count = (std::min)(count, actual);
        Json rejected = Json::array();
        cudnnBackendDescriptor_t selected = nullptr;
        for (int64_t i = 0; i < count; ++i) {
            auto execution = fusionDescriptor(plan, CUDNN_BACKEND_EXECUTION_PLAN_DESCRIPTOR);
            fusionSet(execution, CUDNN_ATTR_EXECUTION_PLAN_HANDLE, CUDNN_TYPE_HANDLE, 1, &dnn);
            fusionSet(execution, CUDNN_ATTR_EXECUTION_PLAN_ENGINE_CONFIG, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, &configurations[size_t(i)]);
            auto status = fn_cudnnBackendFinalize(execution);
            if (status != CUDNN_STATUS_SUCCESS) {
                rejected.push_back({{"heuristic_index", i}, {"status", int(status)}});
                continue;
            }
            int64_t workspace = 0;
            fusionGet(execution, CUDNN_ATTR_EXECUTION_PLAN_WORKSPACE_SIZE, CUDNN_TYPE_INT64, 1, actual, &workspace);
            if (workspace < 0 || workspace > 128 * 1024 * 1024) {
                rejected.push_back({{"heuristic_index", i}, {"workspace_bytes", workspace}});
                continue;
            }
            plan.execution = execution;
            plan.workspace = size_t(workspace);
            selected = configurations[size_t(i)];
            break;
        }
        check(selected != nullptr, "SR fusion unsupported engine plans " + name + ": " + rejected.dump());
        auto engine = fusionDescriptor(plan, CUDNN_BACKEND_ENGINE_DESCRIPTOR);
        fusionGet(selected, CUDNN_ATTR_ENGINECFG_ENGINE, CUDNN_TYPE_BACKEND_DESCRIPTOR, 1, actual, &engine);
        int64_t engineIndex = -1;
        fusionGet(engine, CUDNN_ATTR_ENGINE_GLOBAL_INDEX, CUDNN_TYPE_INT64, 1, actual, &engineIndex);
        Json notes = Json::array(), behaviors = Json::array(), knobs = Json::array();
        cudnnBackendNumericalNote_t numerical[32]{};
        fusionGet(engine, CUDNN_ATTR_ENGINE_NUMERICAL_NOTE, CUDNN_TYPE_NUMERICAL_NOTE, 32, actual, numerical);
        check(actual <= 32, "SR fusion numerical notes count");
        for (int64_t i = 0; i < actual; ++i) {
            notes.push_back(int(numerical[i]));
        }
        cudnnBackendBehaviorNote_t behavior[32]{};
        fusionGet(engine, CUDNN_ATTR_ENGINE_BEHAVIOR_NOTE, CUDNN_TYPE_BEHAVIOR_NOTE, 32, actual, behavior);
        check(actual <= 32, "SR fusion behavior notes count");
        for (int64_t i = 0; i < actual; ++i) {
            behaviors.push_back(int(behavior[i]));
        }
        fusionGet(selected, CUDNN_ATTR_ENGINECFG_KNOB_CHOICES, CUDNN_TYPE_BACKEND_DESCRIPTOR, 0, count, nullptr);
        check(count >= 0 && count <= 64, "SR fusion knob count");
        std::vector<cudnnBackendDescriptor_t> choices;
        for (int64_t i = 0; i < count; ++i) {
            choices.push_back(fusionDescriptor(plan, CUDNN_BACKEND_KNOB_CHOICE_DESCRIPTOR));
        }
        if (count) {
            fusionGet(selected, CUDNN_ATTR_ENGINECFG_KNOB_CHOICES, CUDNN_TYPE_BACKEND_DESCRIPTOR,
                count, actual, choices.data());
            check(actual == count, "SR fusion knob result count");
            for (auto choice : choices) {
                cudnnBackendKnobType_t type{};
                int64_t value = 0;
                fusionGet(choice, CUDNN_ATTR_KNOB_CHOICE_KNOB_TYPE, CUDNN_TYPE_KNOB_TYPE, 1, actual, &type);
                fusionGet(choice, CUDNN_ATTR_KNOB_CHOICE_KNOB_VALUE, CUDNN_TYPE_INT64, 1, actual, &value);
                knobs.push_back({{"type", int(type)}, {"value", value}});
            }
        }
        p.key["sr_fusion_plans"][name] = {{"engine_global_index", engineIndex}, {"workspace_bytes", plan.workspace},
            {"numerical_notes", notes}, {"behavior_notes", behaviors}, {"knobs", knobs},
            {"rejected_plans", rejected}, {"virtual_tensor_type", "HALF"}, {"compute_type", "FLOAT"},
            {"rounding_equivalence_verified", false}, {"single_kernel_verified", false}};
        dnnWorkspaceBytes = (std::max)(dnnWorkspaceBytes, plan.workspace);
    }

    void executeFusion(const string &name, Ptr input, Ptr output) {
        auto &plan = dnnFusionPlans.at(name);
        auto key = std::make_pair(input, output);
        auto found = plan.variants.find(key);
        if (found == plan.variants.end()) {
            check(!graphRecording, "SR fusion variant must be prepared outside CUDA capture");
            auto variant = fusionDescriptor(plan, CUDNN_BACKEND_VARIANT_PACK_DESCRIPTOR);
            int64_t ids[]{1, 2, 3, 6};
            auto &layer = layers.at(name);
            void *pointers[]{reinterpret_cast<void *>(input), reinterpret_cast<void *>(layer.dnnWeights),
                reinterpret_cast<void *>(layer.bias), reinterpret_cast<void *>(output)};
            void *workspace = reinterpret_cast<void *>(dnnWorkspace);
            fusionSet(variant, CUDNN_ATTR_VARIANT_PACK_UNIQUE_IDS, CUDNN_TYPE_INT64, 4, ids);
            fusionSet(variant, CUDNN_ATTR_VARIANT_PACK_DATA_POINTERS, CUDNN_TYPE_VOID_PTR, 4, pointers);
            fusionSet(variant, CUDNN_ATTR_VARIANT_PACK_WORKSPACE, CUDNN_TYPE_VOID_PTR, 1, &workspace);
            fusionOk(fn_cudnnBackendFinalize(variant), name + " variant pack");
            found = plan.variants.emplace(key, variant).first;
        }
        fusionOk(fn_cudnnBackendExecute(dnn, plan.execution, found->second), name + " execute");
    }

    void executeDnn(const string &name, Ptr input, Ptr output) {
        auto &plan = dnnPlans.at(name);
        auto &layer = layers.at(name);
        float alpha = 1, beta = 0;
        if (plan.transpose) {
            dnnOk(fn_cudnnConvolutionBackwardData(dnn, &alpha, plan.filter,
                reinterpret_cast<void *>(layer.dnnWeights), plan.input, reinterpret_cast<void *>(input),
                plan.convolution, plan.backward, reinterpret_cast<void *>(dnnWorkspace), plan.workspace,
                &beta, plan.output, reinterpret_cast<void *>(output)));
        } else {
            dnnOk(fn_cudnnConvolutionForward(dnn, &alpha, plan.input, reinterpret_cast<void *>(input),
                plan.filter, reinterpret_cast<void *>(layer.dnnWeights), plan.convolution, plan.forward,
                reinterpret_cast<void *>(dnnWorkspace), plan.workspace, &beta, plan.output,
                reinterpret_cast<void *>(output)));
        }
    }
#endif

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
#if defined(CHI_CUDNN9)
        if (dnnEnabled) {
            bool fused = false;
            if (p.srFusion == 1) {
                for (int i = 0; i < 5; ++i) {
                    if (name == "layers." + to_string(i)) {
                        fused = true;
                    }
                }
            }
            if (planning) {
                planDnn(name, in, w, h, stride);
                if (fused) {
                    check(stride == 1 && residual == 0 && slope == .1f, "SR fusion layer operation");
                    planFusion(name, in);
                }
            } else if (fused) {
                executeFusion(name, in.ptr, target);
            } else {
                executeDnn(name, in.ptr, target);
                run("conv_finish", count, target, l.bias, in.ptr, count, l.co, residual, slope);
            }
            return {target, in.n, w, h, l.co};
        }
#endif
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
        transfer = alloc(4 * n * p.scale * p.scale);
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
#if defined(CHI_CUDNN9)
        if (dnnEnabled) {
            planning = true;
            flow();
            if (high) {
                upscale(raw, slots[0]);
            } else {
                interpolate();
            }
            planning = false;
            if (p.srFusion == 1) {
                check(dnnFusionPlans.size() == 5, "SR fusion requires five complete backend plans");
            }
            if (dnnWorkspaceBytes) {
                dnnWorkspace = alloc(dnnWorkspaceBytes);
            }
            p.key["cudnn_workspace_bytes"] = dnnWorkspaceBytes;
            p.key["cudnn_convolution_plans"] = dnnPlans.size();
            // cuDNN 会延迟加载算法模块，必须在捕获外完成第一次执行。
            flow();
            if (high) {
                upscale(raw, slots[0]);
            } else {
                interpolate();
            }
            ok(fn_cuStreamSynchronize(stream));
            if (p.srFusion == 1) {
                p.key["sr_fusion_backend"] = "cuDNN backend Conv-Bias-LeakyReLU HALF-virtual";
                p.key["sr_fusion_fallback_reason"] = nullptr;
                p.key["sr_fusion_warmed_outside_capture"] = true;
            }
        }
#endif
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
        recordGraph(composeStart);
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
        recordGraph(composeEnd);
        if (p.scale == 2) {
            recordGraph(srStart);
            for (int i = 0; i < p.factor - 1; ++i) {
                upscale(low[i], out[i]);
            }
            upscale(raw + 4 * n, out[p.factor - 1]);
            recordGraph(srEnd);
        }
    }

    void record(CUevent event) {
        if (event) {
            ok(fn_cuEventRecord(event, stream));
        }
    }

    void recordGraph(CUevent event) {
        if (event && !planning && graphRecording) {
            ok(fn_cuEventRecordWithFlags(event, stream, CU_EVENT_RECORD_EXTERNAL));
        }
    }

    double gpuTime(CUevent start, CUevent end) {
        float value = 0;
        ok(fn_cuEventElapsedTime(&value, start, end));
        return value;
    }

    double hostTime() {
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void capture(CUgraphExec &exec, bool cold) {
        double begin = hostTime();
        int n = p.w * p.h;
        CUgraph graph = nullptr;
        ok(fn_cuStreamBeginCapture(stream, CU_STREAM_CAPTURE_MODE_THREAD_LOCAL));
        graphRecording = true;
        try {
            if (high) {
                recordGraph(srStart);
                if (cold) {
                    upscale(raw, slots[slot]);
                }
                upscale(raw + 4 * n, slots[1 - slot]);
                recordGraph(srEnd);
                recordGraph(flowStart);
                flow();
                recordGraph(flowEnd);
                recordGraph(composeStart);
                run("high", 4 * n, slots[slot], field, mask, out[0], slots[1 - slot]);
                recordGraph(composeEnd);
            } else {
                recordGraph(flowStart);
                flow();
                recordGraph(flowEnd);
                interpolate();
            }
        } catch (...) {
            graphRecording = false;
            fn_cuStreamEndCapture(stream, &graph);
            if (graph) {
                fn_cuGraphDestroy(graph);
            }
            throw;
        }
        graphRecording = false;
        ok(fn_cuStreamEndCapture(stream, &graph));
        auto status = fn_cuGraphInstantiateWithFlags(&exec, graph, 0);
        fn_cuGraphDestroy(graph);
        ok(status);
        ++graphBuilds;
        graphBuildMs += hostTime() - begin;
    }

    void endpoint(int left) {
        if (p.scale == 2) {
            auto &exec = endpointReplay[slot];
            if (!exec) {
                double begin = hostTime();
                CUgraph graph = nullptr;
                ok(fn_cuStreamBeginCapture(stream, CU_STREAM_CAPTURE_MODE_THREAD_LOCAL));
                graphRecording = true;
                try {
                    recordGraph(srStart);
                    Ptr target = out[p.factor - 1];
                    if (high) {
                        target = slots[slot];
                    }
                    upscale(raw + 4 * p.w * p.h, target);
                    recordGraph(srEnd);
                } catch (...) {
                    graphRecording = false;
                    fn_cuStreamEndCapture(stream, &graph);
                    if (graph) {
                        fn_cuGraphDestroy(graph);
                    }
                    throw;
                }
                graphRecording = false;
                ok(fn_cuStreamEndCapture(stream, &graph));
                auto status = fn_cuGraphInstantiateWithFlags(&exec, graph, 0);
                fn_cuGraphDestroy(graph);
                ok(status);
                ++graphBuilds;
                graphBuildMs += hostTime() - begin;
            }
            ok(fn_cuGraphLaunch(exec, stream));
            if (high) {
                out[p.factor - 1] = slots[slot];
            }
        }
        last = left + 1;
    }

    void enqueue(int left, bool reset) {
        // 捕获的指针不可换槽。冷启动图重算两个端点，连续图只算右端。
        bool cold = high && (reset || left != last);
        auto &exec = replay[slot][cold];
        if (!exec) {
            capture(exec, cold);
        }
        ok(fn_cuGraphLaunch(exec, stream));
        if (high) {
            slot = 1 - slot;
            out[1] = slots[slot];
            last = left + 1;
        }
    }

    void pair(int left, bool reset, const string &bytes, string &result) {
        int n = p.w * p.h;
        ok(fn_cuMemcpyHtoD(raw, bytes.data(), bytes.size()));
        enqueue(left, reset);
        ok(fn_cuStreamSynchronize(stream));
        int size = n * 4 * p.scale * p.scale;
        for (size_t j = 0; j < result.size() / size; ++j) {
            ok(fn_cuMemcpyDtoH(result.data() + j * size, out[j], size));
        }
    }

    void diagnostic(const fs::path &directory, int index, int left, bool reset,
                    const string &input, const string &output) {
        auto target = directory / ("pair-" + to_string(index));
        check(fs::create_directory(target), "diagnostic pair directory already exists");
        Json entries = Json::array();
        auto save = [&](const string &name, const string &bytes, const Json &shape,
                        const string &type, const string &layout, const string &stage) {
            std::ofstream file(target / (name + ".bin"), std::ios::binary);
            check(bool(file.write(bytes.data(), bytes.size())), "diagnostic write " + name);
            entries.push_back({{"name", name}, {"file", name + ".bin"}, {"shape", shape},
                {"dtype", type}, {"layout", layout}, {"stage", stage},
                {"bytes", bytes.size()}, {"sha256", sha256(bytes)}});
        };
        auto device = [&](const string &name, Ptr pointer, size_t bytes, const Json &shape,
                          const string &type, const string &layout, const string &stage) {
            string data(bytes, '\0');
            ok(fn_cuMemcpyDtoH(data.data(), pointer, bytes));
            save(name, data, shape, type, layout, stage);
        };
        int w = p.w, h = p.h, gw = p.grid.w, gh = p.grid.h;
        save("input", input, {2, h, w, 4}, "uint8", "NHWC RGBA", "source pair");
        device("flow", field, size_t(gw) * gh * 16, {gh, gw, 4}, "float32-le", "HWC",
            "motion output before compose");
        device("mask", mask, size_t(gw) * gh * 4, {gh, gw}, "float32-le", "HW",
            "motion output before compose");
        if (p.factor == 4) {
            device("quarter-flow", uv, size_t(gw) * gh * 32, {2, gh, gw, 4}, "float32-le",
                "NHWC", "quarter head output before compose");
            device("quarter-mask", alpha, size_t(gw) * gh * 8, {2, gh, gw}, "float32-le",
                "NHW", "quarter head output before compose");
        }
        if (high) {
            device("sr-left", slots[1 - slot], size_t(w) * h * 16, {2 * h, 2 * w, 4},
                "uint8", "HWC RGBA", "SR endpoint before compose; cached when continuous");
            device("sr-right", slots[slot], size_t(w) * h * 16, {2 * h, 2 * w, 4},
                "uint8", "HWC RGBA", "SR endpoint before compose");
        }
        int size = w * h * p.scale * p.scale * 4;
        for (size_t j = 0; j < output.size() / size; ++j) {
            save("phase-" + to_string(j), output.substr(j * size, size),
                {h * p.scale, w * p.scale, 4}, "uint8", "HWC RGBA", "final output slot");
        }
        Json metadata = {{"schema", 1}, {"offline_only", true}, {"dispatch", p.key},
            {"left", left}, {"reset", reset}, {"pair_index", index}, {"files", entries},
            {"phase_denominator", p.factor}, {"first_phase_numerator", 1},
            {"performance_measurement", false}};
        std::ofstream manifest(target / "manifest.json", std::ios::binary);
        string text = metadata.dump(2);
        check(bool(manifest.write(text.data(), text.size())), "diagnostic manifest write");
    }

    ImportedImage &importImage(const ChihayaCudaImage &image, int w, int h) {
        check(image.width == w && image.height == h, "interop image dimensions");
        void *key = image.handle;
        if (image.storage == 0) {
            key = image.texture;
        }
        check(key != nullptr, "interop image missing");
        auto [it, added] = images.try_emplace(key);
        auto &v = it->second;
        if (!added) {
            const auto &old = v.description;
            check(old.storage == image.storage && old.width == w && old.height == h &&
                  old.bgra == image.bgra && old.pitch == image.pitch && old.offset == image.offset &&
                  old.allocationBytes == image.allocationBytes && old.dedicated == image.dedicated,
                  "changed interop resource requires a new session");
            return v;
        }
        v.description = image;
        try {
            if (image.storage == 0) {
                D3D11_TEXTURE2D_DESC d = {};
                image.texture->GetDesc(&d);
                check(d.Width == unsigned(w) && d.Height == unsigned(h) && d.MipLevels == 1 &&
                      d.ArraySize == 1 && d.SampleDesc.Count == 1, "DX11 texture ABI");
                if (image.bgra) {
                    check(d.Format == DXGI_FORMAT_B8G8R8A8_UNORM, "DX11 BGRA8 required");
                } else {
                    check(d.Format == DXGI_FORMAT_R8G8B8A8_UNORM, "DX11 RGBA8 required");
                }
                Microsoft::WRL::ComPtr<ID3D11Device> device;
                Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
                Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
                image.texture->GetDevice(&device);
                check(SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)), "DX11 adapter");
                DXGI_ADAPTER_DESC desc = {};
                check(SUCCEEDED(adapter->GetDesc(&desc)) &&
                      memcmp(&desc.AdapterLuid, adapterLuid.data(), 8) == 0, "DX11 CUDA adapter mismatch");
                ok(fn_cuGraphicsD3D11RegisterResource(&v.graphics, image.texture, CU_GRAPHICS_REGISTER_FLAGS_NONE));
                image.texture->AddRef();
                v.texture = image.texture;
            } else if (image.storage == 1) {
                check(image.pitch >= std::uint64_t(w) * 4 && image.pitch <= SIZE_MAX &&
                      image.offset <= image.allocationBytes && image.allocationBytes <= SIZE_MAX &&
                      image.pitch <= (image.allocationBytes - image.offset) / std::uint64_t(h),
                      "external buffer pitch or allocation");
                CUDA_EXTERNAL_MEMORY_HANDLE_DESC d = {};
                d.type = CU_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32;
                d.handle.win32.handle = image.handle;
                d.size = image.allocationBytes;
                if (image.dedicated) {
                    d.flags = CUDA_EXTERNAL_MEMORY_DEDICATED;
                }
                ok(fn_cuImportExternalMemory(&v.memory, &d));
                CUDA_EXTERNAL_MEMORY_BUFFER_DESC b = {};
                b.size = image.allocationBytes;
                ok(fn_cuExternalMemoryGetMappedBuffer(&v.pointer, v.memory, &b));
            } else {
                throw std::runtime_error("interop image storage");
            }
        } catch (...) {
            if (v.memory) {
                fn_cuDestroyExternalMemory(v.memory);
            }
            images.erase(it);
            throw;
        }
        return v;
    }

    CUexternalSemaphore importSemaphore(const ChihayaCudaSemaphore &semaphore) {
        check(semaphore.handle != nullptr, "external semaphore missing");
        if (semaphore.kind == 2) {
            check(semaphore.value == 0, "binary semaphore value");
        }
        auto [it, added] = semaphores.try_emplace(semaphore.handle);
        auto &v = it->second;
        if (!added) {
            check(v.kind == semaphore.kind, "external semaphore type changed");
            return v.semaphore;
        }
        CUDA_EXTERNAL_SEMAPHORE_HANDLE_DESC d = {};
        if (semaphore.kind == 1) {
            d.type = CU_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE;
        } else if (semaphore.kind == 2) {
            check(semaphore.value == 0, "binary semaphore value");
            d.type = CU_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32;
        } else if (semaphore.kind == 3) {
            d.type = CU_EXTERNAL_SEMAPHORE_HANDLE_TYPE_TIMELINE_SEMAPHORE_WIN32;
        } else {
            semaphores.erase(it);
            throw std::runtime_error("external semaphore type");
        }
        d.handle.win32.handle = semaphore.handle;
        v.kind = semaphore.kind;
        auto status = fn_cuImportExternalSemaphore(&v.semaphore, &d);
        if (status != CUDA_SUCCESS) {
            semaphores.erase(it);
            ok(status);
        }
        return v.semaphore;
    }

    void wait(const ChihayaCudaSemaphore &semaphore) {
        auto v = importSemaphore(semaphore);
        CUDA_EXTERNAL_SEMAPHORE_WAIT_PARAMS params = {};
        params.params.fence.value = semaphore.value;
        ok(fn_cuWaitExternalSemaphoresAsync(&v, &params, 1, stream));
    }

    void signal(const ChihayaCudaSemaphore &semaphore) {
        auto v = importSemaphore(semaphore);
        CUDA_EXTERNAL_SEMAPHORE_SIGNAL_PARAMS params = {};
        params.params.fence.value = semaphore.value;
        ok(fn_cuSignalExternalSemaphoresAsync(&v, &params, 1, stream));
    }

    void copyImage(ImportedImage &v, Ptr ptr, bool input) {
        const auto &image = v.description;
        CUDA_MEMCPY2D c = {};
        c.WidthInBytes = size_t(image.width) * 4;
        c.Height = image.height;
        CUarray array = nullptr;
        if (v.graphics) {
            ok(fn_cuGraphicsSubResourceGetMappedArray(&array, v.graphics, 0, 0));
        }
        Ptr linear = v.pointer + image.offset;
        if (input) {
            c.srcMemoryType = CU_MEMORYTYPE_DEVICE;
            c.srcDevice = linear;
            c.srcPitch = image.pitch;
            if (array) {
                c.srcMemoryType = CU_MEMORYTYPE_ARRAY;
                c.srcArray = array;
            }
            c.dstMemoryType = CU_MEMORYTYPE_DEVICE;
            c.dstDevice = ptr;
            c.dstPitch = c.WidthInBytes;
            ok(fn_cuMemcpy2DAsync(&c, stream));
            if (image.bgra) {
                run("swap_bgra", image.width * image.height, ptr, ptr, image.width * image.height);
            }
        } else {
            if (image.bgra) {
                run("swap_bgra", image.width * image.height, ptr, transfer, image.width * image.height);
                ptr = transfer;
            }
            c.srcMemoryType = CU_MEMORYTYPE_DEVICE;
            c.srcDevice = ptr;
            c.srcPitch = c.WidthInBytes;
            c.dstMemoryType = CU_MEMORYTYPE_DEVICE;
            c.dstDevice = linear;
            c.dstPitch = image.pitch;
            if (array) {
                c.dstMemoryType = CU_MEMORYTYPE_ARRAY;
                c.dstArray = array;
            }
            ok(fn_cuMemcpy2DAsync(&c, stream));
        }
    }

    void process(const std::array<ChihayaCudaImage, 2> &input,
        const std::array<ChihayaCudaImage, 4> &output, int count,
        int left, bool reset, const ChihayaCudaSync &sync, bool endpointOnly) {
        double begin = hostTime();
        graphBuildMs = 0;
        check(sync.waitCount >= 0 && sync.waitCount <= 2 &&
              sync.signalCount >= 0 && sync.signalCount <= 2, "external semaphore count");
        int expected = p.factor;
        check(count == expected, "interop output count");
        std::vector<ImportedImage *> list;
        std::vector<CUgraphicsResource> graphics;
        bool external = false;
        auto add = [&](const ChihayaCudaImage &image, int w, int h) {
            auto &v = importImage(image, w, h);
            list.push_back(&v);
            if (v.graphics) {
                if (std::find(graphics.begin(), graphics.end(), v.graphics) == graphics.end()) {
                    graphics.push_back(v.graphics);
                }
            } else {
                external = true;
            }
        };
        for (auto &image : input) {
            if (image.storage == 1) {
                check(sync.waitCount > 0, "external input completion semaphore missing");
            }
            add(image, p.w, p.h);
        }
        for (int i = 0; i < count; ++i) {
            add(output[i], p.w * p.scale, p.h * p.scale);
            for (int j = 0; j < i + 2; ++j) {
                check(list.back() != list[j], "interop output resources must be independent");
            }
        }
        if (external) {
            check(sync.signalCount > 0, "external output requires a completion semaphore");
        }
        bool mapped = false;
        try {
            double mapBegin = hostTime();
            for (int i = 0; i < sync.waitCount; ++i) {
                wait(sync.wait[i]);
            }
            if (!graphics.empty()) {
                ok(fn_cuGraphicsMapResources(unsigned(graphics.size()), graphics.data(), stream));
                mapped = true;
            }
            double mapMs = hostTime() - mapBegin;
            ok(fn_cuEventRecord(elapsedStart, stream));
            if (!endpointOnly) {
                copyImage(*list[0], raw, true);
            }
            copyImage(*list[1], raw + 4 * p.w * p.h, true);
            record(inputEnd);
            bool cold = high && (reset || left != last);
            if (endpointOnly) {
                endpoint(left);
            } else {
                enqueue(left, reset);
            }
            record(inferenceEnd);
            int first = 0;
            if (endpointOnly) {
                first = count - 1;
            }
            for (int i = first; i < count; ++i) {
                Ptr src = out[i];
                if (p.scale == 1 && i == count - 1) {
                    src = raw + 4 * p.w * p.h;
                }
                copyImage(*list[i + 2], src, false);
            }
            ok(fn_cuEventRecord(elapsedEnd, stream));
            if (mapped) {
                ok(fn_cuGraphicsUnmapResources(unsigned(graphics.size()), graphics.data(), stream));
                mapped = false;
            }
            for (int i = 0; i < sync.signalCount; ++i) {
                signal(sync.signal[i]);
            }
            double syncBegin = hostTime();
            ok(fn_cuStreamSynchronize(stream));
            double syncMs = hostTime() - syncBegin;
            float milliseconds = 0;
            ok(fn_cuEventElapsedTime(&milliseconds, elapsedStart, elapsedEnd));
            ++completedPairs;
            p.key["gpu_elapsed_ms"] = milliseconds;
            p.key["gpu_elapsed_scope"] = "CUDA input-copy + interpolation/SR + output-copy";
            p.key["completed_pairs"] = completedPairs;
            p.key["output_ready"] = true;
            p.key["endpoint_only"] = endpointOnly;
            p.key["sr_left_reused"] = high && !endpointOnly && !cold;
            p.key["input_copy_gpu_ms"] = gpuTime(elapsedStart, inputEnd);
            p.key["inference_gpu_ms"] = gpuTime(inputEnd, inferenceEnd);
            p.key["output_copy_gpu_ms"] = gpuTime(inferenceEnd, elapsedEnd);
            double fgMs = 0;
            if (!endpointOnly) {
                fgMs = gpuTime(flowStart, flowEnd) + gpuTime(composeStart, composeEnd);
            }
            p.key["fg_gpu_elapsed_ms"] = fgMs;
            double srMs = 0;
            if (p.scale == 2) {
                srMs = gpuTime(srStart, srEnd);
            }
            p.key["sr_gpu_elapsed_ms"] = srMs;
            p.key["host_map_ms"] = mapMs;
            p.key["host_sync_ms"] = syncMs;
            p.key["host_graph_build_ms"] = graphBuildMs;
            p.key["graph_builds"] = graphBuilds;
            p.key["host_process_ms"] = hostTime() - begin;
            p.key["gpu_timing_scope"] = "CUDA stream events; FG=motion+compose; SR=endpoint upscales";
            p.key["host_timing_scope"] = "CUDA process only; excludes capture and presentation";
        } catch (...) {
            if (mapped) {
                fn_cuGraphicsUnmapResources(unsigned(graphics.size()), graphics.data(), stream);
            }
            fn_cuStreamSynchronize(stream);
            last = -1;
            p.key["output_ready"] = false;
            throw;
        }
    }
};
#endif


#if defined(CHI_CUDA12) && defined(CHI_CUDNN9)
Json probeConvolution(Session &s, const string &name, int batches, int w, int h, int ci, int pitch,
    int co, int k, int stride, int residual, float slope) {
    int ow = w / stride, oh = h / stride;
    if (stride == -2) {
        ow = w * 2;
        oh = h * 2;
    }
    size_t inputs = size_t(batches) * w * h * pitch;
    size_t outputs = size_t(batches) * ow * oh * co;
    size_t weights = size_t(co) * ci * k * k;
    std::vector<HALF> input(inputs), packed(weights + co);
    for (size_t i = 0; i < inputs; ++i) {
        int value = int((i * 17 + 11) % 101) - 50;
        input[i] = XMConvertFloatToHalf(float(value) / 97.f);
    }
    for (size_t i = 0; i < weights; ++i) {
        int value = int((i * 13 + 7) % 43) - 21;
        packed[i] = XMConvertFloatToHalf(float(value) / 251.f);
    }
    for (int i = 0; i < co; ++i) {
        packed[weights + i] = XMConvertFloatToHalf(float(i - co / 2) / 107.f);
    }
    Ptr in = s.alloc(inputs * 2, input.data());
    Ptr scalar = s.alloc(outputs * 2), candidate = s.alloc(outputs * 2);
    Ptr weight = s.alloc(packed.size() * 2, packed.data());
    s.layers[name] = {ci, co, k, weight, weight + weights * 2};
    s.layers[name].packed = packed;
    Session::Image image = {in, batches, w, h, pitch};
    s.planDnn(name, image, ow, oh, stride);
    s.dnnEnabled = false;
    s.conv(name, image, stride, slope, residual, scalar);
    s.dnnEnabled = true;
    s.conv(name, image, stride, slope, residual, candidate);
    ok(s.fn_cuStreamSynchronize(s.stream));
    std::vector<HALF> legacy(outputs), actual(outputs);
    ok(s.fn_cuMemcpyDtoH(legacy.data(), scalar, outputs * 2));
    ok(s.fn_cuMemcpyDtoH(actual.data(), candidate, outputs * 2));
    double maxLegacy = 0, maxReference = 0, squared = 0;
    size_t failures = 0;
    for (int b = 0; b < batches; ++b) {
        for (int y = 0; y < oh; ++y) {
            for (int x = 0; x < ow; ++x) {
                for (int o = 0; o < co; ++o) {
                    double sum = 0;
                    for (int ky = 0; ky < k; ++ky) {
                        int v = y * stride + ky - k / 2;
                        if (stride == -2) {
                            v = y + 1 - ky;
                            if (v % 2 != 0) {
                                continue;
                            }
                            v /= 2;
                        }
                        if (v < 0 || v >= h) {
                            continue;
                        }
                        for (int kx = 0; kx < k; ++kx) {
                            int u = x * stride + kx - k / 2;
                            if (stride == -2) {
                                u = x + 1 - kx;
                                if (u % 2 != 0) {
                                    continue;
                                }
                                u /= 2;
                            }
                            if (u < 0 || u >= w) {
                                continue;
                            }
                            for (int c = 0; c < ci; ++c) {
                                size_t a = ((size_t(b) * h + v) * w + u) * pitch + c;
                                size_t f = ((size_t(o / 4) * k * k + ky * k + kx) * ci + c / 4 * 4) * 4
                                    + o % 4 * 4 + c % 4;
                                sum += double(XMConvertHalfToFloat(input[a])) * XMConvertHalfToFloat(packed[f]);
                            }
                        }
                    }
                    size_t index = ((size_t(b) * oh + y) * ow + x) * co + o;
                    HALF value = XMConvertFloatToHalf(float(sum + XMConvertHalfToFloat(packed[weights + o])));
                    if (residual) {
                        value = XMConvertFloatToHalf(XMConvertHalfToFloat(value) + XMConvertHalfToFloat(input[index]));
                    }
                    if (slope != 0 && XMConvertHalfToFloat(value) < 0) {
                        value = XMConvertFloatToHalf(XMConvertHalfToFloat(value) * slope);
                    }
                    double expected = XMConvertHalfToFloat(value);
                    double result = XMConvertHalfToFloat(actual[index]);
                    double error = std::abs(result - expected);
                    maxReference = (std::max)(maxReference, error);
                    maxLegacy = (std::max)(maxLegacy, std::abs(result - XMConvertHalfToFloat(legacy[index])));
                    squared += error * error;
                    if (!std::isfinite(result) || error > .003 + .003 * std::abs(expected)) {
                        ++failures;
                    }
                }
            }
        }
    }
    // 新卷积路径需同时能被图捕获；不执行任何历史帧向量。
    ok(s.fn_cuStreamBeginCapture(s.stream, CU_STREAM_CAPTURE_MODE_THREAD_LOCAL));
    s.conv(name, image, stride, slope, residual, candidate);
    CUgraph graph = nullptr;
    ok(s.fn_cuStreamEndCapture(s.stream, &graph));
    CUgraphExec executable = nullptr;
    ok(s.fn_cuGraphInstantiateWithFlags(&executable, graph, 0));
    ok(s.fn_cuGraphDestroy(graph));
    ok(s.fn_cuGraphLaunch(executable, s.stream));
    ok(s.fn_cuStreamSynchronize(s.stream));
    std::vector<HALF> captured(outputs);
    ok(s.fn_cuMemcpyDtoH(captured.data(), candidate, outputs * 2));
    ok(s.fn_cuGraphExecDestroy(executable));
    bool captureEqual = captured == actual;
    return {{"case", name}, {"input_nhwc", {batches, h, w, pitch}}, {"weight_ci", ci},
        {"output_channels", co}, {"kernel", k}, {"stride", stride}, {"residual", residual},
        {"slope", slope}, {"elements", outputs}, {"max_absolute_vs_scalar", maxLegacy},
        {"max_absolute_vs_double_reference", maxReference}, {"rms_vs_double_reference", std::sqrt(squared / outputs)},
        {"absolute_tolerance", .003}, {"relative_tolerance", .003}, {"failed_elements", failures},
        {"graph_capture_equal", captureEqual}, {"ok", failures == 0 && captureEqual}};
}
#endif

Json header() {
    char line[4096];
    check(bool(std::cin.getline(line, sizeof(line))), "invalid host header");
    return Json::parse(line);
}
} // namespace

struct ChihayaCudaInterop {
    Plan plan;
#if defined(CHI_CUDA12)
    std::unique_ptr<Session> session;
#endif
};

static bool chihayaResourceFiles(const string &model, const fs::path &root) {
    string key;
    if (model == "Chihaya-sq") {
        key = "Chihaya-sq";
    } else if (model == "Chihaya-lemoe") {
        key = "Chihaya-lemoe";
    } else if (model == "Chihaya-yaoxi") {
        key = "Chihaya-yaoxi";
    } else if (model == "Chihaya-tsuki") {
        key = "Chihaya-tsuki";
    } else {
        return false;
    }
    try {
        auto base = root / "base/Chihaya-CUDA";
        auto catalog = Json::parse(verified(base / "catalog.json",
            "AE35E46ACE563FEAD90E7AFEA3DC3DB064887546315E86AF7227898D8E988A1B"));
        for (auto &[name, hash] : catalog.at("models").at(key).at("sha256").items()) {
            if (!fs::is_regular_file(base / model / name) || fs::file_size(base / model / name) == 0) {
                return false;
            }
        }
        for (const char *kernel : {"MotionSR", "Swift", "Quarter"}) {
            auto path = base / "CUDA" / kernel / "kernel.cu";
            if (!fs::is_regular_file(path) || fs::file_size(path) == 0) {
                return false;
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool chihayaCudaAvailable(const string &model) {
#if defined(CHI_CUDA12)
    wchar_t path[32768]{};
    DWORD n = GetEnvironmentVariableW(L"CUDA_PATH", path, 32768);
    std::error_code ec;
    if (!n || n >= 32768 || !fs::path(path).is_absolute() ||
        !fs::is_regular_file(fs::path(path) / "bin/nvrtc64_120_0.dll", ec)) {
        return false;
    }
    n = GetModuleFileNameW(nullptr, path, 32768);
    if (!n || n >= 32768) {
        return false;
    }
    return chihayaResourceFiles(model, fs::path(path).parent_path() / "ChihayaCUDA");
#else
    return false;
#endif
}

int chihayaResourcesProbe(const string &root) {
    Json models = Json::object();
    for (const char *model : {"Chihaya-sq", "Chihaya-lemoe", "Chihaya-yaoxi", "Chihaya-tsuki"}) {
        models[model] = chihayaResourceFiles(model, fs::path(wide(root)));
    }
    std::cout << Json{{"models", models}, {"cuda_model_execution", false}}.dump() << std::endl;
    return 0;
}

int chihayaInactiveSrProbe() {
    int cases = 0;
    for (const char *model : {"Chihaya-sq", "Chihaya-lemoe", "Chihaya-yaoxi", "Chihaya-tsuki"}) {
        string graph = "temporal-x2";
        if (string(model) == "Chihaya-sq") {
            graph = "midpoint-x4";
        }
        for (bool plus : {false, true}) {
            for (const char *weights : {"extra8", "stills-only-addition"}) {
                Config c(Json{{"implementation_standard", 2147483647}, {"model", model}, {"fg", true},
                    {"renderer", "dx11"}, {"factor", 2}, {"chihaya_scale", 1},
                    {"chihaya_sr_weights", weights}, {"plus_optimizations", plus}});
                Json q{{"standard", 2147483647}, {"model", model}, {"graph", graph}, {"width", 64},
                    {"height", 64}, {"factor", 2}, {"scale", 1}, {"surface", "SDR RGBA8"},
                    {"renderer", "dx11"}, {"backend", "cuda"}, {"plus", plus}, {"sr_weights", weights}};
                auto p = prepare(q);
                if (c.rtSrWeights != weights || !p.sr.empty() || p.key.at("sr_weights") != "inactive" ||
                    p.key.at("requested_sr_weights") != weights) {
                    throw std::runtime_error("inactive Chihaya SR candidate loaded");
                }
                ++cases;
            }
        }
    }
    std::cout << Json{{"ok", true}, {"cases", cases}, {"cuda_model_execution", false},
        {"inactive_sr_payload_loaded", false}, {"saved_selection_preserved", true}}.dump() << std::endl;
    return 0;
}

#if defined(CHI_CUDA12)
struct CudaContextScope {
    Session &session;
    CUcontext previous = nullptr;
    explicit CudaContextScope(Session &s) : session(s) {
        ok(session.fn_cuCtxGetCurrent(&previous));
        ok(session.fn_cuCtxSetCurrent(session.ctx));
    }
    ~CudaContextScope() {
        session.fn_cuCtxSetCurrent(previous);
    }
};
#endif

ChihayaCudaInterop *chihayaCudaCreate(const ChihayaCudaConfig &config, std::string &error) {
    error.clear();
    auto result = std::make_unique<ChihayaCudaInterop>();
    try {
        string graph = config.graph;
        if (graph.empty()) {
            if (config.model == "Chihaya-sq") {
                if (config.factor == 2) {
                    graph = "midpoint-x4";
                } else if (config.factor == 4) {
                    graph = "swift";
                }
            } else if (config.model == "Chihaya-lemoe") {
                if (config.factor == 2) {
                    graph = "temporal-x2";
                } else if (config.factor == 4) {
                    graph = "swift";
                }
            } else if (config.model == "Chihaya-yaoxi") {
                if (config.factor == 2) {
                    graph = "temporal-x2";
                } else if (config.factor == 4) {
                    graph = "swift";
                }
            } else if (config.model == "Chihaya-tsuki") {
                if (config.factor == 2) {
                    graph = "temporal-x2";
                } else if (config.factor == 4) {
                    graph = "swift";
                }
            }
        }
        Json request = {{"standard", config.standard}, {"width", config.width}, {"height", config.height},
                        {"factor", config.factor}, {"scale", config.scale}, {"model", config.model},
                        {"graph", graph}, {"plus", config.plus}, {"renderer", config.renderer},
                        {"backend", config.backend}, {"surface", "SDR RGBA8"}, {"sr_weights", config.srWeights},
                        {"convolution", config.convolution}, {"sr_fusion", config.srFusion}};
        result->plan = prepare(request);
#if defined(CHI_CUDA12)
        auto &p = result->plan;
        result->session = std::make_unique<Session>(p);
        auto &s = *result->session;
        s.init(0, &config);
        s.reserve();
        p.key["interop"] = true;
        p.key["interop_path"] = "CUDA D3D11 textures / Vulkan external GPU buffers";
        p.key["output_count"] = chihayaCudaOutputCount(result.get());
        p.key["output_ready"] = false;
        p.key["gpu_elapsed_ms"] = nullptr;
        p.key["fg_gpu_elapsed_ms"] = nullptr;
        p.key["sr_gpu_elapsed_ms"] = nullptr;
        p.key["end_to_end_elapsed_ms"] = nullptr;
        p.key["adapter_node_mask"] = config.adapterNodeMask;
        ok(s.fn_cuCtxSetCurrent(s.previousCtx));
        return result.release();
#else
        throw std::runtime_error("CUDA 12 SDK unavailable at build time");
#endif
    } catch (const std::exception &e) {
#if defined(CHI_CUDA12)
        if (result->session && result->session->ctx) {
            auto &s = *result->session;
            s.fn_cuCtxSetCurrent(s.previousCtx);
        }
#endif
        error = e.what();
        return nullptr;
    }
}

void chihayaCudaDestroy(ChihayaCudaInterop *session) {
    delete session;
}

void chihayaCudaReset(ChihayaCudaInterop *session) {
    if (!session) {
        return;
    }
#if defined(CHI_CUDA12)
    session->session->last = -1;
#endif
    session->plan.key["output_ready"] = false;
}

int chihayaCudaOutputCount(const ChihayaCudaInterop *session) {
    if (!session) {
        return 0;
    }
    return session->plan.factor;
}

std::string chihayaCudaDispatch(const ChihayaCudaInterop *session) {
    if (!session) {
        return "{}";
    }
    return session->plan.key.dump();
}

bool chihayaCudaProcess(ChihayaCudaInterop *session,
    const std::array<ChihayaCudaImage, 2> &input,
    const std::array<ChihayaCudaImage, 4> &output, int outputCount,
    std::uint64_t leftSequence, bool reset, const ChihayaCudaSync &sync, std::string &error,
    bool endpointOnly) {
    error.clear();
    try {
        check(session != nullptr, "CUDA session missing");
        check(leftSequence < INT_MAX, "CUDA frame sequence exhausted; reset the session");
        session->plan.key["output_ready"] = false;
#if defined(CHI_CUDA12)
        auto &s = *session->session;
        CudaContextScope context(s);
        s.process(input, output, outputCount, int(leftSequence), reset, sync, endpointOnly);
        return true;
#else
        throw std::runtime_error("CUDA 12 SDK unavailable at build time");
#endif
    } catch (const std::exception &e) {
        chihayaCudaReset(session);
        error = e.what();
        return false;
    }
}


int chihayaCudaConvolutionProbe() {
    try {
#if defined(CHI_CUDA12) && defined(CHI_CUDNN9)
        Plan p;
        p.w = 32;
        p.h = 32;
        p.factor = 2;
        p.scale = 1;
        p.grid.w = 32;
        p.grid.h = 32;
        p.grid.stride = 1;
        p.convolution = 1;
        p.source = "#include <cuda_fp16.h>\n";
        Session s(p);
        s.init(0);
        check(s.dnnEnabled, "matching isolated cuDNN 9.7.1 runtime unavailable");
        s.capacity = 65536;
        s.dnnWorkspace = s.alloc(128 * 1024 * 1024);
        Json cases = Json::array();
        cases.push_back(probeConvolution(s, "odd-forward", 1, 9, 7, 8, 8, 12, 3, 1, 0, 0));
        cases.push_back(probeConvolution(s, "padded-28-of-32", 1, 8, 6, 28, 32, 8, 3, 2, 0, .2f));
        cases.push_back(probeConvolution(s, "transpose-four", 1, 5, 3, 8, 8, 4, 4, -2, 0, 0));
        cases.push_back(probeConvolution(s, "residual-slope", 1, 7, 5, 8, 8, 8, 3, 1, 1, .2f));
        cases.push_back(probeConvolution(s, "pointwise", 1, 7, 5, 12, 12, 4, 1, 1, 0, .1f));
        cases.push_back(probeConvolution(s, "batch-two", 2, 8, 6, 4, 4, 8, 3, 2, 0, .2f));
        cases.push_back(probeConvolution(s, "transpose-batch-two", 2, 4, 3, 8, 8, 4, 4, -2, 0, .2f));
        cases.push_back(probeConvolution(s, "sr-twelve", 1, 9, 7, 16, 16, 12, 3, 1, 0, 0));
        bool passed = true;
        for (const auto &item : cases) {
            if (!item.at("ok").get<bool>()) {
                passed = false;
            }
        }
        std::cout << Json{{"ok", passed}, {"scope", "new synthetic convolution only"},
            {"dispatch", p.key}, {"cases", cases}, {"historical_vectors_executed", false}}.dump() << std::endl;
        if (passed) {
            return 0;
        }
        return 1;
#else
        throw std::runtime_error("convolution probe requires CUDA 12 and matching cuDNN 9.7.1 SDK");
#endif
    } catch (const std::exception &e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}

int chihayaCudaHost() {
    try {
        check(_setmode(_fileno(stdin), _O_BINARY) >= 0 && _setmode(_fileno(stdout), _O_BINARY) >= 0, "pipes");
        auto q = header();
        auto p = prepare(q);
        fs::path diagnosticDirectory;
        if (q.contains("diagnostic_directory")) {
            check(q.at("diagnostic_directory").is_string(), "diagnostic directory type");
            string name = q.at("diagnostic_directory");
            check(!name.empty(), "diagnostic directory empty");
            diagnosticDirectory = fs::path(std::u8string(name.begin(), name.end()));
            check(diagnosticDirectory.is_absolute(), "diagnostic directory must be absolute");
            bool supported = false;
            if (p.model == "Chihaya-yaoxi" && p.graph == "bolt344" && p.factor == 4 && p.scale == 1) {
                supported = true;
            } else if (p.model == "Chihaya-tsuki" && p.graph == "veil875" && p.factor == 2 && p.scale == 2) {
                supported = true;
            }
            check(supported, "diagnostic requires explicit supported Focus graph");
            check(q.value("sr_weights", string("base")) == "base", "diagnostic exact Focus SR only");
            check(!fs::exists(diagnosticDirectory), "diagnostic directory already exists");
        }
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
        int diagnosticIndex = 0;
        if (!diagnosticDirectory.empty()) {
            check(fs::create_directories(diagnosticDirectory), "diagnostic directory create");
        }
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
            if (!diagnosticDirectory.empty()) {
                s.diagnostic(diagnosticDirectory, diagnosticIndex, left.get<int>(),
                    pair.at("reset").get<bool>(), input, output);
                ++diagnosticIndex;
            }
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
