// 解析 FlyHigh 模型，生成两种后端共用的计算图并在 D3D11 上调度。来源见 NOTICE.txt。
#include "pch.h"
#include "ChihayaScaling.h"
#include "Generation.h"
#include "GenerationBaseDirectLds.h"
#include <d3dcompiler.h>
#include <DirectXPackedVector.h>
#include <array>
#include <fstream>
#include <map>
#include <set>

namespace chihaya {
namespace {
void valid(bool ok) {
    if (!ok) {
        throw std::runtime_error("engine.model");
    }
}
void check(HRESULT result) {
    if (FAILED(result)) {
        throw std::runtime_error("engine.streamInit");
    }
}
struct Tensor {
    int base, w, h, c;
    int zeroStart = 0, zeroCount = 0;
};

bool experiment(const wchar_t *name) {
    wchar_t option[2]{};
    return GetEnvironmentVariableW(name, option, 2) == 1 && option[0] == L'1';
}

// R3 的光流以当前层的像素为单位。升一级后位移乘二，保持先插值再换算的顺序。
// 只合并有唯一生产者和唯一消费者的临时平面，保留图中其他切片的原始单位。
std::set<std::string> r3ScaledFlows(const std::vector<Json> &ops, int h, const Config &cfg, bool linear, bool add5) {
    std::set<std::string> fused;
    if (cfg.renderer != "dx11" && cfg.renderer != "dx11-enhanced" && cfg.renderer != "dx12") {
        return fused;
    }
    if (h < 128 || h > 800 || cfg.factor < 2 || cfg.factor > 4) {
        return fused;
    }
    // 小图的单次解码先只合并三级上采样。大图或多次解码额外省去末级的四通道中间图。
    // ADD5 需要末级原始加法与可见度成对出现，显式选择它时保留该对。
    bool scaleHead = false;
    if (h > 192 || (!linear && cfg.factor >= 3)) {
        scaleHead = !add5;
    }
    auto match = [&](const char *key, const Json &source, const char *result, bool head) {
        const Json *producer = nullptr;
        const Json *consumer = nullptr;
        for (const auto &op : ops) {
            for (const auto &out : op.at("out")) {
                if (out == key) {
                    if (producer || consumer) {
                        return;
                    }
                    producer = &op;
                }
            }
            for (const auto &in : op.at("in")) {
                if (in == key) {
                    if (!producer || consumer) {
                        return;
                    }
                    consumer = &op;
                }
            }
        }
        if (!producer || !consumer || producer->at("in") != source || producer->at("out") != Json{key} ||
            consumer->at("op") != "scale" || consumer->at("in") != Json{key} || consumer->at("out") != Json{result} ||
            consumer->value("factor", 0.f) != 2.f) {
            return;
        }
        if (head) {
            if (producer->at("op") != "add") {
                return;
            }
        } else if (producer->at("op") != "interpolate" || producer->value("scale", 0.f) != 2.f ||
                   producer->value("antialias", true)) {
            return;
        }
        fused.emplace(key);
    };
    if (cfg.model == "fsfg-pro") {
        match("x29", Json{"x25"}, "x30", false);
        match("x51", Json{"x47"}, "x52", false);
        match("x72", Json{"x68"}, "x73", false);
        if (scaleHead) {
            match("x89", Json{"x73", "x87"}, "flow_tq", true);
        }
    } else {
        match("x28", Json{"x24"}, "x29", false);
        match("x49", Json{"x45"}, "x50", false);
        match("x69", Json{"x65"}, "x70", false);
        if (scaleHead) {
            match("x85", Json{"x70", "x83"}, "flow_tq", true);
        }
    }
    return fused;
}

com_ptr<ID3D11Buffer> buffer(ID3D11Device *d, UINT bytes, UINT flags, const void *init = nullptr, UINT stride = 4) {
    D3D11_BUFFER_DESC desc{bytes, D3D11_USAGE_DEFAULT, flags};
    if (flags != D3D11_BIND_CONSTANT_BUFFER) {
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride = stride;
    }
    D3D11_SUBRESOURCE_DATA data{init};
    com_ptr<ID3D11Buffer> result;
    const D3D11_SUBRESOURCE_DATA *source = nullptr;
    if (init) {
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        source = &data;
    }
    check(d->CreateBuffer(&desc, source, result.put()));
    return result;
}
com_ptr<ID3DBlob> shader(const char *name, bool pixel = false, int resource = IDR_GENERATION, bool litePin = false) {
    auto res = FindResourceW(nullptr, MAKEINTRESOURCEW(resource), RT_RCDATA);
    com_ptr<ID3DBlob> code, errors;
    const D3D_SHADER_MACRO options[] = {{"OUTPUT_PIXEL", "1"}, {nullptr, nullptr}};
    const D3D_SHADER_MACRO *defines = nullptr;
    const char *target = "cs_5_0";
    if (pixel) {
        defines = options;
        target = "ps_5_0";
    }
    const D3D_SHADER_MACRO pinOptions[] = {{"OUTPUT_PIXEL", "1"}, {"FSFG_LITE_PIN", "1"}, {nullptr, nullptr}};
    if (litePin && pixel) {
        defines = pinOptions;
    }
    check(D3DCompile(LockResource(LoadResource(nullptr, res)), SizeofResource(nullptr, res), name, defines, nullptr,
                     name, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code.put(), errors.put()));
    return code;
}

Json readJson(const fs::path &file) {
    valid(fs::file_size(file) < 1024 * 1024);
    std::ifstream input(file);
    return Json::parse(input);
}

// 均差以百万分之一为单位。直接写 uint，避免 asfloat 的次正规数被 FXC 优化成零。
com_ptr<ID3DBlob> rife426SceneShader() {
    const char *source = R"(
Texture2D<float4> first : register(t0);
Texture2D<float4> second : register(t1);
SamplerState bilinear : register(s0);
RWStructuredBuffer<uint> result : register(u0);
cbuffer Step : register(b0) {
    int op, dst, width, height;
    int input0, input1, iw, ih;
    int channels, stride, kernel, bias;
    int slope, param, offset, count;
    float scale, value, sx, sy;
};
groupshared float errors[256];
[numthreads(16, 16, 1)]
void rife426DiffUint(uint3 id : SV_DispatchThreadID, uint i : SV_GroupIndex) {
    uint2 size = uint2(iw, ih);
    uint2 p = (id.xy * size + size / 2u) / 16u;
    float2 uv = (p + .5) / size;
    float3 a = f16tof32(f32tof16(first.SampleLevel(bilinear, uv, 0).rgb));
    float3 b = f16tof32(f32tof16(second.SampleLevel(bilinear, uv, 0).rgb));
    float3 d = abs(a - b);
    errors[i] = (d.x + d.y + d.z) / 3;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint k = 128; k > 0; k >>= 1) {
        if (i < k) {
            errors[i] += errors[i + k];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (i == 0) {
        result[0] = uint(saturate(errors[0] / 256) * 1000000);
    }
}
)";
    com_ptr<ID3DBlob> code, errors;
    check(D3DCompile(source, std::strlen(source), "rife426DiffUint", nullptr, nullptr,
                     "rife426DiffUint", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code.put(), errors.put()));
    return code;
}

std::string fileHash(const fs::path &file) {
    valid(fs::file_size(file) < 1024 * 1024);
    std::ifstream input(file, std::ios::binary);
    valid(bool(input));
    std::string data((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    return sha256(data);
}

// 上一对的 B 帧就是下一对的 A 帧。仅匹配依赖单帧的算子，并要求 B 的对应算子
// 排在 A 后面，以免上一帧的结果在复用前被覆盖。
std::map<int, int> encoderTwins(const Network &net) {
    std::map<int, int> twins;
    for (int i = 0; i < net.phaseStart; ++i) {
        auto &step = net.plan[i];
        auto p = step.constants;
        if (step.shader == 3 && p.param == 0) {
            p.param = 1;
        } else {
            if (step.shader != convolutionKernel && p.op != 3 && p.op != 4 && p.op != 6) {
                continue;
            }
            if (!twins.contains(p.a)) {
                continue;
            }
            p.a = twins.at(p.a);
            if (p.op == 4) {
                if (!twins.contains(p.b)) {
                    continue;
                }
                p.b = twins.at(p.b);
            }
        }
        for (int j = i + 1; j < net.phaseStart; ++j) {
            auto &other = net.plan[j];
            p.dst = other.constants.dst;
            if (step.shader == other.shader && step.z == other.z && p == other.constants) {
                twins.emplace(step.constants.dst, p.dst);
                break;
            }
        }
    }
    return twins;
}

} // 匿名命名空间

int convolutionMode(const Config &cfg) {
    if (cfg.model == "fsfg-pro") {
        // Pro 默认沿用兼容分派，只有建图时核实权重和设备后才选择 Plus 候选。
        if ((cfg.renderer == "dx11" || cfg.renderer == "dx12") && !cfg.autotune) {
            return unitStrideKernel;
        }
        if (cfg.autotune && cfg.tunedUnit) {
            return unitStrideKernel;
        }
        return convolutionKernel;
    }
    if (cfg.plusOptimizations) {
        return plusKernel;
    }
    // R3 的解码层在 DX12 上复用固定步长卷积，保留逐行累加顺序。下采样仍走通用核。
    if (cfg.model == "fsfg-base") {
        if (!cfg.autotune && cfg.renderer == "dx12") {
            return unitStrideKernel;
        }
    } else if (cfg.model == "fsfg-lite") {
        if (!cfg.autotune && cfg.renderer == "dx12") {
            return unitStrideKernel;
        }
    }
    // 自动调优只在计算次序、边缘处理相同的两种兼容核之间选线程分组。
    if ((cfg.autotune && cfg.tunedUnit) || (!cfg.autotune && cfg.renderer == "dx11")) {
        return unitStrideKernel;
    }
    return convolutionKernel;
}

void prepareKernel(ID3D11Device *d, Network &net, int i) {
    if (net.kernels[i]) {
        return;
    }
    auto code = shader(graphKernels[i].name, false, graphKernels[i].resource);
    check(d->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, net.kernels[i].put()));
}

static bool dxCandidate(const Config &cfg) {
    return (cfg.renderer == "dx11" || cfg.renderer == "dx11-enhanced" || cfg.renderer == "dx12") &&
           cfg.factor >= 2 && cfg.factor <= 4 && !cfg.autotune;
}

// 普通帧和复用上一帧特征时的计划要一起改。
void selectKernel(Network &net, int mode) {
    // Pro 在切换 Plus 时重建图，提交后还会再次分派。沿用当前图已核验的末级裁剪标志。
    if (net.model == "fsfg-pro" && net.r3Head5) {
        mode = plusKernel;
    }
    const int previousWinograd = net.winogradNodes;
    const bool previousCarry = net.rifeCarry;
    if (!net.rife) {
        net.kernelCount = std::max(plusKernel, mode + 1);
    }
    net.rifeCarry = net.rife && !net.carried.empty() && mode == plusKernel;
    net.plusNodes = int(net.rifeCarry);
    net.winogradNodes = 0;
    net.r3Row4Nodes = 0;
    net.r3UnitNodes = 0;
    net.r3TileNodes = 0;
    net.r3TileMode = 0;
    auto select = [&](Dispatch &step) {
        const auto &p = step.constants;
        if (step.candidate == baseBlockKernel) {
            step.shader = mode;
            step.x = (p.w + 31) / 32;
            step.y = (p.h + 7) / 8;
            step.z = (p.count + 3) / 4;
            if (mode == unitStrideKernel) {
                step.shader = baseBlockKernel;
                step.x = (p.w + 7) / 8;
                step.z = (p.count + 15) / 16;
            } else if (mode == plusKernel) {
                step.y = (p.h + 3) / 4;
            }
            return;
        }
        if (step.candidate == proDirectLds2dKernel) {
            step.shader = mode;
            step.x = (p.w + 31) / 32;
            step.y = (p.h + 3) / 4;
            step.z = (p.count + 3) / 4;
            if (mode == unitStrideKernel) {
                step.shader = proDirectLds2dKernel;
                step.x = (p.w + 7) / 8;
                step.y = (p.h + 3) / 4;
                step.z = (p.count + 7) / 8;
            } else if (mode == convolutionKernel) {
                step.y = (p.h + 7) / 8;
            }
            return;
        }
        if (step.candidate == baseDirectLdsRowsKernel) {
            step.shader = mode;
            step.x = (p.w + 31) / 32;
            step.y = (p.h + 3) / 4;
            step.z = (p.count + 3) / 4;
            if (mode == unitStrideKernel) {
                step.shader = baseDirectLdsRowsKernel;
                step.x = (p.w + 7) / 8;
                step.y = (p.h + 3) / 4;
                step.z = (p.count + 7) / 8;
            } else if (mode == convolutionKernel) {
                step.y = (p.h + 7) / 8;
            }
            return;
        }
        if (step.candidate == baseDirectLds2dKernel) {
            step.shader = mode;
            step.x = (p.w + 31) / 32;
            step.y = (p.h + 3) / 4;
            step.z = (p.count + 3) / 4;
            if (mode == unitStrideKernel) {
                step.shader = baseDirectLds2dKernel;
                step.x = (p.w + 7) / 8;
                step.y = (p.h + 3) / 4;
                step.z = (p.count + 7) / 8;
            } else if (mode == convolutionKernel) {
                step.y = (p.h + 7) / 8;
            }
            return;
        }
        if (step.candidate == baseDirectLdsKernel) {
            step.shader = mode;
            step.x = (p.w + 31) / 32;
            step.y = (p.h + 3) / 4;
            step.z = (p.count + 3) / 4;
            if (mode == unitStrideKernel) {
                step.shader = baseDirectLdsKernel;
                step.x = (p.w + 15) / 16;
                step.y = (p.h + 1) / 2;
                step.z = (p.count + 7) / 8;
            } else if (mode == convolutionKernel) {
                step.y = (p.h + 7) / 8;
            }
            return;
        }
        if (step.candidate == liteDx12Kernel) {
            step.shader = mode;
            step.x = (p.w + 31) / 32;
            step.y = (p.h + 3) / 4;
            step.z = (p.count + 3) / 4;
            if (mode == unitStrideKernel) {
                step.shader = liteDx12Kernel;
                step.z = p.count / 8;
            } else if (mode == convolutionKernel) {
                step.y = (p.h + 7) / 8;
            }
            return;
        }
        if (step.candidate == liteEnhancedKernel) {
            step.shader = mode;
            step.x = (p.w + 31) / 32;
            step.y = (p.h + 3) / 4;
            step.z = (p.count + 3) / 4;
            if (mode == convolutionKernel) {
                step.shader = liteEnhancedKernel;
                step.z = p.count / 8;
            }
            return;
        }
        if (step.candidate == baseX8Kernel) {
            step.shader = mode;
            step.x = (p.w + 31) / 32;
            step.y = (p.h + 7) / 8;
            step.z = (p.count + 3) / 4;
            if (mode == unitStrideKernel) {
                step.shader = baseX8Kernel;
            } else if (mode == plusKernel) {
                step.y = (p.h + 3) / 4;
            }
            return;
        }
        if (step.candidate == liteSpatialKernel) {
            if (mode == plusKernel) {
                step.shader = mode;
                step.x = (p.w + 31) / 32;
                step.y = (p.h + 3) / 4;
                step.z = (p.count + 3) / 4;
                return;
            }
            step.shader = liteSpatialKernel;
            step.x = (p.w + 31) / 32;
            step.y = (p.h + 3) / 4;
            step.z = p.count / 8;
            return;
        }
        if (step.candidate == liteCo8Kernel) {
            if (mode == plusKernel) {
                step.shader = convolutionKernel;
                step.x = (p.w + 31) / 32;
                step.y = (p.h + 7) / 8;
                step.z = (p.count + 3) / 4;
                return;
            }
            step.shader = liteCo8Kernel;
            step.x = (p.w + 31) / 32;
            step.y = (p.h + 3) / 4;
            step.z = p.count / 8;
            return;
        }
        // 独立入口与原卷积共用常量。切换仅改分派表，原卷积不承担实验分支和寄存器开销。
        if (step.candidate == rifePairKernel || step.candidate == litePairKernel) {
            int span = 8;
            step.shader = convolutionKernel;
            if (step.candidate == rifePairKernel) {
                step.shader = rifeConvKernel;
            }
            if (mode == plusKernel) {
                step.shader = step.candidate;
                span = 16;
            }
            if (step.candidate == rifePairKernel) {
                step.x = (p.w + span - 1) / span;
            } else {
                step.y = (p.h + span - 1) / span;
            }
            return;
        }
        if (step.candidate == r3TileKernel || step.candidate == r3WideKernel || step.candidate == r3QuadKernel) {
            // 组内按 16×4 个位置、32 个输出通道分块。切换时恢复原卷积的三个分派维度。
            if (mode == unitStrideKernel || mode == plusKernel || net.r3EnhancedTile) {
                step.shader = step.candidate;
                step.x = p.w / 16;
                step.y = p.h / 4;
                step.z = (p.count + 31) / 32;
                if (step.candidate != r3TileKernel) {
                    step.x = (p.w + 31) / 32;
                }
                return;
            }
            step.shader = convolutionKernel;
            step.x = (p.w + 31) / 32;
            step.z = (p.count + 3) / 4;
        }
        if (step.candidate == r3UnitKernel && mode == unitStrideKernel) {
            step.shader = r3UnitKernel;
            step.y = (p.h + 7) / 8;
            return;
        }
        if (step.shader != r3UnitKernel && step.shader != convolutionKernel && step.shader != plusKernel && step.shader != unitStrideKernel &&
            step.shader != winogradKernel && step.shader != r3Row4Kernel) {
            return;
        }
        if (p.stride != 1) {
            return;
        }
        // Plus 每个线程写 2x2 个像素，奇数边长会写过界，保留普通卷积。
        step.shader = mode;
        if (mode == plusKernel && (p.w % 2 || p.h % 2)) {
            step.shader = convolutionKernel;
        } else if (mode == plusKernel && step.candidate == winogradKernel) {
            step.shader = winogradKernel;
        } else if (mode == plusKernel && step.candidate == r3Row4Kernel) {
            step.shader = r3Row4Kernel;
        }
        int rows = 4;
        if (step.shader == convolutionKernel || step.shader == r3Row4Kernel) {
            rows = 8;
        }
        step.y = (p.h + rows - 1) / rows;
    };
    for (auto &step : net.plan) {
        select(step);
        if (step.shader == r3QuadKernel) {
            net.r3TileMode = 3;
            ++net.r3TileNodes;
        } else if (step.shader == r3WideKernel) {
            net.r3TileMode = 2;
            ++net.r3TileNodes;
        } else if (step.shader == r3TileKernel) {
            net.r3TileMode = 1;
            ++net.r3TileNodes;
        } else if (step.shader == r3UnitKernel) {
            ++net.r3UnitNodes;
        } else if (step.shader != liteCo8Kernel && step.shader != liteSpatialKernel &&
                   step.shader != baseX8Kernel && step.shader != liteEnhancedKernel &&
                   step.shader != liteDx12Kernel && step.shader != baseDirectLdsKernel &&
                   step.shader != baseDirectLds2dKernel && step.shader != baseDirectLdsRowsKernel &&
                   step.shader != proDirectLds2dKernel && step.shader != baseBlockKernel) {
            net.plusNodes += step.shader == plusKernel || (step.candidate && step.shader == step.candidate);
        }
        net.r3Row4Nodes += step.shader == r3Row4Kernel;
        net.winogradNodes += step.shader == winogradKernel || step.shader == r3Row4Kernel;
        if (step.candidate) {
            net.kernelCount = std::max(net.kernelCount, size_t(step.candidate + 1));
        }
    }
    for (auto &step : net.carried) {
        select(step);
    }
    // 算法切换后的第一对帧要重算 A，避免把上一种累加方式的结果带进新路径。
    if (previousWinograd != net.winogradNodes || previousCarry != net.rifeCarry) {
        net.previousPair = false;
    }
}

static Network rifeGraph(ID3D11Device *d, int width, int height, const Config &cfg, const fs::path &path) {
    auto manifest = readJson(path / "manifest.json");
    valid(manifest.at("format") == 1 && manifest.at("model") == cfg.model);
    auto binary = path / "weights.bin";
    auto bytes = fs::file_size(binary);
    valid(bytes && bytes <= 32 * 1024 * 1024 && bytes % 16 == 0);
    Network net;
    net.rife = true;
    net.model = cfg.model;
    net.kernelCount = rifeUnpackKernel + 1;
    net.rawWeights.resize(bytes / 4);
    std::ifstream input(binary, std::ios::binary);
    valid(bool(input.read(reinterpret_cast<char *>(net.rawWeights.data()), std::streamsize(bytes))));

    int align = 32;
    bool reusePackedInput = false, pairConv = false, carry = false;
    const auto hash = sha256({reinterpret_cast<const char *>(net.rawWeights.data()), size_t(bytes)});
    std::vector<int> channels{192, 128, 64, 32};
    if (cfg.model == "rife-v4.22-lite") {
        if (hash == "2C23315E5CFACB7A59BF6BEC9ED1788733D6B8C518C97DA0C4F226AD649E0CEB" && dxCandidate(cfg)) {
            reusePackedInput = !cfg.plusOptimizations;
            pairConv = experiment(L"CHIHAYA_RIFE422_PAIR");
            carry = experiment(L"CHIHAYA_RIFE422_CARRY");
        }
    } else if (cfg.model == "rife-v4.26") {
        if (hash == "AB32E5855388C3CFDE0259C58F8B37476FC7B267C27358247235E3B8D6C66B1D" && dxCandidate(cfg)) {
            reusePackedInput = !cfg.plusOptimizations;
            pairConv = experiment(L"CHIHAYA_RIFE426_PAIR");
            carry = experiment(L"CHIHAYA_RIFE426_CARRY");
        }
        align = 64;
        channels = {192, 128, 96, 64, 32};
        valid(manifest.at("blocks").size() == channels.size());
    }
    int target = 736;
    if (cfg.fast) {
        target = 544;
    }
    if (cfg.internal == 1) {
        target = height;
        if (std::max(width, height) > 1920) {
            target = int(std::round(height * 1920.0 / std::max(width, height)));
        }
    } else if (cfg.internal == 128 || cfg.internal == 192 || cfg.internal == 240 || cfg.internal == 288 ||
               cfg.internal == 360 || cfg.internal == 480 || cfg.internal == 600 || cfg.internal == 800) {
        target = cfg.internal;
    }
    double ratio = std::clamp(double(target) / height, 0.05, 1.0);
    auto aligned = [&](int size) {
        return std::max(64, (int(std::round(size * ratio)) + align / 2) / align * align);
    };
    const int w = aligned(width), h = aligned(height);
    net.width = w;
    net.height = h;
    net.passes = int(channels.size());
    // 地址单位为四通道 FP16。两个卷积工作区各最多一张图，打包输入与反卷积输出不同时存活。
    valid(int64_t(w) * h * 17 * 2 <= (1 << 27));
    const int n = w * h, flow = n * 4, mask = n * 5, a = n * 8, b = n * 9, temp = n * 10;
    // conv0.0 读完打包输入才由 conv0.1 写 b。末层反卷积仍需读 b，输出保留在 temp。
    int packed = temp;
    if (reusePackedInput) {
        packed = b;
    }
    net.arenaBytes = (packed + 7 * n) * 8;
    net.plan.reserve(9 + 13 * net.passes);
    auto emit = [&](int shaderId, Args p, int z = 1) {
        Dispatch step{shaderId, (p.w + 7) / 8, (p.h + 7) / 8, z, {}, p};
        // 相邻两列一起计算，奇数宽和反卷积仍用原有单像素方案。
        if (pairConv && shaderId == rifeConvKernel && p.stride == 1 && p.w % 2 == 0) {
            step.candidate = rifePairKernel;
        }
        if (d) {
            step.args = buffer(d, sizeof p, D3D11_BIND_CONSTANT_BUFFER, &p);
        }
        net.plan.push_back(std::move(step));
    };
    auto conv = [&](const std::string &key, int src, int dst, int x, int y, int in, int out, int stride,
                    bool residual = false) {
        const auto &layer = manifest.at("layers").at(key);
        Args p;
        p.a = src;
        p.dst = dst;
        p.iw = x;
        p.ih = y;
        p.channels = in;
        p.count = out;
        p.stride = stride;
        p.param = residual;
        int taps = 9, groups = out;
        if (stride < 0) {
            taps = 16;
            p.w = x * -stride;
            p.h = y * -stride;
            if (stride == -4) {
                groups *= 4;
            }
        } else {
            p.w = x / stride;
            p.h = y / stride;
        }
        auto address = [&](const char *field, const char *length, unsigned expected) {
            auto base = layer.at(field).get<uint64_t>();
            valid(base % 16 == 0 && base <= bytes && expected <= bytes - base && layer.at(length) == expected);
            return int(base / 16);
        };
        p.kernel = address("w_offset", "w_bytes", groups * taps * in * 32);
        p.bias = address("b_offset", "b_bytes", groups * 16);
        emit(rifeConvKernel, p, out);
    };
    Args image;
    image.w = w;
    image.h = h;
    emit(rifeInputKernel, image);
    for (int i = 0; i < 2; ++i) {
        conv("encode.cnn0", i * n, a, w, h, 1, 4, 2);
        conv("encode.cnn1", a, b, w / 2, h / 2, 4, 4, 1);
        conv("encode.cnn2", b, a, w / 2, h / 2, 4, 4, 1);
        conv("encode.cnn3", a, (i + 2) * n, w / 2, h / 2, 4, 1, -2);
    }
    net.phaseStart = int(net.plan.size());
    if (carry) {
        // B 编码保存在 [3n,4n)，细化层从 4n 起写。下一对输入先复制到 [2n,3n)，
        // 再执行新的 B 编码。前一对无输出或历史已重置时，仍由 plan 完整编码 A、B。
        net.carried.resize(5);
        net.carried[0] = net.plan.front();
        net.carried[0].shader = rifeCarryKernel;
        net.kernelCount = rifeCarryKernel + 1;
    }
    for (int i = 0; i < net.passes; ++i) {
        int scale = 1 << (net.passes - i - 1);
        int x = w / scale, y = h / scale, groups = channels[i] / 4;
        if (manifest.contains("blocks")) {
            const auto &block = manifest.at("blocks").at(i);
            valid(block.at("channels") == channels[i] && block.at("scale") == scale);
        }
        Args p;
        p.w = x;
        p.h = y;
        p.iw = w;
        p.ih = h;
        p.dst = packed;
        p.a = flow;
        p.b = mask;
        p.scale = float(scale);
        p.channels = 4;
        if (i) {
            p.channels = 7;
        }
        emit(rifePackKernel, p);
        std::string prefix = "block" + std::to_string(i) + ".";
        conv(prefix + "conv0.0", packed, a, x, y, p.channels, groups / 2, 2);
        conv(prefix + "conv0.1", a, b, x / 2, y / 2, groups / 2, groups, 2);
        int src = b, dst = a;
        for (int j = 0; j < 8; ++j) {
            conv(prefix + "res." + std::to_string(j), src, dst, x / 4, y / 4, groups, groups, 1, true);
            std::swap(src, dst);
        }
        conv(prefix + "lastconv", src, temp, x / 4, y / 4, groups, 4, -4);
        p.dst = temp;
        std::swap(p.w, p.iw);
        std::swap(p.h, p.ih);
        emit(rifeUnpackKernel, p);
    }
    selectKernel(net, convolutionMode(cfg));
    net.render.w = width;
    net.render.h = height;
    net.render.iw = w;
    net.render.ih = h;
    net.render.a = flow;
    net.render.b = mask;
    return net;
}

// F(2,3) 的 G g G^T。每个 3x3 核转成 4x4，仍按四输出通道打包。
// 保留原权重，热切换回普通卷积时无需重新上传或改写常量。
static int packWinograd(std::vector<float> &weights, int base, int inputs, int outputs) {
    const int start = int(weights.size()) / 4;
    const int groups = (outputs + 3) / 4;
    valid(weights.size() + size_t(groups) * inputs * 64 <= 16 * 1024 * 1024);
    weights.resize(weights.size() + size_t(groups) * inputs * 64);
    auto transform = [](float a, float b, float c) {
        return std::array<float, 4>{a, (a + b + c) * .5f, (a - b + c) * .5f, c};
    };
    for (int i = 0; i < groups * inputs; ++i) {
        for (int k = 0; k < 4; ++k) {
            std::array<float, 4> rows[3];
            for (int y = 0; y < 3; ++y) {
                const int src = (base + i * 9 + y * 3) * 4 + k;
                rows[y] = transform(weights[src], weights[src + 4], weights[src + 8]);
            }
            for (int x = 0; x < 4; ++x) {
                auto column = transform(rows[0][x], rows[1][x], rows[2][x]);
                for (int y = 0; y < 4; ++y) {
                    weights[(start + i * 16 + y * 4 + x) * 4 + k] = column[y];
                }
            }
        }
    }
    return start;
}

// R3 末级横向 F(4,3) 的 Gg，每个输出组按输入通道、核行、变换分量排列。
// 纵向仍是三行点积，保留原始权重供普通模式和不匹配的层使用。
static int packR3Row4(std::vector<float> &weights, int base, int inputs, int outputs) {
    const int start = int(weights.size()) / 4;
    const int rows = outputs / 4 * inputs * 3;
    valid(weights.size() + size_t(rows) * 24 <= 16 * 1024 * 1024);
    weights.resize(weights.size() + size_t(rows) * 24);
    for (int i = 0; i < rows; ++i) {
        for (int lane = 0; lane < 4; ++lane) {
            const int src = (base + i * 3) * 4 + lane;
            const float a = weights[src], b = weights[src + 4], c = weights[src + 8];
            const std::array<float, 6> g{a * .25f, -(a + b + c) / 6.f, -(a - b + c) / 6.f,
                                         (a + 2 * b + 4 * c) / 24.f, (a - 2 * b + 4 * c) / 24.f, c};
            for (int j = 0; j < 6; ++j) {
                weights[(start + i * 6 + j) * 4 + lane] = g[j];
            }
        }
    }
    return start;
}

// 校验实际参与建图的字节，避免重读文件时恰好遇到模型更新。
static Json readDraftJson(const fs::path &path, std::string &hash) {
    auto size = fs::file_size(path);
    valid(size < 1024 * 1024);
    std::string data(size, '\0');
    std::ifstream input(path, std::ios::binary);
    valid(bool(input.read(data.data(), std::streamsize(size))));
    hash = sha256(data);
    return Json::parse(data);
}

static int draftFsfgMode(const Config &cfg, std::string_view raw, const std::string &graphHash,
                         const std::string &manifestHash) {
    int model = 0;
    if (cfg.model == "fsfg-lite") {
        if (sha256(raw) == "50B8F939136218649D5FD876FBB2D656529AADC1AEA6A6EB31DD86A35CDAA488" &&
            graphHash == "DB52A0BC7EFD62FB97735815DD8D0E8609C81EE342A9BF2583FC1C07738F8E5F" &&
            manifestHash == "D2B113F20F54D0B96834737F0B2AB612AABBA320BDD14CC2AAEFA5EA70467161") {
            model = 1;
        }
    } else if (cfg.model == "fsfg-base") {
        if (sha256(raw) == "8E31A2B9B16C6C2A0DC1A5C78BD37ABE0F18E4529288DBC4FCF214E27C5EA78C" &&
            graphHash == "AF88832FBA64386492A8559FC6B6D4D5486677D958DEB87A4F4B7FF8D8FD9835" &&
            manifestHash == "9D20259B14C328FC857668DD207C536B6BB74BF6C091E45583019A437AE4533E") {
            model = 2;
        }
    } else if (cfg.model == "fsfg-pro") {
        if (sha256(raw) == "C74702BAB39A9C66FAA2A6A9D6960DEC6257C0C3C7FD3B1A09F8725259F7AD16" &&
            graphHash == "D79AC2B424E6A6C33C2076C3E06EAAF9528B461C9B3266DA038584F4FCBC342F" &&
            manifestHash == "F5412D6D37DFFA81B7D0FEA8C95B8902A756A8A40B5C74FA9D7E5EA25A59C17A") {
            model = 3;
        }
    }
    if (!model) {
        return 0;
    }
    if (cfg.renderer == "dx11") {
        return 10 + model;
    } else if (cfg.renderer == "dx11-enhanced") {
        return 20 + model;
    } else if (cfg.renderer == "dx12") {
        return 30 + model;
    }
    return 0;
}

static Network flyHighGraph(ID3D11Device *d, int width, int height, const Config &cfg, fs::path path,
                            const DXGI_ADAPTER_DESC1 *gpu) {
    const bool flux = isFsfg(cfg.model);
    const bool baseR3 = cfg.model == "fsfg-base";
    if (flux || cfg.model == "flyhighfg2" || cfg.model == "flyhighfg2s") {
        path /= cfg.model;
    }
    std::string graphHash, manifestHash;
    bool draft = false;
    if (cfg.implementationStandard == 2147483647 && cfg.fg && !cfg.frayxel && !cfg.fsrGenerate) {
        if (cfg.model == "fsfg-lite") {
            draft = true;
        } else if (cfg.model == "fsfg-base") {
            draft = true;
        } else if (cfg.model == "fsfg-pro") {
            draft = true;
        }
    }
    Json graph;
    if (draft) {
        graph = readDraftJson(path / "graph.json", graphHash);
    } else {
        graph = readJson(path / "graph.json");
    }
    Json manifest;
    auto binary = path / "flyhighfg.bin";
    int n = 0;
    if (flux) {
        if (draft) {
            manifest = readDraftJson(path / "manifest.json", manifestHash);
        } else {
            manifest = readJson(path / "manifest.json");
        }
        binary = path / "motion.bin";
        valid(manifest.at("meta").at("model") == cfg.model);
        if (baseR3) {
            valid(manifest.at("meta").at("train_step") == 29988);
            n = 677480;
        } else if (cfg.model == "fsfg-lite") {
            valid(manifest.at("meta").at("train_step") == 20000);
            n = 217496;
        } else if (cfg.model == "fsfg-pro") {
            // Pro R3 保留独立权重校验，暂不启用 Base/Lite 的性能候选。
            valid(manifest.at("meta").at("train_step") == 45000);
            n = 1617328;
        }
    } else {
        manifest = readJson(path / "flyhighfg.json");
        valid(graph.at("meta").at("model") == manifest.at("meta").at("model"));
        n = manifest.at("meta").at("n_params");
    }
    auto &tensors = manifest.at("tensors");
    valid(n > 0 && n < 4000000 && fs::file_size(binary) == 2ull * n);
    std::vector<unsigned short> half(n);
    std::ifstream input(binary, std::ios::binary);
    valid(bool(input.read(reinterpret_cast<char *>(half.data()), 2ll * n)));
    std::vector<float> weights(n);
    for (int i = 0; i < n; ++i) {
        weights[i] = DirectX::PackedVector::XMConvertHalfToFloat(half[i]);
    }

    Network net;
    weights.resize((n + 3) & ~3);
    // 同一采样点的四个输出通道权重只需一次对齐读取。编码器和各轮细化共享打包结果。
    std::map<std::tuple<int, int, int>, int> packed;
    auto packKernel = [&](int start, int inputs, int outputs) {
        auto key = std::tuple(start, inputs, outputs);
        if (auto it = packed.find(key); it != packed.end()) {
            return it->second;
        }
        int base = int(weights.size()) / 4;
        int taps = 9 * inputs;
        valid(weights.size() + size_t((outputs + 3) & ~3) * taps <= 16 * 1024 * 1024);
        for (int c = 0; c < outputs; c += 4) {
            for (int i = 0; i < taps; ++i) {
                for (int k = 0; k < 4; ++k) {
                    float weight = 0;
                    if (c + k < outputs) {
                        weight = weights[start + (c + k) * taps + i];
                    }
                    weights.push_back(weight);
                }
            }
        }
        packed.emplace(key, base);
        return base;
    };
    auto [w, h] = motionSize(width, height, cfg.fast, cfg.internal);
    if (!w) {
        w = width;
        h = height;
        if (std::max(w, h) > 960 && h > 480) {
            std::tie(w, h) = motionSize(width, height, false, 480);
        }
    }
    valid(w > 0 && h > 0 && w <= 16384 && h <= 16384);
    int pw = (w + 31) / 32 * 32, ph = (h + 31) / 32 * 32;
    int passes = cfg.passes;
    if (passes <= 0) {
        passes = 1;
        if (!cfg.fast) {
            passes = manifest.at("meta").at("default_K").get<int>();
        }
    }
    valid(passes >= 1 && passes <= 3);
    net.model = manifest.at("meta").at("model").get<std::string>();
    net.width = w;
    net.height = h;
    net.passes = passes;
    // FG2 v3 的精确路径也预测中点。等渲染时再投影到 t，提前乘一次会缩短四分之一相位的位移。
    const bool middleHead = std::ranges::any_of(graph.at("ops"), [](const Json &op) {
        return op.value("phase", "") == "middle";
    });
    net.linear = cfg.linear || (middleHead && !cfg.fast);

    // 一次性展开 K 轮细化。切片和复制仅创建视图，其余算子分配独立的逻辑地址，
    // 使 GPU 能在更新光流时继续读取旧值。
    std::vector<Json> ops;
    for (auto &op : graph.at("ops")) {
        if (op.at("op") == "repeat") {
            for (int i = 0; i < passes; ++i) {
                for (auto &body : op.at("body")) {
                    ops.push_back(body);
                }
            }
        } else {
            ops.push_back(op);
        }
        valid(ops.size() <= 512);
    }
    // R3 的可见度固定为 [v, 0, -10000]，残差全零。只在图尾完整匹配时省去五张常数平面。
    bool compact = false;
    if (baseR3 && cfg.plusOptimizations && ops.size() >= 5 && ops.back().at("op") == "render_pix") {
        const auto *tail = ops.data() + ops.size() - 5;
        compact = tail[0].at("op") == "zeros_like" && tail[0].at("out") == Json{"x89"} &&
                  tail[1].at("op") == "fill_t" && tail[1].at("out") == Json{"x90"} && tail[1].at("value") == -10000 &&
                  tail[2].at("op") == "concat" && tail[2].at("in") == Json{"x86", "x89", "x90"} &&
                  tail[2].at("out") == Json{"vis_tq"} && tail[3].at("op") == "zeros" &&
                  tail[3].at("out") == Json{"R_t"} && tail[3].at("ch") == 3;
        if (compact) {
            ops.erase(ops.end() - 5, ops.end() - 1);
        }
    }
    const std::string_view raw(reinterpret_cast<const char *>(half.data()), 2ull * n);
    if (draft) {
        net.draftFsfg = draftFsfgMode(cfg, raw, graphHash, manifestHash);
        if (cfg.model == "fsfg-lite" && net.draftFsfg == 21) {
            if (d && cfg.renderer == "dx11-enhanced" && !cfg.plusOptimizations && cfg.fast && cfg.pin &&
                cfg.factor == 4 && !cfg.pacer && !cfg.adaptive && !cfg.hdr && !cfg.autotune &&
                experiment(L"CHIHAYA_LITE_PIN_PAIRS")) {
                net.pinWords = width * height + ((width + 15) / 16) * ((height + 15) / 16);
                auto pin = buffer(d, net.pinWords * 4, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
                check(d->CreateUnorderedAccessView(pin.get(), nullptr, net.pinOutput.put()));
                check(d->CreateShaderResourceView(pin.get(), nullptr, net.pinInput.put()));
                auto cs = shader("litePinStats");
                check(d->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, net.pinStats.put()));
            }
        }
        if (net.draftFsfg && cfg.fast && cfg.staticHud && !cfg.nativeHdr &&
            experiment(L"CHIHAYA_FSFG_HUD_BITS")) {
            net.hudWords = 7 * ((width + 31) / 32) * height;
        }
    }
    int fg2Render = 0;
    if (cfg.model == "flyhighfg2") {
        if (cfg.implementationStandard == 2147483647 && cfg.renderer == "dx11-enhanced" && !cfg.autotune &&
            cfg.fast && net.linear && cfg.factor == 4 && passes == 1 && !cfg.hdr && !cfg.nativeHdr &&
            !cfg.crosswind && !cfg.vernier && !cfg.contrail && !cfg.staticHud && !cfg.pin &&
            !cfg.decisive && !cfg.coherent && cfg.regions.empty() &&
            gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 1280 && height == 720 && w == 424 && h == 240) {
            if (sha256(raw) == "C17D9BAECFEEC664607677CEA5F69FF2D6400D68D8AF4BB8FA0137853DC14E67" &&
                fileHash(path / "graph.json") == "21773EE4DD02F81D8D1EDAE806E7032462EF53F4A842B95170FFCBB1ED7ECA71" &&
                fileHash(path / "flyhighfg.json") == "AEA723F2587EE531F4BC643FEA47B7B96EA0815D8739ED74DA6B1C612EFB0EA6") {
                // 新份额图改变 softmax 与插值的先后次序，只在预览和独立实验开关下使用。
                if (!cfg.plusOptimizations && experiment(L"CHIHAYA_FG2_PACK_NORMAL")) {
                    fg2Render = 1;
                }
                if (cfg.plusOptimizations && experiment(L"CHIHAYA_FG2_PACK_PLUS")) {
                    fg2Render = 2;
                }
                if (!cfg.plusOptimizations && experiment(L"CHIHAYA_FG2_PACK_TWO_NORMAL")) {
                    fg2Render = 3;
                }
                if (cfg.plusOptimizations && experiment(L"CHIHAYA_FG2_PACK_TWO_PLUS")) {
                    fg2Render = 4;
                }
            }
        }
    }
    bool r3Default = false;
    bool knownR3 = false;
    if (cfg.model == "fsfg-base") {
        if (cfg.renderer == "dx12" && dxCandidate(cfg)) {
            knownR3 = sha256(raw) == "8E31A2B9B16C6C2A0DC1A5C78BD37ABE0F18E4529288DBC4FCF214E27C5EA78C";
            // 只对实测的 RTX 5070 与内部尺寸启用整套分派。显式实验值（包括 0）
            // 沿用手工组合，普通与 Plus 的分块选择互不影响。
            auto specified = [](const wchar_t *name) {
                return GetEnvironmentVariableW(name, nullptr, 0) != 0;
            };
            if (knownR3 && gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
                width == 1280 && height == 720 && w == 424 && h == 240 && cfg.factor == 2 &&
                cfg.fast && net.linear && passes == 1 && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
                !specified(L"CHIHAYA_R3_ADD5") && !specified(L"CHIHAYA_R3_WINOGRAD")) {
                if (cfg.plusOptimizations) {
                    r3Default = compact && !specified(L"CHIHAYA_R3_PLUS_TILE") && !specified(L"CHIHAYA_R3_REFINE") &&
                                !specified(L"CHIHAYA_R3_PYRAMID") && !specified(L"CHIHAYA_R3_HEAD5") &&
                                !specified(L"CHIHAYA_R3_ROW4");
                } else {
                    r3Default = !specified(L"CHIHAYA_R3_TILE") && !specified(L"CHIHAYA_R3_UNIT2") &&
                                !specified(L"CHIHAYA_R3_SHARE");
                }
            }
        }
        // 前三级仍对完整输入作运动估计。只替换 R3 最后一次增量解码，保留上一级的
        // 四通道光流、单通道可见度和原图两帧。HDR 未校准颜色误差，仍走原图。
        if (compact && knownR3 && h >= 128 && h <= 800 &&
            !cfg.nativeHdr && !cfg.contrail && (r3Default || experiment(L"CHIHAYA_R3_REFINE")) &&
            ops.size() == 90 && ops[65].at("out") == Json{"x65"} && ops[65].at("in") == Json{"x50", "x63"} &&
            ops[66].at("out") == Json{"x66"} && ops[66].at("in") == Json{"x51", "x64"} &&
            ops[69].at("in") == Json{"x65"} && ops[71].at("in") == Json{"x66"} &&
            ops[82].at("w") == Json{"decoder.3.head.weight", "decoder.3.head.bias"} &&
            ops[88].at("out") == Json{"flow_tq"} && ops[89].at("in") == Json{"A", "B", "flow_tq", "vis_tq", "R_t"}) {
            net.r3Refine = true;
            ops.resize(67);
        } else if (cfg.plusOptimizations) {
            r3Default = false;
        }
    }
    bool pro720Plus = false;
    if (cfg.model == "fsfg-pro" && cfg.plusOptimizations && cfg.renderer != "vulkan" &&
        cfg.factor == 2 && !cfg.autotune && gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
        width == 1280 && height == 720 && w == 424 && h == 240 && passes == 1 &&
        cfg.fast && net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail && cfg.staticHud &&
        cfg.anchor == "contours" && experiment(L"CHIHAYA_PRO_720P_PLUS") && ops.size() == 98 &&
        sha256(raw) == "C74702BAB39A9C66FAA2A6A9D6960DEC6257C0C3C7FD3B1A09F8725259F7AD16" &&
        sha256(graph.dump()) == "37FE94F29898D7E07A5194E20F52AA37D8DFF3341C65D796D71865B00DD3F9AC" &&
        sha256(manifest.dump()) == "86388C18286349EC5CD3B934AB620621424DE1C06CF77630EF06EE58092BD836") {
        // 先在建图阶段裁掉无用的图尾通道，供后续安全检查识别三个上采样输入。
        ops.erase(ops.begin() + 93, ops.begin() + 97);
        ops.erase(ops.begin() + 91);
        compact = true;
        net.r3Head5 = true;
        pro720Plus = true;
    }
    // R3 最后一层的 x82[5:13] 只生成未使用的 x87。严格匹配剩余消费者，
    // 在配对性能验证完成之前，仅允许显式选择这个候选。
    if (compact && !net.r3Refine && !net.r3Head5 && cfg.renderer != "vulkan" && ops.size() >= 8 &&
        experiment(L"CHIHAYA_R3_HEAD5")) {
        auto head = ops.end() - 8;
        net.r3Head5 = head[0].at("op") == "conv2d" && head[0].at("out") == Json{"x82"} &&
                head[0].at("w") == Json{"decoder.3.head.weight", "decoder.3.head.bias"} &&
                tensors.at("decoder.3.head.weight").at("shape") == Json{13, 32, 3, 3} &&
                head[1].at("op") == "slice" && head[1].at("in") == Json{"x82"} && head[1].at("b") == 4 &&
                head[2].at("op") == "slice" && head[2].at("in") == Json{"x82"} && head[2].at("b") == 5 &&
                head[3].at("in") == Json{"x70", "x83"} && head[4].at("in") == Json{"x71", "x84"} &&
                head[5].at("op") == "slice" && head[5].at("in") == Json{"x82"} && head[5].at("out") == Json{"x87"} &&
                head[5].at("a") == 5 && head[5].at("b") == 13 && head[6].at("in") == Json{"x85"} &&
                head[7].at("in") == Json{"A", "B", "flow_tq", "vis_tq", "R_t"};
        if (net.r3Head5) {
            ops.erase(head + 5);
        }
    }
    const bool add5 = baseR3 && cfg.renderer == "dx12" && (r3Default || experiment(L"CHIHAYA_R3_ADD5"));
    std::set<std::string> scaledFlows;
    if (compact && (r3Default || experiment(L"CHIHAYA_R3_PYRAMID") ||
                    (pro720Plus && experiment(L"CHIHAYA_PRO_720P_FLOW")))) {
        scaledFlows = r3ScaledFlows(ops, h, cfg, net.linear, add5);
    }
    std::map<std::string, Tensor> env;
    struct Block {
        int size, alias = -1, physical = 0;
    };
    std::map<int, Block> blocks;
    int used = 0;
    auto allocate = [&](int x, int y, int c) {
        valid(x > 0 && y > 0 && x <= 16384 && y <= 16384 && c > 0 && c <= 512);
        int64_t next = used + int64_t(x) * y * c;
        valid(next <= 128 * 1024 * 1024);
        Tensor out{used, x, y, c};
        blocks.emplace(used, Block{x * y * c});
        used = int(next);
        return out;
    };
    bool litePair = false, winograd = false, r3Row4 = false;
    int liteCo8 = 0;
    int liteSpatial = 0;
    int baseX8 = 0;
    int liteEnhanced = 0;
    int liteDx12 = 0;
    int baseDirectLds = 0;
    int baseDirectLds2d = 0;
    int baseDirectLdsRows = 0;
    int baseBlock = 0;
    int proDirectLds2d = 0;
    if (cfg.model == "fsfg-lite") {
        litePair = dxCandidate(cfg) && experiment(L"CHIHAYA_LITE_PAIR") &&
                   sha256(raw) == "50B8F939136218649D5FD876FBB2D656529AADC1AEA6A6EB31DD86A35CDAA488";
        if (!cfg.plusOptimizations && !litePair && cfg.implementationStandard == 2147483647 &&
            cfg.renderer == "dx12" && cfg.factor == 2 && !cfg.autotune &&
            !cfg.adaptive && !cfg.pacer && gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 1280 && height == 720 && w == 424 && h == 240 && passes == 1 &&
            cfg.fast && net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
            cfg.staticHud && cfg.anchor == "contours" && experiment(L"CHIHAYA_LITE_DX12_SPATIAL") &&
            sha256(raw) == "50B8F939136218649D5FD876FBB2D656529AADC1AEA6A6EB31DD86A35CDAA488" &&
            fileHash(path / "graph.json") == "DB52A0BC7EFD62FB97735815DD8D0E8609C81EE342A9BF2583FC1C07738F8E5F" &&
            fileHash(path / "manifest.json") == "D2B113F20F54D0B96834737F0B2AB612AABBA320BDD14CC2AAEFA5EA70467161") {
            // 单独的 DX12 管线编号，只复用数学函数；不修改已通过的 DX11 或 Plus 路径。
            liteDx12 = 1;
        }
        if (!cfg.plusOptimizations && !litePair && cfg.implementationStandard == 2147483647 &&
            cfg.renderer == "dx11-enhanced" && cfg.factor == 2 && !cfg.autotune &&
            !cfg.adaptive && !cfg.pacer && gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 1280 && height == 720 && w == 424 && h == 240 && passes == 1 &&
            cfg.fast && net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
            cfg.staticHud && cfg.anchor == "contours" && experiment(L"CHIHAYA_LITE_ENHANCED_SPATIAL") &&
            sha256(raw) == "50B8F939136218649D5FD876FBB2D656529AADC1AEA6A6EB31DD86A35CDAA488" &&
            fileHash(path / "graph.json") == "DB52A0BC7EFD62FB97735815DD8D0E8609C81EE342A9BF2583FC1C07738F8E5F" &&
            fileHash(path / "manifest.json") == "D2B113F20F54D0B96834737F0B2AB612AABBA320BDD14CC2AAEFA5EA70467161") {
            // 单独核实 Enhanced 组合，不扩展已达标 DX11 的准入或重用其管线。
            liteEnhanced = 1;
        }
        if (!cfg.plusOptimizations && !litePair &&
            cfg.implementationStandard == 2147483647 && cfg.renderer == "dx11" &&
            cfg.factor == 2 && !cfg.autotune && gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 1280 && height == 720 && w == 424 && h == 240 && passes == 1 &&
            cfg.fast && net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
            cfg.staticHud && cfg.anchor == "contours" && experiment(L"CHIHAYA_LITE_DX11_CO8") &&
            sha256(raw) == "50B8F939136218649D5FD876FBB2D656529AADC1AEA6A6EB31DD86A35CDAA488" &&
            fileHash(path / "graph.json") == "DB52A0BC7EFD62FB97735815DD8D0E8609C81EE342A9BF2583FC1C07738F8E5F" &&
            fileHash(path / "manifest.json") == "D2B113F20F54D0B96834737F0B2AB612AABBA320BDD14CC2AAEFA5EA70467161") {
            // 默认关闭。输入供八个输出通道复用，原图和旧卷积入口保留。
            liteCo8 = 1;
        }
        if (!cfg.plusOptimizations && !litePair && !experiment(L"CHIHAYA_LITE_DX11_CO8") &&
            cfg.implementationStandard == 2147483647 && cfg.renderer == "dx11" &&
            cfg.factor == 2 && !cfg.autotune && gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 1280 && height == 720 && w == 424 && h == 240 && passes == 1 &&
            cfg.fast && net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
            cfg.staticHud && cfg.anchor == "contours" && experiment(L"CHIHAYA_LITE_DX11_SPATIAL") &&
            sha256(raw) == "50B8F939136218649D5FD876FBB2D656529AADC1AEA6A6EB31DD86A35CDAA488" &&
            fileHash(path / "graph.json") == "DB52A0BC7EFD62FB97735815DD8D0E8609C81EE342A9BF2583FC1C07738F8E5F" &&
            fileHash(path / "manifest.json") == "D2B113F20F54D0B96834737F0B2AB612AABBA320BDD14CC2AAEFA5EA70467161") {
            // 与步长 2 候选隔离。该入口只复用步长 1 的空间邻域，不自动启用旧候选。
            liteSpatial = 1;
        }
    } else if (cfg.model == "fsfg-base") {
        // 草案普通模式独立候选，不借用 Plus、旧预排权重或其他后端的入口。
        if (cfg.implementationStandard == 2147483647 && net.draftFsfg == 12 && !cfg.plusOptimizations &&
            cfg.renderer == "dx11" && experiment(L"CHIHAYA_BASE_DX11_BLOCK_NORMAL") &&
            cfg.factor == 2 && !cfg.autotune && !cfg.adaptive && !cfg.pacer &&
            gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 1280 && height == 720 && w == 424 && h == 240 && passes == 1 &&
            cfg.fast && net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
            !cfg.crosswind && !cfg.vernier && cfg.staticHud && cfg.pin && cfg.anchor == "contours" &&
            !experiment(L"CHIHAYA_BASE_DX11_DIRECT_LDS_ROWS_NORMAL") &&
            !experiment(L"CHIHAYA_BASE_DX11_DIRECT_LDS_2D_NORMAL") &&
            !experiment(L"CHIHAYA_BASE_DX11_DIRECT_LDS_NORMAL") &&
            !experiment(L"CHIHAYA_BASE_DX11_X8_NORMAL")) {
            baseBlock = 1;
        }
        if (!cfg.plusOptimizations && cfg.implementationStandard == 2147483647 &&
            cfg.renderer == "dx11" && cfg.factor == 2 && !cfg.autotune &&
            !cfg.adaptive && !cfg.pacer && gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 1280 && height == 720 && w == 424 && h == 240 && passes == 1 &&
            cfg.fast && net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
            !cfg.crosswind && !cfg.vernier && cfg.staticHud && cfg.pin && cfg.anchor == "contours" &&
            experiment(L"CHIHAYA_BASE_DX11_DIRECT_LDS_ROWS_NORMAL") &&
            !experiment(L"CHIHAYA_BASE_DX11_DIRECT_LDS_2D_NORMAL") &&
            !experiment(L"CHIHAYA_BASE_DX11_DIRECT_LDS_NORMAL") &&
            !experiment(L"CHIHAYA_BASE_DX11_X8_NORMAL") &&
            sha256(raw) == "8E31A2B9B16C6C2A0DC1A5C78BD37ABE0F18E4529288DBC4FCF214E27C5EA78C" &&
            fileHash(path / "graph.json") == "AF88832FBA64386492A8559FC6B6D4D5486677D958DEB87A4F4B7FF8D8FD9835" &&
            fileHash(path / "manifest.json") == "9D20259B14C328FC857668DD207C536B6BB74BF6C091E45583019A437AE4533E") {
            // 逐行加载免除 patch 除模，旧二维及一维候选保持独立可选。
            baseDirectLdsRows = 1;
        }
        if (!cfg.plusOptimizations && cfg.implementationStandard == 2147483647 &&
            cfg.renderer == "dx11" && cfg.factor == 2 && !cfg.autotune &&
            !cfg.adaptive && !cfg.pacer && gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 1280 && height == 720 && w == 424 && h == 240 && passes == 1 &&
            cfg.fast && net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
            !cfg.crosswind && !cfg.vernier && cfg.staticHud && cfg.pin && cfg.anchor == "contours" &&
            experiment(L"CHIHAYA_BASE_DX11_DIRECT_LDS_2D_NORMAL") &&
            !experiment(L"CHIHAYA_BASE_DX11_DIRECT_LDS_NORMAL") &&
            !experiment(L"CHIHAYA_BASE_DX11_X8_NORMAL") &&
            sha256(raw) == "8E31A2B9B16C6C2A0DC1A5C78BD37ABE0F18E4529288DBC4FCF214E27C5EA78C" &&
            fileHash(path / "graph.json") == "AF88832FBA64386492A8559FC6B6D4D5486677D958DEB87A4F4B7FF8D8FD9835" &&
            fileHash(path / "manifest.json") == "9D20259B14C328FC857668DD207C536B6BB74BF6C091E45583019A437AE4533E") {
            // 二维 patch 独立于一维候选，仅此未达标组合准入。
            baseDirectLds2d = 1;
        }
        if (!cfg.plusOptimizations && cfg.implementationStandard == 2147483647 &&
            cfg.renderer == "dx11" && cfg.factor == 2 && !cfg.autotune &&
            !cfg.adaptive && !cfg.pacer && gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 1280 && height == 720 && w == 424 && h == 240 && passes == 1 &&
            cfg.fast && net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
            !cfg.crosswind && !cfg.vernier && cfg.staticHud && cfg.pin && cfg.anchor == "contours" &&
            experiment(L"CHIHAYA_BASE_DX11_DIRECT_LDS_NORMAL") &&
            !experiment(L"CHIHAYA_BASE_DX11_X8_NORMAL") &&
            sha256(raw) == "8E31A2B9B16C6C2A0DC1A5C78BD37ABE0F18E4529288DBC4FCF214E27C5EA78C" &&
            fileHash(path / "graph.json") == "AF88832FBA64386492A8559FC6B6D4D5486677D958DEB87A4F4B7FF8D8FD9835" &&
            fileHash(path / "manifest.json") == "9D20259B14C328FC857668DD207C536B6BB74BF6C091E45583019A437AE4533E") {
            // 新 pack 独立附加，原权重和已达标 DX12 都保留。
            baseDirectLds = 1;
        }
        if (!cfg.plusOptimizations && cfg.implementationStandard == 2147483647 &&
            cfg.renderer == "dx11" && cfg.factor == 2 && !cfg.autotune &&
            !cfg.adaptive && !cfg.pacer && gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 1280 && height == 720 && w == 424 && h == 240 && passes == 1 &&
            cfg.fast && net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
            !cfg.crosswind && !cfg.vernier && cfg.staticHud && cfg.pin && cfg.anchor == "contours" &&
            experiment(L"CHIHAYA_BASE_DX11_X8_NORMAL") &&
            sha256(raw) == "8E31A2B9B16C6C2A0DC1A5C78BD37ABE0F18E4529288DBC4FCF214E27C5EA78C" &&
            fileHash(path / "graph.json") == "AF88832FBA64386492A8559FC6B6D4D5486677D958DEB87A4F4B7FF8D8FD9835" &&
            fileHash(path / "manifest.json") == "9D20259B14C328FC857668DD207C536B6BB74BF6C091E45583019A437AE4533E") {
            // 只给未达标的普通 DX11 选择新核；DX12 保持保护，Plus 本轮不改。
            baseX8 = 1;
        }
        if (dxCandidate(cfg) && h >= 128 && h <= 800) {
            const bool row4 = cfg.plusOptimizations && cfg.renderer == "dx12" && experiment(L"CHIHAYA_R3_ROW4");
            const bool tile2 = experiment(L"CHIHAYA_R3_WINOGRAD");
            if ((row4 || tile2) && sha256(raw) == "8E31A2B9B16C6C2A0DC1A5C78BD37ABE0F18E4529288DBC4FCF214E27C5EA78C") {
                r3Row4 = row4;
                winograd = tile2;
            }
        }
    }
    std::map<int, int> transformed;
    std::map<std::array<int, 5>, int> directWeights;
    bool dualRow = false;
    int tileR3 = 0;
    if (cfg.model == "fsfg-base") {
        const wchar_t *tileKey = L"CHIHAYA_R3_ENHANCED_192_NORMAL_TILE";
        if (cfg.plusOptimizations) {
            tileKey = L"CHIHAYA_R3_ENHANCED_192_TILE";
        }
        if (cfg.renderer == "dx11-enhanced" && cfg.factor == 2 && !cfg.autotune &&
            gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 1280 && height == 720 && w == 344 && h == 192 && cfg.fast && net.linear &&
            passes == 1 && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail && cfg.staticHud && cfg.anchor == "contours" &&
            experiment(tileKey) &&
            sha256(raw) == "8E31A2B9B16C6C2A0DC1A5C78BD37ABE0F18E4529288DBC4FCF214E27C5EA78C") {
            // 只复用已有的卷积分块，不改写这两个模式各自的图。
            tileR3 = 3;
            net.r3EnhancedTile = true;
        } else if (r3Default) {
            tileR3 = 3;
        } else if (knownR3) {
            const bool unit = !cfg.plusOptimizations && experiment(L"CHIHAYA_R3_UNIT2");
            const wchar_t *key = L"CHIHAYA_R3_TILE";
            if (cfg.plusOptimizations) {
                key = L"CHIHAYA_R3_PLUS_TILE";
            }
            wchar_t option[2]{};
            const bool tile = h >= 128 && h <= 800 && GetEnvironmentVariableW(key, option, 2) == 1 &&
                              (option[0] == L'1' || option[0] == L'2' || option[0] == L'3');
            dualRow = unit;
            if (tile) {
                tileR3 = option[0] - L'0';
            }
        }
    }
    if (cfg.model == "fsfg-pro") {
        if (!cfg.plusOptimizations && cfg.implementationStandard == 2147483647 &&
            cfg.renderer == "dx12" && cfg.factor == 2 && !cfg.autotune &&
            !cfg.adaptive && !cfg.pacer && gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 1280 && height == 720 && w == 424 && h == 240 && passes == 1 &&
            cfg.fast && net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
            !cfg.crosswind && !cfg.vernier && cfg.staticHud && cfg.pin && cfg.anchor == "contours" &&
            ops.size() == 98 && experiment(L"CHIHAYA_PRO_DX12_DIRECT_LDS_2D_NORMAL") &&
            !experiment(L"CHIHAYA_PRO_720P_TILE") && !experiment(L"CHIHAYA_PRO_720P_PLUS") &&
            !experiment(L"CHIHAYA_PRO_720P_FLOW") &&
            sha256(raw) == "C74702BAB39A9C66FAA2A6A9D6960DEC6257C0C3C7FD3B1A09F8725259F7AD16" &&
            fileHash(path / "graph.json") == "D79AC2B424E6A6C33C2076C3E06EAAF9528B461C9B3266DA038584F4FCBC342F" &&
            fileHash(path / "manifest.json") == "F5412D6D37DFFA81B7D0FEA8C95B8902A756A8A40B5C74FA9D7E5EA25A59C17A") {
            // Pro 45000 独立准入，真实 ci193/co80 等形状先经单独 CPU 验证。
            proDirectLds2d = 1;
        }
        if (!cfg.plusOptimizations && cfg.renderer != "vulkan" && cfg.factor == 2 && !cfg.autotune &&
            gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 1280 && height == 720 && w == 424 && h == 240 && passes == 1 &&
            cfg.fast && net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail && cfg.staticHud &&
            cfg.anchor == "contours" && experiment(L"CHIHAYA_PRO_720P_TILE") && ops.size() == 98 &&
            sha256(raw) == "C74702BAB39A9C66FAA2A6A9D6960DEC6257C0C3C7FD3B1A09F8725259F7AD16" &&
            sha256(graph.dump()) == "37FE94F29898D7E07A5194E20F52AA37D8DFF3341C65D796D71865B00DD3F9AC" &&
            sha256(manifest.dump()) == "86388C18286349EC5CD3B934AB620621424DE1C06CF77630EF06EE58092BD836") {
            // 720p 正式路径只替换精确 Pro 权重匹配的卷积，不重排图和加法。
            tileR3 = 3;
            net.r3EnhancedTile = true;
        }
        // 仅供 DX11 短测。权重按原始 FP16 字节校验，图和清单按解析后的 JSON 校验，
        // 避免空白差异影响识别，且保证下面的算子索引、通道和权重布局全部匹配。
        if (!cfg.plusOptimizations && cfg.renderer == "dx11" && cfg.factor == 2 && !cfg.autotune &&
            gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 640 && height == 360 && w == 640 && h == 360 && passes == 1 &&
            !cfg.fast && !net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
            experiment(L"CHIHAYA_PRO_TILE") && ops.size() == 98 &&
            sha256(raw) == "C74702BAB39A9C66FAA2A6A9D6960DEC6257C0C3C7FD3B1A09F8725259F7AD16" &&
            sha256(graph.dump()) == "37FE94F29898D7E07A5194E20F52AA37D8DFF3341C65D796D71865B00DD3F9AC" &&
            sha256(manifest.dump()) == "86388C18286349EC5CD3B934AB620621424DE1C06CF77630EF06EE58092BD836") {
            // 普通模式只调整分块，不改计算图。
            tileR3 = 3;
        }
        if (cfg.plusOptimizations && cfg.renderer == "dx11" && cfg.factor == 2 && !cfg.autotune &&
            gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
            width == 640 && height == 360 && w == 640 && h == 360 && passes == 1 &&
            !cfg.fast && !net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
            experiment(L"CHIHAYA_PRO_R3_PLUS") && ops.size() == 98 &&
            sha256(raw) == "C74702BAB39A9C66FAA2A6A9D6960DEC6257C0C3C7FD3B1A09F8725259F7AD16" &&
            sha256(graph.dump()) == "37FE94F29898D7E07A5194E20F52AA37D8DFF3341C65D796D71865B00DD3F9AC" &&
            sha256(manifest.dump()) == "86388C18286349EC5CD3B934AB620621424DE1C06CF77630EF06EE58092BD836") {
            // 直接传递 x90，省去可见度常数和零残差。x86 的末 16 通道仅被无消费者的
            // x91 切片引用，删除它后，末级卷积只需计算四通道光流和一通道可见度。
            if (experiment(L"CHIHAYA_PRO_R3_FLOW_FUSION")) {
                // 精确匹配的 Pro 图中，这四个输出各自仅供一次二倍换算使用。
                // 在插值或加法末尾直接换算，消费者共享同一张光流平面。
                scaledFlows = {"x29", "x51", "x72", "x89"};
            }
            ops.erase(ops.begin() + 93, ops.begin() + 97);
            ops.erase(ops.begin() + 91);
            compact = true;
            net.r3Head5 = true;
            tileR3 = 3;
        }
        if (pro720Plus) {
            tileR3 = 3;
            net.r3EnhancedTile = true;
        }
    }
    // draftFsfg 已逐档核对原始权重、图和清单。只剪掉没有消费者的末级切片，
    // 完整保留可见度、残差和最终采样，避免触发 Pro 的 Plus 专用 r3Head5。
    int head = 0;
    size_t headNode = ops.size();
    const bool draft720 = cfg.implementationStandard == 2147483647 && cfg.factor == 2 &&
        !cfg.autotune && !cfg.adaptive && !cfg.pacer && gpu && gpu->VendorId == 0x10de &&
        gpu->DeviceId == 0x2f04 && width == 1280 && height == 720 && w == 424 && h == 240 &&
        passes == 1 && cfg.fast && net.linear && !cfg.hdr && !cfg.nativeHdr && !cfg.contrail &&
        !cfg.crosswind && !cfg.vernier && cfg.staticHud && cfg.pin && cfg.anchor == "contours";
    if (draft720) {
        if (cfg.model == "fsfg-base" && !cfg.plusOptimizations && !winograd) {
            if (cfg.renderer == "dx11" && net.draftFsfg == 12 && baseBlock == 1) {
                head = 12;
            } else if (cfg.renderer == "dx11-enhanced" && net.draftFsfg == 22 &&
                       experiment(L"CHIHAYA_BASE_ENHANCED_HEAD_NORMAL")) {
                head = 22;
            } else if (cfg.renderer == "dx12" && net.draftFsfg == 32 && r3Default &&
                       experiment(L"CHIHAYA_BASE_DX12_HEAD_NORMAL")) {
                head = 32;
            }
        } else if (cfg.model == "fsfg-pro" && !cfg.plusOptimizations && tileR3 == 0 && proDirectLds2d == 0) {
            if (cfg.renderer == "dx11" && net.draftFsfg == 13 && experiment(L"CHIHAYA_PRO_DX11_HEAD_NORMAL")) {
                head = 13;
            } else if (cfg.renderer == "dx11-enhanced" && net.draftFsfg == 23 &&
                       experiment(L"CHIHAYA_PRO_ENHANCED_HEAD_NORMAL")) {
                head = 23;
            } else if (cfg.renderer == "dx12" && net.draftFsfg == 33 && experiment(L"CHIHAYA_PRO_DX12_HEAD_NORMAL")) {
                head = 33;
            }
        } else if (cfg.model == "fsfg-lite" && !litePair && !liteCo8 && !liteSpatial && !liteDx12 && !liteEnhanced) {
            if (cfg.plusOptimizations) {
                if (cfg.renderer == "dx11" && net.draftFsfg == 11 && experiment(L"CHIHAYA_LITE_DX11_HEAD_PLUS")) {
                    head = 11;
                } else if (cfg.renderer == "dx11-enhanced" && net.draftFsfg == 21 &&
                           experiment(L"CHIHAYA_LITE_ENHANCED_HEAD_PLUS")) {
                    head = 21;
                }
            } else if (cfg.renderer == "dx11" && net.draftFsfg == 11 && experiment(L"CHIHAYA_LITE_DX11_HEAD_NORMAL")) {
                head = 11;
            } else if (cfg.renderer == "dx12" && net.draftFsfg == 31 && experiment(L"CHIHAYA_LITE_DX12_HEAD_NORMAL")) {
                head = 31;
            }
        }
    }
    if (head && cfg.model == "fsfg-base" && ops.size() == 94 &&
        ops[82].at("out") == Json{"x82"} && ops[87].at("in") == Json{"x82"} &&
        ops[87].at("out") == Json{"x87"} && ops[87].at("a") == 5 && ops[87].at("b") == 13) {
        ops.erase(ops.begin() + 87);
        headNode = 82;
        net.draftHead = head;
    } else if (head && cfg.model == "fsfg-pro" && ops.size() == 98 &&
               ops[86].at("out") == Json{"x86"} && ops[91].at("in") == Json{"x86"} &&
               ops[91].at("out") == Json{"x91"} && ops[91].at("a") == 5 && ops[91].at("b") == 21) {
        ops.erase(ops.begin() + 91);
        headNode = 86;
        net.draftHead = head;
    } else if (head && cfg.model == "fsfg-lite" && ops.size() == 67 &&
               ops[55].at("out") == Json{"x55"} && ops[60].at("in") == Json{"x55"} &&
               ops[60].at("out") == Json{"x60"} && ops[60].at("a") == 5 && ops[60].at("b") == 13) {
        ops.erase(ops.begin() + 60);
        headNode = 55;
        net.draftHead = head;
        // 普通模式沿用各后端已测的空间分块，只对新候选缩小最后一层。
        if (!cfg.plusOptimizations && head == 11) {
            liteSpatial = 1;
        } else if (!cfg.plusOptimizations && head == 31) {
            liteDx12 = 1;
        }
    }
    // Pro 45000 的所有带权节点都是卷积。原始行只在 CPU 打包时使用，
    // GPU 只需四通道卷积核以及偏置、PReLU 斜率。双帧编码器复用同一份地址。
    std::vector<float> upload;
    std::map<int, std::array<int, 3>> locations;
    if (draft720 && cfg.model == "fsfg-pro" && cfg.plusOptimizations && !pro720Plus && ops.size() == 98) {
        if (cfg.renderer == "dx11" && net.draftFsfg == 13 && experiment(L"CHIHAYA_PRO_DX11_PACK_PLUS")) {
            net.draftPacked = 13;
        } else if (cfg.renderer == "dx11-enhanced" && net.draftFsfg == 23 &&
                   experiment(L"CHIHAYA_PRO_ENHANCED_PACK_PLUS")) {
            net.draftPacked = 23;
        } else if (cfg.renderer == "dx12" && net.draftFsfg == 33 && experiment(L"CHIHAYA_PRO_DX12_PACK_PLUS")) {
            net.draftPacked = 33;
        }
        if (net.draftPacked) {
            // 预留末组不足四通道时的补零空间，实际上传按 size 计算。
            upload.reserve(n + 16384);
        }
    }
    auto packPro = [&](Args &p, int start, int ci, int co) {
        auto [it, fresh] = locations.try_emplace(start);
        auto &[kernel, bias, slope] = it->second;
        if (fresh) {
            int taps = 9 * ci;
            kernel = int(upload.size()) / 4;
            int count = (co + 3) & ~3;
            bias = int(upload.size()) + count * taps;
            slope = -1;
            int end = bias + count;
            if (p.slope >= 0) {
                slope = end;
                end += count;
            }
            upload.resize(end);
            for (int c = 0; c < co; ++c) {
                upload[bias + c] = weights[p.bias + c];
                if (slope >= 0) {
                    upload[slope + c] = weights[p.slope + c];
                }
            }
            for (int c = 0; c < co; c += 4) {
                int dst = (kernel + c / 4 * taps) * 4;
                int src = start + c * taps;
                int lanes = std::min(4, co - c);
                for (int i = 0; i < taps; ++i) {
                    for (int k = 0; k < lanes; ++k) {
                        upload[dst + i * 4 + k] = weights[src + k * taps + i];
                    }
                }
            }
        }
        p.kernel = kernel;
        p.bias = bias;
        p.slope = slope;
    };
    auto emit = [&](Args args, Tensor out, int shader = 0) {
        args.dst = out.base;
        args.w = out.w;
        args.h = out.h;
        if (shader == 2) {
            net.plan.push_back({shader, (out.w * out.h + 15) / 16, 2, 1, {}, args});
        } else if (shader == convolutionKernel) {
            args.count = out.c;
            net.plan.push_back({shader, (out.w + 31) / 32, (out.h + 7) / 8, (out.c + 3) / 4, {}, args});
            if (liteDx12 == 1 && args.stride == 1 && args.iw == out.w && args.ih == out.h &&
                out.w % 2 == 0 && out.h % 2 == 0 && out.c % 8 == 0 && args.param == 0) {
                net.plan.back().candidate = liteDx12Kernel;
            } else if (liteEnhanced == 1 && args.stride == 1 && args.iw == out.w && args.ih == out.h &&
                out.w % 2 == 0 && out.h % 2 == 0 && out.c % 8 == 0 && args.param == 0) {
                net.plan.back().candidate = liteEnhancedKernel;
            } else if (proDirectLds2d == 1 && args.stride == 1 && args.iw == out.w && args.ih == out.h &&
                out.c % 8 == 0 && args.slope >= 0 && args.channels > args.param) {
                net.plan.back().candidate = proDirectLds2dKernel;
            } else if (baseBlock == 1 && args.stride == 1 && args.iw == out.w && args.ih == out.h &&
                       out.c % 8 == 0 && args.slope >= 0 && args.channels > args.param) {
                net.plan.back().candidate = baseBlockKernel;
            } else if (baseDirectLdsRows == 1 && args.stride == 1 && args.iw == out.w && args.ih == out.h &&
                out.c % 8 == 0 && args.slope >= 0 && args.channels > args.param) {
                net.plan.back().candidate = baseDirectLdsRowsKernel;
            } else if (baseDirectLds2d == 1 && args.stride == 1 && args.iw == out.w && args.ih == out.h &&
                out.c % 8 == 0 && args.slope >= 0 && args.channels > args.param) {
                net.plan.back().candidate = baseDirectLds2dKernel;
            } else if (baseDirectLds == 1 && args.stride == 1 && args.iw == out.w && args.ih == out.h &&
                out.c % 8 == 0 && args.slope >= 0 && args.channels > args.param) {
                net.plan.back().candidate = baseDirectLdsKernel;
            } else if (baseX8 == 1 && args.stride == 1 && args.iw == out.w && args.ih == out.h &&
                out.c % 4 == 0 && args.slope >= 0) {
                net.plan.back().candidate = baseX8Kernel;
            } else if (liteSpatial == 1 && args.stride == 1 && args.iw == out.w && args.ih == out.h &&
                out.w % 2 == 0 && out.h % 2 == 0 && out.c % 8 == 0 && args.param == 0) {
                net.plan.back().candidate = liteSpatialKernel;
            } else if (liteCo8 == 1 && args.stride == 2 && out.c % 8 == 0 && args.param == 0) {
                net.plan.back().candidate = liteCo8Kernel;
            } else if (tileR3 >= 2 && args.stride == 1 && args.iw == out.w && args.ih == out.h &&
                out.w >= 16 && out.h % 4 == 0 && out.c % 4 == 0 && args.channels % 2 == 0 &&
                args.param == 0 && args.slope >= 0) {
                if (tileR3 == 3 && args.channels % 4 == 0) {
                    net.plan.back().candidate = r3QuadKernel;
                } else {
                    net.plan.back().candidate = r3WideKernel;
                }
            } else if (tileR3 == 1 && args.stride == 1 && args.iw == out.w && args.ih == out.h &&
                out.w % 16 == 0 && out.h % 4 == 0 && out.c % 32 == 0 && args.channels % 2 == 0 &&
                args.param == 0 && args.slope >= 0) {
                net.plan.back().candidate = r3TileKernel;
            } else if (dualRow && args.stride == 1 && args.iw == out.w && args.ih == out.h &&
                out.w % 4 == 0 && out.h % 2 == 0) {
                net.plan.back().candidate = r3UnitKernel;
            } else if (litePair && args.stride == 2 && out.h % 2 == 0) {
                net.plan.back().candidate = litePairKernel;
            } else if (r3Row4 && args.stride == 1 && out.w == pw / 2 && out.h == ph / 2 &&
                       out.c == 32 && args.slope >= 0 && !args.param && (args.channels == 62 || args.channels == 32)) {
                // 32 对齐的输入保证末级完整覆盖 4×2 块，且 32 个输出通道无尾组。
                net.plan.back().constants.op = packR3Row4(weights, args.kernel, args.channels, out.c);
                net.plan.back().candidate = r3Row4Kernel;
            } else if (winograd && args.stride == 1 && out.w % 2 == 0 && out.h % 2 == 0 && args.channels >= 16) {
                auto [it, inserted] = transformed.try_emplace(args.kernel);
                if (inserted) {
                    it->second = packWinograd(weights, args.kernel, args.channels, out.c);
                }
                // 普通卷积只读 kernel，独立入口从闲置的 op 读取变换后权重地址。
                net.plan.back().constants.op = it->second;
                net.plan.back().candidate = winogradKernel;
            }
        } else {
            int groups = out.c;
            if (shader == 3) {
                groups = 1;
            }
            net.plan.push_back({shader, (out.w + 7) / 8, (out.h + 7) / 8, groups, {}, args});
        }
    };
    // R3 的编码器直接读内部尺寸的 BGR 平面，第一层卷积负责下采样。
    if (flux) {
        for (auto key : {"A", "B"}) {
            Args inputPlane;
            inputPlane.op = 23;
            inputPlane.param = key[0] == 'B';
            inputPlane.bias = cfg.nativeHdr;
            inputPlane.sx = float(w);
            inputPlane.sy = float(h);
            auto plane = allocate(pw, ph, 3);
            emit(inputPlane, plane, 3);
            env[key] = plane;
        }
    }
    Tensor prior{};
    for (auto &op : ops) {
        std::string name = op.at("op"), key = op.at("out").at(0);
        if (name == "render_pix") {
            break;
        }
        auto arg = [&](int i) {
            return env.at(op.at("in").at(i).get<std::string>());
        };
        auto weight = [&](int i, int64_t size) {
            auto &t = tensors.at(op.at("w").at(i).get<std::string>());
            int start = t.at("offset");
            valid(start >= 0 && size > 0 && start + size <= n);
            return start;
        };
        Args p;
        if (name == "interpolate" && op.at("scale") == 0.25) {
            p.op = 1;
            p.param = op.at("in").at(0) == "B";
            p.bias = cfg.nativeHdr;
            p.iw = pw;
            p.ih = ph;
            p.sx = float(w);
            p.sy = float(h);
            auto t = allocate(pw / 4, ph / 4, 3);
            emit(p, t, 3);
            env[key] = t;
            continue;
        }
        if (name == "film_mlp") {
            p.op = 12;
            p.kernel = weight(0, 64);
            p.bias = weight(1, 64);
            p.slope = weight(2, 96 * 64);
            p.param = weight(3, 96);
            auto t = allocate(1, 1, 96);
            emit(p, t);
            env[key] = t;
            continue;
        }
        Tensor a = arg(0);
        int x = a.w, y = a.h, c = a.c;
        p.iw = x;
        p.ih = y;
        p.a = a.base;
        p.channels = c;
        if (name == "slice" || name == "copy") {
            int l = op.value("a", 0), r = op.value("b", c);
            valid(l >= 0 && l < r && r <= c);
            env[key] = {a.base + l * x * y, x, y, r - l};
            continue;
        }
        if (name == "concat") {
            int sum = 0;
            for (auto &s : op.at("in")) {
                auto v = env.at(s.get<std::string>());
                valid(v.w == x && v.h == y && v.c <= 512 - sum);
                sum += v.c;
            }
            auto dst = allocate(x, y, sum);
            int channel = 0;
            for (auto &s : op.at("in")) {
                auto v = env.at(s.get<std::string>());
                int base = dst.base + channel * x * y;
                // 完整张量可以直接写入拼接区。切片和已绑定其他地址的输入仍需复制。
                auto block = blocks.find(v.base);
                if (block != blocks.end() && block->second.size == x * y * v.c && block->second.alias < 0) {
                    block->second.alias = base;
                } else {
                    p.op = 5;
                    p.a = v.base;
                    emit(p, {base, x, y, v.c});
                }
                if (v.zeroCount > 0) {
                    int start = channel + v.zeroStart;
                    if (start == dst.zeroStart + dst.zeroCount) {
                        dst.zeroCount += v.zeroCount;
                    } else if (v.zeroCount > dst.zeroCount) {
                        dst.zeroStart = start;
                        dst.zeroCount = v.zeroCount;
                    }
                }
                channel += v.c;
            }
            env[key] = dst;
            continue;
        }
        if (op.at("in").size() > 1) {
            p.b = arg(1).base;
        }
        if (name == "conv" || name == "conv2d" || name == "convex_upsample") {
            auto &shape = tensors.at(op.at("w").at(0).get<std::string>()).at("shape");
            int out = shape.at(0);
            valid(out > 0 && out <= 512 && shape.at(1) == c && shape.at(2) == 3 && shape.at(3) == 3);
            int start = weight(0, 9 * c * out);
            p.bias = weight(1, out);
            if (net.r3Head5 && &op == &ops[ops.size() - 7]) {
                out = 5;
            }
            if (net.draftHead && &op == &ops[headNode]) {
                out = 5;
            }
            if (name == "conv") {
                p.slope = weight(2, out);
            }
            if (net.draftPacked) {
                packPro(p, start, c, out);
            } else {
                p.kernel = packKernel(start, c, out);
            }
            p.stride = op.value("stride", 1);
            p.offset = a.zeroStart;
            p.param = a.zeroCount;
            valid(p.stride == 1 || p.stride == 2);
            auto conv = allocate(x / p.stride, y / p.stride, out);
            emit(p, conv, convolutionKernel);
            if (name != "convex_upsample") {
                env[key] = conv;
                continue;
            }
            valid(out == 36);
            p.op = 11;
            p.a = conv.base;
            x *= 2;
            y *= 2;
            c = arg(1).c;
        } else if (name == "interpolate") {
            p.op = 2;
            if (!scaledFlows.empty() && scaledFlows.contains(key)) {
                p.op = 24;
                ++net.r3PyramidFusions;
            }
            x *= 2;
            y *= 2;
        } else if (name == "avgpool") {
            p.op = 3;
            x /= 2;
            y /= 2;
        } else if (name == "add") {
            p.op = 4;
            if (!scaledFlows.empty() && scaledFlows.contains(key)) {
                p.op = 25;
                ++net.r3PyramidFusions;
            }
        } else if (name == "neg" || name == "scale") {
            if (!scaledFlows.empty() && scaledFlows.contains(op.at("in").at(0).get<std::string>())) {
                env[key] = a;
                continue;
            }
            p.op = 5;
            p.scale = op.value("factor", -1.f);
        } else if (name == "luma") {
            p.op = 6;
            c = 1;
        } else if (name == "sad_volume") {
            p.op = 7;
            p.param = op.at("radius");
            valid(p.param >= 0 && p.param <= 8);
            c = (2 * p.param + 1) * (2 * p.param + 1);
        } else if (name == "warp") {
            p.op = 8;
        } else if (name == "mul_t") {
            if (!net.phaseStart) {
                net.phaseStart = int(net.plan.size());
            }
            if (op.value("phase", "") == "middle") {
                p.op = 5;
            } else {
                p.op = 9;
            }
            p.param = op.at("mode") == "bwd";
        } else if (name == "contrail_feats" || name == "fill_t" || name == "contrail_plane") {
            if (flux && !net.phaseStart) {
                net.phaseStart = int(net.plan.size());
            }
            bool features = name == "contrail_feats";
            c = 1;
            if (features) {
                c = 12;
            }
            if (name == "fill_t" && op.at("value").is_number()) {
                p.op = 10;
                p.value = op.at("value");
            } else if (cfg.contrail) {
                auto flow = env.at("flow");
                valid(flow.c == 4 && flow.w == x && flow.h == y);
                if (!net.trajectory) {
                    // 编码器覆盖光流前保留上一对帧的结果。
                    prior = allocate(x, y, 4);
                    Args save;
                    save.op = 5;
                    save.a = flow.base;
                    emit(save, prior);
                    std::rotate(net.plan.begin(), net.plan.end() - 1, net.plan.end());
                    ++net.phaseStart;
                    net.trajectory = true;
                }
                if (name != "contrail_plane") {
                    p.op = 18;
                    p.a = flow.base;
                    p.b = prior.base;
                    p.param = features;
                    p.scale = 800.f / ph;
                    float s = float(pw) / ((width + 31) / 32 * 32);
                    p.value = 4 * s * s;
                    if (!features) {
                        auto curvature = allocate(x, y, 1);
                        emit(p, curvature);
                        p.a = curvature.base;
                    }
                }
                if (!features) {
                    p.op = 19;
                    p.param = op.value("phase", "") == "middle";
                }
            } else if (!features) {
                p.op = 10;
                p.param = op.value("phase", "") != "middle";
                p.value = .5f;
            }
        } else if (name == "film_modulate") {
            p.op = 13;
        } else if (name == "blend_weights") {
            p.op = 14;
            auto t = allocate(x, y, 2);
            emit(p, t);
            env[key] = {t.base, x, y, 1};
            env[op.at("out").at(1).get<std::string>()] = {t.base + x * y, x, y, 1};
            continue;
        } else if (name == "mul") {
            p.op = 15;
        } else if (name == "luma_grad") {
            p.op = 16;
            c = 1;
        } else if (name == "affine_out") {
            p.op = 17;
        } else if (name == "zeros") {
            c = op.at("ch");
        } else if (name == "gmatch") {
            valid(c == 64);
            p.kernel = weight(0, 1);
            c = 6;
        } else {
            valid(name == "zeros_like");
        }
        auto t = allocate(x, y, c);
        if (name == "zeros" || name == "zeros_like") {
            t.zeroCount = c;
        }
        emit(p, t, 2 * int(name == "gmatch"));
        env[key] = t;
    }
    if (net.r3Refine) {
        const auto coarse = env.at("x65"), confidence = env.at("x66");
        valid(coarse.c == 4 && coarse.w == pw / 4 && coarse.h == ph / 4 &&
              confidence.c == 1 && confidence.w == coarse.w && confidence.h == coarse.h);
        const auto fine = allocate(pw / 2, ph / 2, 5);
        Args p;
        p.a = coarse.base;
        p.b = confidence.base;
        p.iw = coarse.w;
        p.ih = coarse.h;
        p.w = fine.w;
        p.h = fine.h;
        p.dst = fine.base;
        p.sx = float(w);
        p.sy = float(h);
        net.plan.push_back({r3RefineKernel, (fine.w + 7) / 8, (fine.h + 7) / 8, 1, {}, p, r3RefineKernel});
        env["flow_tq"] = {fine.base, fine.w, fine.h, 4};
        env["vis_tq"] = {fine.base + 4 * fine.w * fine.h, fine.w, fine.h, 1};
    } else if (cfg.model == "fsfg-pro" && compact) {
        env["vis_tq"] = env.at("x90");
    } else if (compact) {
        env["vis_tq"] = env.at("x86");
    }
    // R3 的图尾依次写入可见度的 0、-10000 和三通道零残差。evaluate 的
    // op=0 和 op=10,param=0 都不读取输入或相位，拼接也只给它们分配独占区间。
    // 将三次写入放在首个时间平面之前，4 倍插帧的后两个相位可直接复用。
    if (baseR3 && cfg.renderer == "dx12" && !cfg.plusOptimizations && !net.linear &&
        net.phaseStart > 0 && net.plan.size() >= size_t(net.phaseStart) + 3 && experiment(L"CHIHAYA_R3_SHARE")) {
        auto tail = net.plan.end() - 3;
        auto &fill = tail[1].constants;
        if (tail[0].shader == 0 && tail[0].constants.op == 0 && tail[0].z == 1 &&
            tail[1].shader == 0 && fill.op == 10 && fill.param == 0 && fill.value == -10000.f &&
            tail[2].shader == 0 && tail[2].constants.op == 0 && tail[2].z == 3) {
            std::rotate(net.plan.begin() + net.phaseStart, tail, net.plan.end());
            net.phaseStart += 3;
            net.r3SharedTail = true;
        }
    }
    auto flow = env.at("flow_tq"), vis = env.at("vis_tq");
    if (cfg.crosswind || cfg.vernier) {
        // 一对输入只修正一次中点图，后面的线性相位共用它。
        Args correction;
        correction.op = 22;
        correction.a = flow.base;
        correction.param = int(cfg.crosswind) | (int(cfg.vernier) << 1);
        correction.sx = float(w);
        correction.sy = float(h);
        flow = allocate(flow.w, flow.h, 4);
        emit(correction, flow, 3);
    }
    Args render;
    render.w = width;
    render.h = height;
    render.op = int(cfg.staticHud) + 2 * int(cfg.pin) + 4 * int(cfg.decisive);
    if (flux) {
        valid(flow.w == pw / 2 && flow.h == ph / 2 && flow.c == 4 && vis.c == 3 - 2 * int(compact));
        render.op |= 256;
    }
    if (cfg.nativeHdr) {
        render.op |= 32;
    }
    if (net.draftFsfg && cfg.staticHud) {
        // 三份已核验的图只有相位输出 flow_tq，不能将它当作 Anchor 的帧对光流。
        // 保留块邻域锁。旧版 64 位的 Hold 近似会放大只有一次运动证据的区域。
        render.op |= 128;
    } else if (cfg.anchor == "hold") {
        render.op |= 64;
    } else if (cfg.anchor == "contours") {
        render.op |= 128;
    }
    if (manifest.at("meta").value("render_sampling", "") == "bicubic") {
        render.op |= 8;
    }
    if (cfg.coherent) {
        // FH_V1 在输出画面上以 32 像素为半径投票，同一对帧的各个线性相位共用结果。
        Args vote;
        vote.iw = vis.w;
        vote.ih = vis.h;
        vote.param = int(std::round(32.f * vis.w / ((width + 31) / 32 * 32)));
        vote.a = vis.base;
        for (int pass : {20, 21}) {
            vote.op = pass;
            auto plane = allocate(vis.w, vis.h, 1);
            emit(vote, plane);
            vote.a = plane.base;
        }
        render.op |= 16;
        render.dst = vote.a;
    }
    if (d && cfg.staticHud) {
        UINT cells = width * height + ((width + 7) / 8) * ((height + 7) / 8);
        auto state = buffer(d, (cells + net.hudWords) * 4, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
        check(d->CreateUnorderedAccessView(state.get(), nullptr, net.history.put()));
        check(d->CreateShaderResourceView(state.get(), nullptr, net.ages.put()));
        const char *detect = "detectHud", *lock = "lockHud";
        if (net.hudWords) {
            detect = "fsfgChanges";
            lock = "fsfgLock";
            auto cs = shader("fsfgAges");
            check(d->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, net.ageHud.put()));
        }
        auto cs = shader(detect);
        check(d->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, net.detectHud.put()));
        cs = shader(lock);
        check(d->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, net.lockHud.put()));
        com_ptr<ID3D11DeviceContext> ctx;
        d->GetImmediateContext(ctx.put());
        resetHud(ctx.get(), net);
    }
    render.iw = flow.w;
    render.ih = flow.h;
    render.a = flow.base;
    render.b = vis.base;
    render.channels = vis.c;
    if (fg2Render == 1) {
        valid(vis.c == 4 && vis.w == flow.w && vis.h == flow.h && !env.contains("R_t"));
        Args pack;
        pack.a = vis.base;
        auto shares = allocate(vis.w, vis.h, 2);
        emit(pack, shares, fg2PackNormalKernel);
        net.plan.back().z = 1;
        render.b = shares.base;
        render.channels = 2;
        net.renderMode = 1;
    }
    if (fg2Render == 2) {
        valid(vis.c == 4 && vis.w == flow.w && vis.h == flow.h && !env.contains("R_t"));
        Args pack;
        pack.a = vis.base;
        auto shares = allocate(vis.w, vis.h, 2);
        emit(pack, shares, fg2PackPlusKernel);
        net.plan.back().z = 1;
        render.b = shares.base;
        render.channels = 2;
        net.renderMode = 2;
    }
    if (fg2Render == 3) {
        valid(vis.c == 4 && vis.w == flow.w && vis.h == flow.h && !env.contains("R_t"));
        Args pack;
        pack.a = vis.base;
        auto shares = allocate(vis.w, vis.h, 2);
        emit(pack, shares, fg2PackTwoNormalKernel);
        net.plan.back().z = 1;
        render.b = shares.base;
        render.channels = 2;
        net.renderMode = 3;
    }
    if (fg2Render == 4) {
        valid(vis.c == 4 && vis.w == flow.w && vis.h == flow.h && !env.contains("R_t"));
        Args pack;
        pack.a = vis.base;
        auto shares = allocate(vis.w, vis.h, 2);
        emit(pack, shares, fg2PackTwoPlusKernel);
        net.plan.back().z = 1;
        render.b = shares.base;
        render.channels = 2;
        net.renderMode = 4;
    }
    render.param = -1;
    if (env.contains("R_t")) {
        render.param = env.at("R_t").base;
    }
    render.sx = float(w);
    render.sy = float(h);
    // 每段卷积链的激活只由紧邻的下一层读取。按奇偶轮换末级的两个大块，
    // 在下一段开始前已由该段的 head 读完。编码器和跨帧保存的张量不参与。
    auto reuseDecoder = [&](std::initializer_list<std::pair<int, int>> chains) {
        std::map<std::string, int> reads;
        for (const auto &op : ops) {
            if (op.contains("in")) {
                for (const auto &key : op.at("in")) {
                    ++reads[key.get<std::string>()];
                }
            }
        }
        int last = (chains.end() - 1)->second;
        int slots[2]{};
        for (int i = last - 1; i <= last; ++i) {
            slots[i & 1] = env.at("x" + std::to_string(i)).base;
        }
        // 先核对整条链，不在检查途中改地址，任一不符就保留原分配。
        for (auto [lo, hi] : chains) {
            if (ops[hi + 1].at("op") != "conv2d") {
                return false;
            }
            for (int i = lo; i <= hi; ++i) {
                std::string key = "x" + std::to_string(i);
                if (ops[i].at("op") != "conv" || ops[i].at("out") != Json{key} ||
                    ops[i + 1].at("in") != Json{key} || reads[key] != 1) {
                    return false;
                }
                auto &t = env.at(key);
                auto &block = blocks.at(t.base);
                int dst = slots[i & 1];
                if (t.base > dst || block.alias >= 0 || block.size != t.w * t.h * t.c ||
                    block.size > blocks.at(dst).size) {
                    return false;
                }
            }
        }
        for (auto [lo, hi] : chains) {
            for (int i = lo; i <= hi && i < last - 1; ++i) {
                auto &block = blocks.at(env.at("x" + std::to_string(i)).base);
                block.alias = slots[i & 1];
                net.scratchSavedBytes += block.size * 4;
            }
        }
        return true;
    };
    if (draft720 && !net.r3Head5 && !net.r3Refine) {
        int scratch = 0;
        if (cfg.model == "fsfg-base" && cfg.plusOptimizations && ops.size() == 90) {
            if (cfg.renderer == "dx11" && net.draftFsfg == 12 && experiment(L"CHIHAYA_BASE_DX11_SCRATCH_PLUS")) {
                scratch = 12;
            } else if (cfg.renderer == "dx11-enhanced" && net.draftFsfg == 22 &&
                       experiment(L"CHIHAYA_BASE_ENHANCED_SCRATCH_PLUS")) {
                scratch = 22;
            }
            if (scratch && reuseDecoder({{18, 22}, {37, 41}, {58, 61}, {78, 81}})) {
                net.draftScratch = scratch;
            }
        } else if (cfg.model == "fsfg-pro" && cfg.plusOptimizations && !net.draftPacked && ops.size() == 98) {
            if (cfg.renderer == "dx11" && net.draftFsfg == 13 && experiment(L"CHIHAYA_PRO_DX11_SCRATCH_PLUS")) {
                scratch = 13;
            } else if (cfg.renderer == "dx11-enhanced" && net.draftFsfg == 23 &&
                       experiment(L"CHIHAYA_PRO_ENHANCED_SCRATCH_PLUS")) {
                scratch = 23;
            } else if (cfg.renderer == "dx12" && net.draftFsfg == 33 && experiment(L"CHIHAYA_PRO_DX12_SCRATCH_PLUS")) {
                scratch = 33;
            }
            if (scratch && reuseDecoder({{18, 23}, {38, 43}, {60, 64}, {81, 85}})) {
                net.draftScratch = scratch;
            }
        } else if (cfg.model == "fsfg-lite" && !cfg.plusOptimizations && ops.size() == 67 &&
                   !litePair && !liteSpatial && !liteEnhanced && !liteCo8 && !liteDx12) {
            if (cfg.renderer == "dx11-enhanced" && net.draftFsfg == 21 &&
                experiment(L"CHIHAYA_LITE_ENHANCED_SCRATCH_NORMAL")) {
                if (reuseDecoder({{14, 17}, {32, 35}, {52, 54}})) {
                    net.draftScratch = 21;
                }
            }
        }
    }
    // 别名总是指向随后分配的块。逆序解析，让嵌套拼接和切片共用最终地址。
    used = 0;
    auto address = [&](int base) {
        auto it = std::prev(blocks.upper_bound(base));
        return it->second.physical + base - it->first;
    };
    for (auto it = blocks.rbegin(); it != blocks.rend(); ++it) {
        auto &block = it->second;
        if (block.alias >= 0) {
            block.physical = address(block.alias);
        } else {
            block.physical = used;
            used += block.size;
        }
    }
    // R3 解码器先加四通道光流，再加一通道可见度。前者已在 concat 中紧邻后者，
    // 另一侧也是同一卷积的连续切片。把逆序分配的两个独占输出改成正序，
    // 让原加法核直接覆盖五个通道。后续读者仍用各自逻辑地址，无需复制。
    if (add5 && net.phaseStart > 0) {
        for (size_t i = net.phaseStart; i + 1 < net.plan.size(); ++i) {
            auto &first = net.plan[i];
            const auto &second = net.plan[i + 1];
            const auto &p = first.constants;
            const auto &q = second.constants;
            if (first.shader != 0 || second.shader != 0 || p.op != 4 || q.op != 4 ||
                first.z != 4 || second.z != 1 || p.w != q.w || p.h != q.h) {
                continue;
            }
            int plane = p.w * p.h;
            auto &flowBlock = blocks.at(p.dst);
            auto &visBlock = blocks.at(q.dst);
            if (flowBlock.alias >= 0 || visBlock.alias >= 0 || flowBlock.size != 4 * plane ||
                visBlock.size != plane || visBlock.physical + plane != flowBlock.physical ||
                address(p.a) + 4 * plane != address(q.a) || address(p.b) + 4 * plane != address(q.b)) {
                continue;
            }
            flowBlock.physical = visBlock.physical;
            visBlock.physical += 4 * plane;
            first.z = 5;
            first.constants.channels = 5;
            net.plan.erase(net.plan.begin() + i + 1);
            ++net.r3MergedAdds;
        }
    }
    // 只保留编码器外部仍会读取的 A 帧结果，包括切片和直接写入拼接区的张量。
    std::map<int, int> twins;
    if (cfg.fast) {
        twins = encoderTwins(net);
    }
    // 等旧图权重全部生成后再附加新布局，旧段位置及原始字节保持不变。
    for (auto &step : net.plan) {
        if (step.candidate == baseDirectLdsKernel) {
            auto &p = step.constants;
            auto key = std::array<int, 5>{p.kernel, p.channels, p.count, p.offset, p.param};
            auto [it, inserted] = directWeights.try_emplace(key);
            if (inserted) {
                it->second = packBaseDirectLds(weights, p.kernel, p.channels, p.count, p.offset, p.param);
            }
            step.constants.op = it->second;
        } else if (step.candidate == baseDirectLds2dKernel) {
            auto &p = step.constants;
            auto key = std::array<int, 5>{p.kernel, p.channels, p.count, p.offset, p.param};
            auto [it, inserted] = directWeights.try_emplace(key);
            if (inserted) {
                it->second = packBaseDirectLds(weights, p.kernel, p.channels, p.count, p.offset, p.param);
            }
            step.constants.op = it->second;
        } else if (step.candidate == baseDirectLdsRowsKernel) {
            auto &p = step.constants;
            auto key = std::array<int, 5>{p.kernel, p.channels, p.count, p.offset, p.param};
            auto [it, inserted] = directWeights.try_emplace(key);
            if (inserted) {
                it->second = packBaseDirectLds(weights, p.kernel, p.channels, p.count, p.offset, p.param);
            }
            step.constants.op = it->second;
        } else if (step.candidate == proDirectLds2dKernel) {
            auto &p = step.constants;
            auto key = std::array<int, 5>{p.kernel, p.channels, p.count, p.offset, p.param};
            auto [it, inserted] = directWeights.try_emplace(key);
            if (inserted) {
                it->second = packBaseDirectLds(weights, p.kernel, p.channels, p.count, p.offset, p.param);
            }
            step.constants.op = it->second;
        }
    }
    selectKernel(net, convolutionMode(cfg));
    std::set<int> needed;
    if (!twins.empty()) {
        auto read = [&](int base) {
            needed.insert(std::prev(blocks.upper_bound(base))->first);
        };
        for (auto &step : net.plan) {
            auto &p = step.constants;
            if (twins.contains(p.dst)) {
                continue;
            }
            read(p.a);
            read(p.b);
        }
        read(render.a);
        read(render.b);
        if (render.param >= 0) {
            read(render.param);
        }
        net.carried.resize(net.phaseStart);
    }
    for (size_t i = 0; i < net.plan.size(); ++i) {
        auto &step = net.plan[i];
        auto &args = step.constants;
        int base = args.dst;
        args.dst = address(base);
        args.a = address(args.a);
        args.b = address(args.b);
        if (d) {
            step.args = buffer(d, sizeof args, D3D11_BIND_CONSTANT_BUFFER, &args);
        }
        if (i >= net.carried.size()) {
            continue;
        }
        auto it = twins.find(base);
        if (it == twins.end()) {
            net.carried[i] = step;
            continue;
        }
        auto &block = blocks.at(base);
        if (block.alias < 0 && !needed.contains(base)) {
            continue;
        }
        Args copy;
        copy.op = 5;
        copy.a = address(it->second);
        copy.dst = args.dst;
        copy.w = args.w;
        copy.h = args.h;
        auto &carry = net.carried[i];
        carry = {0, (copy.w + 7) / 8, (copy.h + 7) / 8, block.size / (copy.w * copy.h), {}, copy};
        if (d) {
            carry.args = buffer(d, sizeof copy, D3D11_BIND_CONSTANT_BUFFER, &copy);
        }
    }
    render.a = address(render.a);
    render.b = address(render.b);
    if (render.param >= 0) {
        render.param = address(render.param);
    }
    if (cfg.coherent) {
        render.dst = address(render.dst);
    }
    net.arenaBytes = used * 4;
    net.render = render;
    if (net.draftPacked) {
        weights.swap(upload);
    }
    net.rawWeights = std::move(weights);
    return net;
}

Network loadNetwork(ID3D11Device *d, int width, int height, const Config &cfg, const DXGI_ADAPTER_DESC1 *gpu) try {
    wchar_t exe[32768];
    valid(GetModuleFileNameW(nullptr, exe, 32768) > 0);
    auto path = fs::path(exe).parent_path() / "models";
    Network net;
    if (isRife(cfg.model)) {
        net = rifeGraph(d, width, height, cfg, path / cfg.model);
    } else {
        net = flyHighGraph(d, width, height, cfg, path, gpu);
    }
    auto &render = net.render;
    auto &weights = net.rawWeights;
    net.weightHash = sha256(std::string_view(reinterpret_cast<const char *>(weights.data()),
                                           weights.size() * sizeof(float)));
    int pixelBytes = 3 * 4;
    if (cfg.nativeHdr) {
        pixelBytes = 3 * 8;
    }
    if (cfg.staticHud) {
        pixelBytes += 4;
    }
    net.streamBytes = net.arenaBytes + weights.size() * sizeof(float) +
                      uint64_t(width) * height * (pixelBytes + !cfg.regions.empty());
    net.streamBytes += net.hudWords * 4;
    net.streamBytes += net.pinWords * 4;
    if (!d) {
        render.offset = !cfg.regions.empty();
        return net;
    }
    auto weightsBuffer = buffer(d, UINT(weights.size() * 4), D3D11_BIND_SHADER_RESOURCE, weights.data(), 16);
    std::vector<float>().swap(weights);
    check(d->CreateShaderResourceView(weightsBuffer.get(), nullptr, net.weights.put()));
    if (!cfg.regions.empty()) {
        auto mask = protectionMask(cfg.regions, width, height);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8_UNORM;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA pixels{mask.data(), UINT(width)};
        com_ptr<ID3D11Texture2D> texture;
        check(d->CreateTexture2D(&desc, &pixels, texture.put()));
        check(d->CreateShaderResourceView(texture.get(), nullptr, net.mask.put()));
        render.offset = 1;
    }
    net.output = buffer(d, sizeof render, D3D11_BIND_CONSTANT_BUFFER, &render);
    net.time = buffer(d, 16, D3D11_BIND_CONSTANT_BUFFER);
    auto arena = buffer(d, net.arenaBytes, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
    check(d->CreateShaderResourceView(arena.get(), nullptr, net.maps.put()));
    check(d->CreateUnorderedAccessView(arena.get(), nullptr, net.arena.put()));
    // 只编译当前 DX11 计算图实际使用的入口。跨帧复用还需要 evaluate 做拷贝。
    for (auto &step : net.plan) {
        prepareKernel(d, net, step.shader);
        if (step.candidate) {
            prepareKernel(d, net, step.candidate);
            if (step.candidate == rifePairKernel) {
                prepareKernel(d, net, rifeConvKernel);
            } else {
                prepareKernel(d, net, convolutionKernel);
            }
        }
    }
    if (net.rife && !net.carried.empty()) {
        prepareKernel(d, net, rifeCarryKernel);
    } else if (!net.carried.empty()) {
        prepareKernel(d, net, 0);
    }
    if (cfg.scene) {
        const char *steps[] = {"compare", "cells", "movement", "summarize"};
        if (net.rife) {
            auto cs = shader("rifeDiff");
            int sceneMode = 0;
            if (cfg.model == "rife-v4.26") {
                bool size = false;
                if (width == 256 && height == 192 && cfg.factor == 4 && net.width == 256 && net.height == 192) {
                    size = true;
                }
                if (width == 1280 && height == 720 && cfg.factor == 2 && net.width == 1280 && net.height == 704) {
                    size = true;
                }
                if (size && (cfg.implementationStandard == 103 || cfg.implementationStandard == 2147483647) &&
                    cfg.renderer == "dx11" &&
                    !cfg.hdr && !cfg.nativeHdr && !cfg.adaptive &&
                    gpu && gpu->VendorId == 0x10de && gpu->DeviceId == 0x2f04 &&
                    net.weightHash == "AB32E5855388C3CFDE0259C58F8B37476FC7B267C27358247235E3B8D6C66B1D") {
                    int sceneCandidate = 1;
                    wchar_t option[2]{};
                    DWORD length = GetEnvironmentVariableW(L"CHIHAYA_RIFE426_SCENE_UINT", option, 2);
                    if (length == 1 && option[0] == L'0') {
                        sceneCandidate = 0;
                    }
                    if (sceneCandidate == 1) {
                        std::ifstream input(path / cfg.model / "manifest.json", std::ios::binary);
                        std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
                        if (sha256(text) == "1A94634A53BCF4402D16894CCBCCDF06A6AB6A24880E36904910779DD5601AC4") {
                            sceneMode = 1;
                        }
                    }
                }
            }
            if (sceneMode == 1) {
                cs = rife426SceneShader();
            }
            check(d->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, net.detector[0].put()));
            // 私有诊断标签不改变 Network 布局；测试读取实际建图选中的着色器。
            if (sceneMode == 1) {
                const GUID tag{0x56460261, 0x820a, 0x4535, {0x97, 0xac, 0x41, 0x2e, 0x83, 0x42, 0x22, 0x01}};
                const char *name = "rife426DiffUint";
                check(net.detector[0]->SetPrivateData(tag, UINT(std::strlen(name) + 1), name));
            }
        } else {
            for (int i = 0; i < 4; ++i) {
                auto cs = shader(steps[i], false, IDR_SCENE);
                check(d->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, net.detector[i].put()));
            }
        }
        net.stats = buffer(d, 4 * (10 + 96 * 54 * 2 + 216), D3D11_BIND_UNORDERED_ACCESS);
        check(d->CreateUnorderedAccessView(net.stats.get(), nullptr, net.results.put()));
        D3D11_BUFFER_DESC staging{40, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
        check(d->CreateBuffer(&staging, nullptr, net.readback.put()));
    }
    const char *entry = "generate";
    if (net.rife) {
        entry = "rifeGenerate";
    }
    if (net.renderMode == 1) {
        entry = "generateFg2Normal";
    }
    if (net.renderMode == 2) {
        entry = "generateFg2Plus";
    }
    if (net.renderMode == 3) {
        entry = "generateFg2TwoNormal";
    }
    if (net.renderMode == 4) {
        entry = "generateFg2TwoPlus";
    }
    auto ps = shader(entry, true, IDR_GENERATION, net.pinWords != 0);
    check(d->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, net.generate.put()));
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    check(d->CreateSamplerState(&sd, net.sampler.put()));
    return net;
} catch (const std::exception &e) {
    OutputDebugStringA(e.what());
    throw std::runtime_error("engine.model");
}

// 35 个单元同时覆盖查询组和键分块未填满的情况。
bool testMatch(ID3D11Device *d, ID3D11DeviceContext *ctx) {
    constexpr int w = 7, h = 5, n = w * h;
    Args p;
    p.w = w;
    p.h = h;
    p.b = 64 * n;
    p.dst = 2 * p.b;
    auto args = buffer(d, sizeof p, D3D11_BIND_CONSTANT_BUFFER, &p);
    float logScale[4] = {std::log(8.f)};
    auto scale = buffer(d, sizeof logScale, D3D11_BIND_SHADER_RESOURCE, logScale, 16);
    com_ptr<ID3D11ShaderResourceView> srv;
    check(d->CreateShaderResourceView(scale.get(), nullptr, srv.put()));
    std::vector<float> data(p.dst + 6 * n);
    for (int i = 0; i < p.dst; ++i) {
        if (i % n) {
            data[i] = float((i * 31 + i / n * 13) % 97 - 48) / 32;
        }
    }
    auto buf = buffer(d, UINT(data.size() * 4), D3D11_BIND_UNORDERED_ACCESS);
    ctx->UpdateSubresource(buf.get(), 0, nullptr, data.data(), 0, 0);
    com_ptr<ID3D11UnorderedAccessView> uav;
    check(d->CreateUnorderedAccessView(buf.get(), nullptr, uav.put()));
    auto code = shader("matchCells");
    com_ptr<ID3D11ComputeShader> cs;
    check(d->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, cs.put()));
    ctx->CSSetShader(cs.get(), nullptr, 0);
    auto cb = args.get();
    auto table = srv.get();
    auto out = uav.get();
    ctx->CSSetConstantBuffers(0, 1, &cb);
    ctx->CSSetShaderResources(2, 1, &table);
    ctx->CSSetUnorderedAccessViews(0, 1, &out, nullptr);
    ctx->Dispatch((n + 15) / 16, 2, 1);
    ctx->ClearState();
    D3D11_BUFFER_DESC desc{UINT(data.size() * 4), D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
    com_ptr<ID3D11Buffer> copy;
    check(d->CreateBuffer(&desc, nullptr, copy.put()));
    ctx->CopyResource(copy.get(), buf.get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    check(ctx->Map(copy.get(), 0, D3D11_MAP_READ, 0, &mapped));
    std::memcpy(data.data() + p.dst, static_cast<float *>(mapped.pData) + p.dst, 6 * n * sizeof(float));
    ctx->Unmap(copy.get(), 0);
    for (int dir = 0; dir < 2; ++dir) {
        for (int i = 0; i < n; ++i) {
            double sx = 0, sy = 0, sum = 0, peak = 0;
            for (int j = 0; j < n; ++j) {
                double ab = 0, aa = 0, bb = 0;
                for (int c = 0; c < 64; ++c) {
                    double a = data[dir * p.b + c * n + i], b = data[(1 - dir) * p.b + c * n + j];
                    ab += a * b;
                    aa += a * a;
                    bb += b * b;
                }
                double weight = std::exp(8 * ab / std::max(1e-12, std::sqrt(aa * bb)));
                sum += weight;
                peak = std::max(peak, weight);
                sx += weight * (j % w);
                sy += weight * (j / w);
            }
            auto nearValue = [&](int c, double v) {
                return std::abs(data[p.dst + c * n + i] - v) < 0.0001;
            };
            if (!nearValue(2 * dir, sx / sum - i % w) || !nearValue(2 * dir + 1, sy / sum - i / w) ||
                !nearValue(4 + dir, peak / sum)) {
                return false;
            }
        }
    }
    return true;
}

bool testPackedVisibility(ID3D11Device *d, ID3D11DeviceContext *ctx, int mode) {
    int w = 7;
    int h = 5;
    int n = w * h;
    std::vector<float> data(n * 6);
    for (int i = 0; i < n; ++i) {
        for (int c = 0; c < 4; ++c) {
            data[c * n + i] = float((i * 17 + c * 23) % 41 - 20) * 0.25f;
        }
    }
    data[0] = -10000;
    data[n] = -10000;
    data[2 * n] = -10000;
    data[3 * n] = 10000;
    data[1] = 0;
    data[n + 1] = 0;
    data[2 * n + 1] = 0;
    data[3 * n + 1] = 0;
    auto arena = buffer(d, UINT(data.size() * sizeof(float)), D3D11_BIND_UNORDERED_ACCESS);
    ctx->UpdateSubresource(arena.get(), 0, nullptr, data.data(), 0, 0);
    com_ptr<ID3D11UnorderedAccessView> output;
    check(d->CreateUnorderedAccessView(arena.get(), nullptr, output.put()));
    Args p;
    p.w = w;
    p.h = h;
    p.dst = n * 4;
    auto params = buffer(d, sizeof(p), D3D11_BIND_CONSTANT_BUFFER, &p);
    const char *entry = "packFg2Normal";
    if (mode == 2) {
        entry = "packFg2Plus";
    }
    if (mode == 3) {
        entry = "packFg2TwoNormal";
    }
    if (mode == 4) {
        entry = "packFg2TwoPlus";
    }
    auto code = shader(entry);
    com_ptr<ID3D11ComputeShader> cs;
    check(d->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, cs.put()));
    auto cb = params.get();
    auto uav = output.get();
    ctx->CSSetShader(cs.get(), nullptr, 0);
    ctx->CSSetConstantBuffers(0, 1, &cb);
    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    ctx->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
    ctx->ClearState();
    D3D11_BUFFER_DESC desc{UINT(data.size() * sizeof(float)), D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
    com_ptr<ID3D11Buffer> copy;
    check(d->CreateBuffer(&desc, nullptr, copy.put()));
    ctx->CopyResource(copy.get(), arena.get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    check(ctx->Map(copy.get(), 0, D3D11_MAP_READ, 0, &mapped));
    std::memcpy(data.data() + 4 * n, static_cast<float *>(mapped.pData) + 4 * n, 2 * n * sizeof(float));
    ctx->Unmap(copy.get(), 0);
    for (int i = 0; i < n; ++i) {
        double m = std::max(double(data[i]), std::max(double(data[n + i]), double(data[2 * n + i])));
        double a = std::exp(data[i] - m);
        double b = std::exp(data[n + i] - m);
        double c = std::exp(data[2 * n + i] - m);
        double s = a + b + c;
        double m4 = std::max(m, double(data[3 * n + i]));
        double e3 = std::exp(data[3 * n + i] - m4);
        double held = e3 / (s * std::exp(m - m4) + e3);
        if (held < 1.0 / 256.0) {
            held = 0;
        }
        if (!std::isfinite(data[4 * n + i]) || !std::isfinite(data[5 * n + i]) ||
            std::abs(data[4 * n + i] - (a + 0.5 * c) / s) > 0.000002 ||
            std::abs(data[5 * n + i] - held) > 0.000002) {
            return false;
        }
    }
    return true;
}

void resetHud(ID3D11DeviceContext *ctx, Network &net) {
    net.previousPair = false;
    UINT zero[4]{};
    if (net.history) {
        ctx->ClearUnorderedAccessViewUint(net.history.get(), zero);
    }
}
// t0 和 t1 已绑定本次用于插帧的两张源图。
void detectHud(ID3D11DeviceContext *ctx, const Network &net, int w, int h) {
    auto params = net.output.get();
    ctx->CSSetConstantBuffers(0, 1, &params);
    auto state = net.history.get();
    ctx->CSSetUnorderedAccessViews(1, 1, &state, nullptr);
    ctx->CSSetShader(net.detectHud.get(), nullptr, 0);
    if (net.hudWords) {
        ctx->Dispatch((w + 31) / 32, (h + 7) / 8, 1);
        ctx->CSSetShader(net.ageHud.get(), nullptr, 0);
        ctx->Dispatch((w + 255) / 256, (h + 7) / 8, 1);
    } else {
        ctx->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
    }
    ctx->CSSetShader(net.lockHud.get(), nullptr, 0);
    ctx->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
    state = nullptr;
    ctx->CSSetUnorderedAccessViews(1, 1, &state, nullptr);
}

void interpolate(ID3D11DeviceContext *ctx, Network &net, ID3D11ShaderResourceView *first,
                 ID3D11ShaderResourceView *second, ID3D11VertexShader *vs, ID3D11RenderTargetView *target, int w, int h,
                 int phase, int factor, ID3D11Query *split) {
    float time[4] = {0.5f, float(net.previousPair)};
    if (!net.linear) {
        time[0] = float(phase) / factor;
    }
    ctx->UpdateSubresource(net.time.get(), 0, nullptr, time, 0, 0);
    auto sampler = net.sampler.get();
    ctx->CSSetSamplers(0, 1, &sampler);
    ID3D11ShaderResourceView *input[] = {first,          second,         net.weights.get(),
                                         net.maps.get(), net.mask.get(), net.ages.get()};
    ctx->CSSetShaderResources(0, 3, input);
    if (net.history && phase == 1) {
        detectHud(ctx, net, w, h);
    }
    if (net.pinWords && phase == 1) {
        auto params = net.output.get();
        auto output = net.pinOutput.get();
        ctx->CSSetConstantBuffers(0, 1, &params);
        ctx->CSSetUnorderedAccessViews(1, 1, &output, nullptr);
        ctx->CSSetShader(net.pinStats.get(), nullptr, 0);
        ctx->Dispatch((w + 15) / 16, (h + 15) / 16, 1);
        output = nullptr;
        ctx->CSSetUnorderedAccessViews(1, 1, &output, nullptr);
    }
    auto arena = net.arena.get();
    ctx->CSSetUnorderedAccessViews(0, 1, &arena, nullptr);
    // 三倍和四倍插帧只需重算依赖时间的部分。
    size_t begin = 0;
    if (phase != 1) {
        begin = net.phaseStart;
        if (net.linear) {
            begin = net.plan.size();
        }
    }
    auto phaseTime = net.time.get();
    if (begin < net.plan.size()) {
        ctx->CSSetConstantBuffers(1, 1, &phaseTime);
    }
    int previous = -1;
    for (size_t i = begin; i < net.plan.size(); ++i) {
        if (split && int(i) == net.phaseStart) {
            ctx->End(split);
        }
        if (phase == 1 && net.pairSlices > 1 && int(i) == net.phaseStart / 2) {
            ctx->Flush();
        }
        auto &step = net.step(i);
        if (!step.x) {
            continue;
        }
        if (step.shader != previous) {
            ctx->CSSetShader(net.kernels[step.shader].get(), nullptr, 0);
        }
        previous = step.shader;
        auto params = step.args.get();
        ctx->CSSetConstantBuffers(0, 1, &params);
        ctx->Dispatch(step.x, step.y, step.z);
    }
    arena = nullptr;
    ctx->CSSetUnorderedAccessViews(0, 1, &arena, nullptr);
    if (net.linear) {
        time[0] = float(phase) / factor;
        time[2] = 1;
        ctx->UpdateSubresource(net.time.get(), 0, nullptr, time, 0, 0);
    }
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs, nullptr, 0);
    ctx->PSSetShader(net.generate.get(), nullptr, 0);
    ctx->PSSetShaderResources(0, 6, input);
    if (net.pinWords) {
        auto pin = net.pinInput.get();
        ctx->PSSetShaderResources(6, 1, &pin);
    }
    ctx->PSSetSamplers(0, 1, &sampler);
    ID3D11Buffer *params[] = {net.output.get(), net.time.get()};
    ctx->PSSetConstantBuffers(0, 2, params);
    D3D11_VIEWPORT viewport{0, 0, float(w), float(h), 0, 1};
    ctx->RSSetViewports(1, &viewport);
    ctx->OMSetRenderTargets(1, &target, nullptr);
    ctx->Draw(3, 0);
    ID3D11ShaderResourceView *none[6]{};
    ctx->PSSetShaderResources(0, 6, none);
    if (net.pinWords) {
        ctx->PSSetShaderResources(6, 1, none);
    }
    ctx->CSSetShaderResources(0, 3, none);
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
}
} // 命名空间 chihaya

namespace chihaya {
bool sceneCut(ID3D11DeviceContext *ctx, Network &net, ID3D11ShaderResourceView *a, ID3D11ShaderResourceView *b,
              double budgetMs) {
    if (!net.results || budgetMs <= 0) {
        return false;
    }
    UINT zeros[4]{};
    ctx->ClearUnorderedAccessViewUint(net.results.get(), zeros);
    auto result = net.results.get();
    ctx->CSSetUnorderedAccessViews(0, 1, &result, nullptr);
    auto sampler = net.sampler.get();
    ctx->CSSetSamplers(0, 1, &sampler);
    ID3D11ShaderResourceView *inputs[] = {a, b};
    ctx->CSSetShaderResources(0, 2, inputs);
    constexpr UINT groups[][3] = {{6, 3, 1}, {12, 9, 1}, {12, 9, 2}, {4, 1, 1}};
    if (net.rife) {
        auto args = net.output.get();
        ctx->CSSetConstantBuffers(0, 1, &args);
        ctx->CSSetShader(net.detector[0].get(), nullptr, 0);
        ctx->Dispatch(1, 1, 1);
    } else {
        for (int i = 0; i < 4; ++i) {
            ctx->CSSetShader(net.detector[i].get(), nullptr, 0);
            ctx->Dispatch(groups[i][0], groups[i][1], groups[i][2]);
        }
    }
    result = nullptr;
    ctx->CSSetUnorderedAccessViews(0, 1, &result, nullptr);
    ID3D11ShaderResourceView *none[2]{};
    ctx->CSSetShaderResources(0, 2, none);
    D3D11_BOX box{0, 0, 0, 40, 1, 1};
    ctx->CopySubresourceRegion(net.readback.get(), 0, 0, 0, 0, net.stats.get(), 0, &box);
    ctx->Flush();
    D3D11_MAPPED_SUBRESOURCE data{};
    auto start = std::chrono::steady_clock::now();
    for (;;) {
        auto hr = ctx->Map(net.readback.get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &data);
        if (hr != DXGI_ERROR_WAS_STILL_DRAWING) {
            check(hr);
            break;
        }
        if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() > budgetMs) {
            return false;
        }
        std::this_thread::yield();
    }
    UINT s[10];
    memcpy(s, data.pData, sizeof s);
    ctx->Unmap(net.readback.get(), 0);
    return classifyScene(net, s);
}
bool classifyScene(Network &net, const UINT *s) {
    if (net.rife) {
        net.mean = s[0] / 1000000.;
        return s[0] > 280000;
    }
    double mean = s[0] / (48. * 27 * 765), textured = std::max(1u, s[7]);
    double lost = s[8] / textured, astray = s[9] / textured;
    double moving = std::max({0.01, net.moving[0], net.moving[1], net.moving[2]});
    double rise = std::clamp(std::log(std::max(mean, 1e-12) / moving), -1., 3.);
    bool cut = mean > 0.06 && lost + 2 * astray + 0.2 * rise >= 1.55;
    double drift = (double(s[5]) - s[6]) / std::max(1u, s[5] + s[6]);
    bool flash = mean >= 0.045 && s[2] >= 32 && s[3] >= 0.15 * 216 && std::abs(drift) >= 0.9;
    bool fade = std::abs(drift) >= 0.9 && drift * net.drift >= 0.81 && mean <= 2 * net.mean;
    if (mean >= 0.0033) {
        net.moving[0] = net.moving[1];
        net.moving[1] = net.moving[2];
        net.moving[2] = mean;
    }
    net.drift = drift;
    net.mean = 0;
    if (mean >= 0.03) {
        net.mean = mean;
    }
    return ((cut || flash) && !fade) || (lost > 0.65 && astray > 0.4 && mean > 0.08);
}
} // 命名空间 chihaya
