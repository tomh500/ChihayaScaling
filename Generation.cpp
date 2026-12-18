// FlyHigh compute graph interpreter for D3D11. See NOTICE.txt.
#include "pch.h"
#include "ChihayaScaling.h"
#include "Generation.h"
#include "Resource.h"
#include <d3dcompiler.h>
#include <DirectXPackedVector.h>
#include <fstream>
#include <map>
#include <set>

namespace chihaya {
namespace {
void valid(bool ok) {
    if (!ok) throw std::runtime_error("engine.model");
}
void check(HRESULT result) {
    if (FAILED(result)) throw std::runtime_error("engine.streamInit");
}
struct Tensor {
    int base, w, h, c;
    int zeroStart = 0, zeroCount = 0;
};

com_ptr<ID3D11Buffer> buffer(ID3D11Device* d, UINT bytes, UINT flags, const void* init = nullptr, UINT stride = 4) {
    D3D11_BUFFER_DESC desc{bytes, init ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT, flags};
    if (flags != D3D11_BIND_CONSTANT_BUFFER) {
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride = stride;
    }
    D3D11_SUBRESOURCE_DATA data{init};
    com_ptr<ID3D11Buffer> result;
    check(d->CreateBuffer(&desc, init ? &data : nullptr, result.put()));
    return result;
}
com_ptr<ID3DBlob> shader(const char* name, bool pixel = false, int resource = IDR_GENERATION) {
    auto res = FindResourceW(nullptr, MAKEINTRESOURCEW(resource), RT_RCDATA);
    com_ptr<ID3DBlob> code, errors;
    const D3D_SHADER_MACRO options[] = {{"OUTPUT_PIXEL", "1"}, {nullptr, nullptr}};
    check(D3DCompile(LockResource(LoadResource(nullptr, res)), SizeofResource(nullptr, res), "Generation.hlsl",
                     pixel ? options : nullptr, nullptr, name, pixel ? "ps_5_0" : "cs_5_0",
                     D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code.put(), errors.put()));
    return code;
}

Json readJson(const fs::path& file) {
    valid(fs::file_size(file) < 1024 * 1024);
    std::ifstream input(file);
    return Json::parse(input);
}

// Frame B becomes A in the next pair. Match only frame-local operations, and
// only when the matching B dispatch comes later so its old result is intact.
std::map<int, int> encoderTwins(const Network& net) {
    std::map<int, int> twins;
    for (int i = 0; i < net.phaseStart; ++i) {
        auto& step = net.plan[i];
        auto p = step.constants;
        if (step.shader == 3 && p.param == 0) {
            p.param = 1;
        } else {
            if (step.shader != 1 && step.shader != 4 && p.op != 3 && p.op != 4 && p.op != 6) continue;
            if (!twins.contains(p.a)) continue;
            p.a = twins.at(p.a);
            if (p.op == 4) {
                if (!twins.contains(p.b)) continue;
                p.b = twins.at(p.b);
            }
        }
        for (int j = i + 1; j < net.phaseStart; ++j) {
            auto& other = net.plan[j];
            p.dst = other.constants.dst;
            if (step.shader == other.shader && step.z == other.z && p == other.constants) {
                twins.emplace(step.constants.dst, p.dst);
                break;
            }
        }
    }
    return twins;
}
} // namespace

Network loadNetwork(ID3D11Device* d, int width, int height, const Config& cfg) try {
    wchar_t exe[32768];
    valid(GetModuleFileNameW(nullptr, exe, 32768) > 0);
    auto path = fs::path(exe).parent_path() / "models";
    if (cfg.model == "flyhighfg2" || cfg.model == "flyhighfg2s") path /= cfg.model;
    auto graph = readJson(path / "graph.json");
    auto manifest = readJson(path / "flyhighfg.json");
    valid(graph.at("meta").at("model") == manifest.at("meta").at("model"));
    auto& tensors = manifest.at("tensors");
    int n = manifest.at("meta").at("n_params");
    valid(n > 0 && n < 4000000 && fs::file_size(path / "flyhighfg.bin") == 2ull * n);
    std::vector<unsigned short> half(n);
    std::ifstream input(path / "flyhighfg.bin", std::ios::binary);
    valid(bool(input.read(reinterpret_cast<char*>(half.data()), 2ll * n)));
    std::vector<float> weights(n);
    for (int i = 0; i < n; ++i) weights[i] = DirectX::PackedVector::XMConvertHalfToFloat(half[i]);

    Network net;
    weights.resize((n + 3) & ~3);
    // Group a tap's weights for four output channels into one aligned load.
    // The encoder and repeated refinement passes share the same packed kernels.
    std::map<std::tuple<int, int, int>, int> packed;
    auto packKernel = [&](int start, int inputs, int outputs) {
        auto key = std::tuple(start, inputs, outputs);
        if (auto it = packed.find(key); it != packed.end()) return it->second;
        int base = int(weights.size()) / 4;
        int taps = 9 * inputs;
        valid(weights.size() + size_t((outputs + 3) & ~3) * taps <= 16 * 1024 * 1024);
        for (int c = 0; c < outputs; c += 4)
            for (int i = 0; i < taps; ++i)
                for (int k = 0; k < 4; ++k)
                    weights.push_back(c + k < outputs ? weights[start + (c + k) * taps + i] : 0.f);
        packed.emplace(key, base);
        return base;
    };
    auto [w, h] = motionSize(width, height, cfg.fast, cfg.internal);
    if (!w) {
        w = width;
        h = height;
        if (std::max(w, h) > 960 && h > 480) std::tie(w, h) = motionSize(width, height, false, 480);
    }
    valid(w > 0 && h > 0 && w <= 16384 && h <= 16384);
    int pw = (w + 31) / 32 * 32, ph = (h + 31) / 32 * 32;
    int passes = cfg.passes > 0 ? cfg.passes : cfg.fast ? 1 : manifest.at("meta").at("default_K").get<int>();
    valid(passes >= 1 && passes <= 3);
    net.model = manifest.at("meta").at("model").get<std::string>();
    net.width = w;
    net.height = h;
    net.passes = passes;
    net.linear = cfg.linear;

    // Expand K refinements once. Slice and copy only create views. All other
    // destinations are disjoint so the GPU may read the old flow while updating it.
    std::vector<Json> ops;
    for (auto& op : graph.at("ops")) {
        if (op.at("op") == "repeat") {
            for (int i = 0; i < passes; ++i)
                for (auto& body : op.at("body")) ops.push_back(body);
        } else
            ops.push_back(op);
        valid(ops.size() <= 512);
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
    auto emit = [&](Args args, Tensor out, int shader = 0) {
        args.dst = out.base;
        args.w = out.w;
        args.h = out.h;
        if (shader == 1) args.count = out.c;
        // TODO(Plus): dev can drop the mode check when Plus becomes the default.
        // Keep the original kernel for stride two and partial 2x2 tiles. Both
        // kernels share FP32 packed weights, the graph and the frame cache.
        if (shader == 1 && cfg.plusOptimizations && args.stride == 1 && out.w % 2 == 0 && out.h % 2 == 0)
            net.plan.push_back({4, (out.w + 31) / 32, (out.h + 3) / 4, (out.c + 3) / 4, {}, args});
        else if (shader == 2)
            net.plan.push_back({shader, (out.w * out.h + 15) / 16, 2, 1, {}, args});
        else if (shader == 1)
            net.plan.push_back({shader, (out.w + 31) / 32, (out.h + 7) / 8, (out.c + 3) / 4, {}, args});
        else
            net.plan.push_back({shader, (out.w + 7) / 8, (out.h + 7) / 8, shader == 3 ? 1 : out.c, {}, args});
    };
    Tensor prior{};
    for (auto& op : ops) {
        std::string name = op.at("op"), key = op.at("out").at(0);
        if (name == "render_pix") break;
        auto arg = [&](int i) { return env.at(op.at("in").at(i).get<std::string>()); };
        auto weight = [&](int i, int64_t size) {
            auto& t = tensors.at(op.at("w").at(i).get<std::string>());
            int start = t.at("offset");
            valid(start >= 0 && size > 0 && start + size <= n);
            return start;
        };
        Args p;
        if (name == "interpolate" && op.at("scale") == 0.25) {
            p.op = 1;
            p.param = op.at("in").at(0) == "B";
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
            for (auto& s : op.at("in")) {
                auto v = env.at(s.get<std::string>());
                valid(v.w == x && v.h == y && v.c <= 512 - sum);
                sum += v.c;
            }
            auto dst = allocate(x, y, sum);
            int channel = 0;
            for (auto& s : op.at("in")) {
                auto v = env.at(s.get<std::string>());
                int base = dst.base + channel * x * y;
                // An entire tensor can be produced directly inside the concat.
                // Slices and inputs already placed elsewhere still need a copy.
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
                    if (start == dst.zeroStart + dst.zeroCount)
                        dst.zeroCount += v.zeroCount;
                    else if (v.zeroCount > dst.zeroCount) {
                        dst.zeroStart = start;
                        dst.zeroCount = v.zeroCount;
                    }
                }
                channel += v.c;
            }
            env[key] = dst;
            continue;
        }
        if (op.at("in").size() > 1) p.b = arg(1).base;
        if (name == "conv" || name == "conv2d" || name == "convex_upsample") {
            auto& shape = tensors.at(op.at("w").at(0).get<std::string>()).at("shape");
            int out = shape.at(0);
            valid(out > 0 && out <= 512 && shape.at(1) == c && shape.at(2) == 3 && shape.at(3) == 3);
            p.kernel = packKernel(weight(0, 9 * c * out), c, out);
            p.bias = weight(1, out);
            if (name == "conv") p.slope = weight(2, out);
            p.stride = op.value("stride", 1);
            p.offset = a.zeroStart;
            p.param = a.zeroCount;
            valid(p.stride == 1 || p.stride == 2);
            auto conv = allocate(x / p.stride, y / p.stride, out);
            emit(p, conv, 1);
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
            x *= 2;
            y *= 2;
        } else if (name == "avgpool") {
            p.op = 3;
            x /= 2;
            y /= 2;
        } else if (name == "add")
            p.op = 4;
        else if (name == "neg" || name == "scale") {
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
        } else if (name == "warp")
            p.op = 8;
        else if (name == "mul_t") {
            if (!net.phaseStart) net.phaseStart = int(net.plan.size());
            p.op = 9;
            p.param = op.at("mode") == "bwd";
        } else if (name == "contrail_feats" || name == "fill_t" || name == "contrail_plane") {
            bool features = name == "contrail_feats";
            c = features ? 12 : 1;
            if (name == "fill_t" && op.at("value").is_number()) {
                p.op = 10;
                p.value = op.at("value");
            } else if (cfg.contrail) {
                auto flow = env.at("flow");
                valid(flow.c == 4 && flow.w == x && flow.h == y);
                if (!net.trajectory) {
                    // Preserve the preceding pair before the encoder overwrites flow.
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
                if (!features) p.op = 19;
            } else if (!features) {
                p.op = 10;
                p.param = 1;
            }
        } else if (name == "film_modulate")
            p.op = 13;
        else if (name == "blend_weights") {
            p.op = 14;
            auto t = allocate(x, y, 2);
            emit(p, t);
            env[key] = {t.base, x, y, 1};
            env[op.at("out").at(1).get<std::string>()] = {t.base + x * y, x, y, 1};
            continue;
        } else if (name == "mul")
            p.op = 15;
        else if (name == "luma_grad") {
            p.op = 16;
            c = 1;
        } else if (name == "affine_out")
            p.op = 17;
        else if (name == "zeros")
            c = op.at("ch");
        else if (name == "gmatch") {
            valid(c == 64);
            p.kernel = weight(0, 1);
            c = 6;
        } else
            valid(name == "zeros_like");
        auto t = allocate(x, y, c);
        if (name == "zeros" || name == "zeros_like") t.zeroCount = c;
        emit(p, t, name == "gmatch" ? 2 : 0);
        env[key] = t;
    }
    auto flow = env.at("flow_tq"), vis = env.at("vis_tq");
    Args render;
    render.w = width;
    render.h = height;
    render.op = int(cfg.staticHud) + 2 * int(cfg.pin) + 4 * int(cfg.decisive);
    if (manifest.at("meta").value("render_sampling", "") == "bicubic") render.op |= 8;
    if (cfg.coherent) {
        // FH_V1 votes over a 32-pixel radius in output space. Reuse the
        // resulting map for all linear phases of the same source pair.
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
        auto state = buffer(d, cells * 4, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
        check(d->CreateUnorderedAccessView(state.get(), nullptr, net.history.put()));
        check(d->CreateShaderResourceView(state.get(), nullptr, net.ages.put()));
        auto cs = shader("detectHud");
        check(d->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, net.detectHud.put()));
        cs = shader("lockHud");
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
    render.param = env.contains("R_t") ? env.at("R_t").base : -1;
    render.sx = float(w);
    render.sy = float(h);
    // Every alias points to a later concat. Resolve in reverse allocation
    // order so nested concatenations and any views share the final address.
    used = 0;
    auto address = [&](int base) {
        auto it = std::prev(blocks.upper_bound(base));
        return it->second.physical + base - it->first;
    };
    for (auto it = blocks.rbegin(); it != blocks.rend(); ++it) {
        auto& block = it->second;
        if (block.alias >= 0)
            block.physical = address(block.alias);
        else {
            block.physical = used;
            used += block.size;
        }
    }
    // Keep only the A outputs still read outside its encoder, including views
    // into a tensor and tensors produced directly inside concatenations.
    auto twins = cfg.fast ? encoderTwins(net) : std::map<int, int>{};
    std::set<int> needed;
    if (!twins.empty()) {
        auto read = [&](int base) { needed.insert(std::prev(blocks.upper_bound(base))->first); };
        for (auto& step : net.plan) {
            auto& p = step.constants;
            if (twins.contains(p.dst)) continue;
            read(p.a);
            read(p.b);
        }
        read(render.a);
        read(render.b);
        if (render.param >= 0) read(render.param);
        net.carried.resize(net.phaseStart);
    }
    for (size_t i = 0; i < net.plan.size(); ++i) {
        auto& step = net.plan[i];
        auto& args = step.constants;
        int base = args.dst;
        args.dst = address(base);
        args.a = address(args.a);
        args.b = address(args.b);
        if (d) step.args = buffer(d, sizeof args, D3D11_BIND_CONSTANT_BUFFER, &args);
        if (i >= net.carried.size()) continue;
        auto it = twins.find(base);
        if (it == twins.end()) {
            net.carried[i] = step;
            continue;
        }
        auto& block = blocks.at(base);
        if (block.alias < 0 && !needed.contains(base)) continue;
        Args copy;
        copy.op = 5;
        copy.a = address(it->second);
        copy.dst = args.dst;
        copy.w = args.w;
        copy.h = args.h;
        auto& carry = net.carried[i];
        carry = {0, (copy.w + 7) / 8, (copy.h + 7) / 8, block.size / (copy.w * copy.h), {}, copy};
        if (d) carry.args = buffer(d, sizeof copy, D3D11_BIND_CONSTANT_BUFFER, &copy);
    }
    render.a = address(render.a);
    render.b = address(render.b);
    if (render.param >= 0) render.param = address(render.param);
    if (cfg.coherent) render.dst = address(render.dst);
    if (!d) {
        render.offset = !cfg.regions.empty();
        net.render = render;
        net.rawWeights = std::move(weights);
        net.arenaBytes = used * 4;
        return net;
    }
    auto weightsBuffer = buffer(d, UINT(weights.size() * 4), D3D11_BIND_SHADER_RESOURCE, weights.data(), 16);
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
    auto arena = buffer(d, used * 4, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
    check(d->CreateShaderResourceView(arena.get(), nullptr, net.maps.put()));
    check(d->CreateUnorderedAccessView(arena.get(), nullptr, net.arena.put()));
    for (size_t i = 0; i < graphKernelCount(cfg.plusOptimizations); ++i) {
        auto code = shader(graphKernels[i]);
        check(d->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, net.kernels[i].put()));
    }
    if (cfg.scene) {
        const char* steps[] = {"compare", "cells", "movement", "summarize"};
        for (int i = 0; i < 4; ++i) {
            auto cs = shader(steps[i], false, IDR_SCENE);
            check(d->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, net.detector[i].put()));
        }
        net.stats = buffer(d, 4 * (10 + 96 * 54 * 2 + 216), D3D11_BIND_UNORDERED_ACCESS);
        check(d->CreateUnorderedAccessView(net.stats.get(), nullptr, net.results.put()));
        D3D11_BUFFER_DESC staging{40, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
        check(d->CreateBuffer(&staging, nullptr, net.readback.put()));
    }
    auto ps = shader("generate", true);
    check(d->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, net.generate.put()));
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    check(d->CreateSamplerState(&sd, net.sampler.put()));
    return net;
} catch (const std::exception& e) {
    OutputDebugStringA(e.what());
    throw std::runtime_error("engine.model");
}

// 35 cells exercise both partial query groups and a partial key tile.
bool testMatch(ID3D11Device* d, ID3D11DeviceContext* ctx) {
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
    for (int i = 0; i < p.dst; ++i)
        if (i % n) data[i] = float((i * 31 + i / n * 13) % 97 - 48) / 32;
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
    std::memcpy(data.data() + p.dst, static_cast<float*>(mapped.pData) + p.dst, 6 * n * sizeof(float));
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
            auto nearValue = [&](int c, double v) { return std::abs(data[p.dst + c * n + i] - v) < 0.0001; };
            if (!nearValue(2 * dir, sx / sum - i % w) || !nearValue(2 * dir + 1, sy / sum - i / w) ||
                !nearValue(4 + dir, peak / sum))
                return false;
        }
    }
    return true;
}

void resetHud(ID3D11DeviceContext* ctx, Network& net) {
    net.previousPair = false;
    UINT zero[4]{};
    if (net.history) ctx->ClearUnorderedAccessViewUint(net.history.get(), zero);
}
// CS inputs t0 and t1 are the same pair that will be used for interpolation.
void detectHud(ID3D11DeviceContext* ctx, const Network& net, int w, int h) {
    auto params = net.output.get();
    ctx->CSSetConstantBuffers(0, 1, &params);
    auto state = net.history.get();
    ctx->CSSetUnorderedAccessViews(1, 1, &state, nullptr);
    for (auto cs : {net.detectHud.get(), net.lockHud.get()}) {
        ctx->CSSetShader(cs, nullptr, 0);
        ctx->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
    }
    state = nullptr;
    ctx->CSSetUnorderedAccessViews(1, 1, &state, nullptr);
}

void interpolate(ID3D11DeviceContext* ctx, Network& net, ID3D11ShaderResourceView* first,
                 ID3D11ShaderResourceView* second, ID3D11VertexShader* vs, ID3D11RenderTargetView* target, int w, int h,
                 int phase, int factor, ID3D11Query* split) {
    float time[4] = {net.linear ? 0.5f : float(phase) / factor, net.previousPair ? 1.f : 0.f};
    ctx->UpdateSubresource(net.time.get(), 0, nullptr, time, 0, 0);
    auto sampler = net.sampler.get();
    ctx->CSSetSamplers(0, 1, &sampler);
    ID3D11ShaderResourceView* input[] = {first,          second,         net.weights.get(),
                                         net.maps.get(), net.mask.get(), net.ages.get()};
    ctx->CSSetShaderResources(0, 3, input);
    if (net.history && phase == 1) detectHud(ctx, net, w, h);
    auto arena = net.arena.get();
    ctx->CSSetUnorderedAccessViews(0, 1, &arena, nullptr);
    // Only the time-dependent portion needs to run again for 3x/4x.
    size_t begin = phase == 1 ? 0 : net.linear ? net.plan.size() : net.phaseStart;
    auto phaseTime = net.time.get();
    if (begin < net.plan.size()) ctx->CSSetConstantBuffers(1, 1, &phaseTime);
    int previous = -1;
    for (size_t i = begin; i < net.plan.size(); ++i) {
        if (split && int(i) == net.phaseStart) ctx->End(split);
        auto& step = net.step(i);
        if (!step.x) continue;
        if (step.shader != previous) ctx->CSSetShader(net.kernels[step.shader].get(), nullptr, 0);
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
    ctx->PSSetSamplers(0, 1, &sampler);
    ID3D11Buffer* params[] = {net.output.get(), net.time.get()};
    ctx->PSSetConstantBuffers(0, 2, params);
    D3D11_VIEWPORT viewport{0, 0, float(w), float(h), 0, 1};
    ctx->RSSetViewports(1, &viewport);
    ctx->OMSetRenderTargets(1, &target, nullptr);
    ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none[6]{};
    ctx->PSSetShaderResources(0, 6, none);
    ctx->CSSetShaderResources(0, 3, none);
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
}
} // namespace chihaya

namespace chihaya {
bool sceneCut(ID3D11DeviceContext* ctx, Network& net, ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b,
              double budgetMs) {
    if (!net.results || budgetMs <= 0) return false;
    UINT zeros[4]{};
    ctx->ClearUnorderedAccessViewUint(net.results.get(), zeros);
    auto result = net.results.get();
    ctx->CSSetUnorderedAccessViews(0, 1, &result, nullptr);
    auto sampler = net.sampler.get();
    ctx->CSSetSamplers(0, 1, &sampler);
    ID3D11ShaderResourceView* inputs[] = {a, b};
    ctx->CSSetShaderResources(0, 2, inputs);
    constexpr UINT groups[][3] = {{6, 3, 1}, {12, 9, 1}, {12, 9, 2}, {4, 1, 1}};
    for (int i = 0; i < 4; ++i) {
        ctx->CSSetShader(net.detector[i].get(), nullptr, 0);
        ctx->Dispatch(groups[i][0], groups[i][1], groups[i][2]);
    }
    result = nullptr;
    ctx->CSSetUnorderedAccessViews(0, 1, &result, nullptr);
    ID3D11ShaderResourceView* none[2]{};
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
        if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() > budgetMs)
            return false;
        std::this_thread::yield();
    }
    UINT s[10];
    memcpy(s, data.pData, sizeof s);
    ctx->Unmap(net.readback.get(), 0);
    return classifyScene(net, s);
}
bool classifyScene(Network& net, const UINT* s) {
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
    net.mean = mean >= 0.03 ? mean : 0;
    return ((cut || flash) && !fade) || (lost > 0.65 && astray > 0.4 && mean > 0.08);
}
} // namespace chihaya
