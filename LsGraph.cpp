#include "pch.h"
#ifdef _WIN32
#include "LsGraph.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <stdexcept>

namespace chihaya {
using winrt::com_ptr;
namespace {
using Planes = std::vector<int>;
using Words = std::array<unsigned, 12>;
struct Plane {
    int w, h;
    DXGI_FORMAT format;
    bool history = false;
    int first = -1, last = -1, slot = -1;
};
struct Storage {
    com_ptr<ID3D11Texture2D> texture;
    com_ptr<ID3D11ShaderResourceView> srv;
    com_ptr<ID3D11UnorderedAccessView> uav;
};
struct Step {
    int shader, gx, gy;
    Planes in, out;
    int cb = 0;
    int sampler = 0;
    UINT bind = 0, clear = 0;
};
struct Rotation {
    int old, next;
};
void requireGraph(bool ok) {
    if (!ok) {
        throw std::runtime_error("engine.lsGraph");
    }
}
int up(int n, int d) {
    return (n + d - 1) / d;
}
Planes join(std::initializer_list<Planes> parts) {
    Planes v;
    for (const auto& a : parts) {
        v.insert(v.end(), a.begin(), a.end());
    }
    return v;
}
constexpr auto rgba = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr auto mask = DXGI_FORMAT_R8_UNORM;
constexpr auto half1 = DXGI_FORMAT_R16_FLOAT;
constexpr auto half2 = DXGI_FORMAT_R16G16_FLOAT;
constexpr auto half4 = DXGI_FORMAT_R16G16B16A16_FLOAT;
}

struct LsGraph12;
struct LsGraph {
    std::shared_ptr<LsGraph12> dx12;
    std::vector<int> owner;
    std::string model, renderer;
    int w = 0, h = 0, factor = 0, levels = 0, scale = 0;
    bool fast = false, plus = false;
    int route = 0;
    std::string weightHash;
    int endFrame = 0, endPair = 0;
    int start[21]{}, end[21]{};
    int output = 0;
    uint64_t bytes = 0;
    std::vector<Plane> planes;
    std::vector<Storage> pool;
    std::vector<Step> steps;
    std::vector<Rotation> rotate;
    std::vector<Words> data;
    std::vector<com_ptr<ID3D11Buffer>> constants;
    com_ptr<ID3D11ComputeShader> kernels[234];
    com_ptr<ID3D11SamplerState> sampler[4];
    bool fresh = true;
};

namespace {
int plane(LsGraph& g, int w, int h, DXGI_FORMAT format) {
    requireGraph(w > 0 && h > 0);
    g.planes.push_back({w, h, format});
    return int(g.planes.size()) - 1;
}
Planes batch(LsGraph& g, int w, int h, int n, DXGI_FORMAT format = rgba) {
    Planes ids;
    for (int i = 0; i < n; ++i) {
        ids.push_back(plane(g, w, h, format));
    }
    return ids;
}
// 轮转只交换槽号，跨帧特征和遮罩不参与临时纹理复用。
Planes previous(LsGraph& g, const Planes& a) {
    Planes ids;
    for (int i : a) {
        auto p = g.planes.at(i);
        int j = plane(g, p.w, p.h, p.format);
        g.planes[i].history = true;
        g.planes[j].history = true;
        g.rotate.push_back({j, i});
        ids.push_back(j);
    }
    return ids;
}
int constant(LsGraph& g, const Words& data) {
    for (int i = 0; i < int(g.data.size()); ++i) {
        if (g.data[i] == data) {
            return i;
        }
    }
    g.data.push_back(data);
    return int(g.data.size()) - 1;
}
void emit(LsGraph& g, int shader, const Planes& in, const Planes& out, int cb, int x = 8, int y = 8) {
    requireGraph(!out.empty() && out.size() <= 8 && in.size() <= 16);
    auto p = g.planes.at(out[0]);
    g.steps.push_back({shader, up(p.w, x), up(p.h, y), in, out, cb});
}
Planes layer(LsGraph& g, int shader, const Planes& in, int w, int h, int n, int cb, int y = 8) {
    auto out = batch(g, w, h, n);
    emit(g, shader, in, out, cb, 8, y);
    return out;
}
unsigned bits(float x) {
    return std::bit_cast<unsigned>(x);
}

// 4.0 的每个源帧先编码一次。每对帧的正向、反向场给所有插值时刻共用。
void graph40(LsGraph& g) {
    Words data{};
    data[4] = bits(100.f / g.scale);
    int cb = constant(g, data);
    int w = g.w * g.scale / 100;
    int h = g.h * g.scale / 100;
    // 构建 27515791 的 4.0 在两个 Fast 档都调度同一组核，按光流比例确定尺寸。
    int levels = 7;
    if (h >= 512) {
        levels = 8;
    }
    if (h >= 1024) {
        levels = 9;
    }
    g.levels = levels;
    Planes color = batch(g, g.w, g.h, 1);
    auto oldColor = previous(g, color);
    Planes pyramid;
    for (int i = 0; i < levels; ++i) {
        pyramid.push_back(plane(g, up(w, 1 << i), up(h, 1 << i), rgba));
    }
    Planes base = color;
    base.insert(base.end(), pyramid.begin(), pyramid.begin() + 7);
    emit(g, 202, {0}, base, cb, 64, 64);
    if (levels > 7) {
        Planes tail(pyramid.begin() + 7, pyramid.end());
        emit(g, 203, {pyramid[6]}, tail, cb, 4, 4);
    }
    Planes features[9], old[9], fine, oldFine;
    for (int i = levels - 1; i >= 0; --i) {
        int x = up(w, 2 << i);
        int y = up(h, 2 << i);
        auto a = layer(g, 218, {pyramid[i]}, x, y, 2, cb);
        auto b = layer(g, 219, a, x, y, 2, cb);
        auto c = layer(g, 220, join({a, b}), x, y, 2, cb);
        if (i == 0) {
            fine = c;
            oldFine = previous(g, c);
        }
        x = up(x, 2);
        y = up(y, 2);
        auto d = layer(g, 221, c, x, y, 4, cb);
        auto e = layer(g, 222, join({c, d}), x, y, 4, cb);
        features[i] = layer(g, 223, e, x, y, 4, cb);
        old[i] = previous(g, features[i]);
    }
    int x = up(w, 2);
    int y = up(h, 2);
    auto a = layer(g, 229, join({oldFine, fine}), x, y, 2, cb);
    int state = plane(g, x, y, half1);
    g.planes[state].history = true;
    int confidence = plane(g, x, y, mask);
    auto b = layer(g, 230, join({a, {state}}), up(x, 2), up(y, 2), 2, cb);
    b = layer(g, 231, b, up(x, 2), up(y, 2), 2, cb);
    b = layer(g, 232, b, up(x, 2), up(y, 2), 2, cb);
    emit(g, 233, b, {confidence, state}, cb);
    g.endFrame = int(g.steps.size());
    Planes flow[2], detail[2], weight[2];
    for (int i = levels - 1; i >= 0; --i) {
        x = up(w, 4 << i);
        y = up(h, 4 << i);
        int u = up(x, 2);
        int v = up(y, 2);
        Planes pair[2] = {join({old[i], features[i]}), join({features[i], old[i]})};
        for (int j = 0; j < 2; ++j) {
            auto t = layer(g, 207, join({pair[j], flow[j]}), x, y, 3, cb, 4);
            for (int k = 208; k <= 211; ++k) {
                t = layer(g, k, t, u, v, 4, cb, 4);
            }
            t = layer(g, 206, t, x, y, 4, cb, 4);
            auto next = batch(g, x, y, 1, half2);
            emit(g, 212, join({t, flow[j]}), next, cb, 8, 4);
            flow[j] = next;
        }
        if (i < 3) {
            for (int j = 0; j < 2; ++j) {
                auto t = layer(g, 213, join({pair[j], detail[j]}), x, y, 4, cb, 4);
                for (int k = 214; k <= 216; ++k) {
                    t = layer(g, k, t, u, v, 4, cb, 4);
                }
                t = layer(g, 206, t, x, y, 4, cb, 4);
                auto next = batch(g, x, y, 1, half2);
                emit(g, 217, join({t, detail[j]}), next, cb, 8, 4);
                detail[j] = next;
            }
        }
        for (int j = 0; j < 2; ++j) {
            auto t = layer(g, 224, join({pair[j], flow[j], detail[j]}), x, y, 2, cb, 4);
            for (int k = 225; k <= 227; ++k) {
                t = layer(g, k, t, u, v, 2, cb, 4);
            }
            t = layer(g, 206, t, x, y, 2, cb, 4);
            auto next = batch(g, x, y, 2, half1);
            emit(g, 228, join({t, weight[j]}), next, cb, 8, 4);
            weight[j] = next;
        }
    }
    auto refined = batch(g, x, y, 2, half1);
    emit(g, 204, join({detail[0], detail[1], {weight[0][1], weight[1][1]}}), refined, cb);
    g.steps.back().gx = up(g.w, 64);
    g.steps.back().gy = up(g.h, 64);
    g.endPair = int(g.steps.size());
    auto blend = join({oldColor, color, flow[0], flow[1], detail[0], detail[1],
                       {weight[0][0], weight[1][0], weight[0][1], weight[1][1]}, refined, {confidence}});
    for (int i = 1; i < g.factor; ++i) {
        data[5] = bits(float(i) / g.factor);
        g.start[i] = int(g.steps.size());
        emit(g, 205, blend, {g.output}, constant(g, data), 16, 16);
        // 原版第二个及后续相位在呈现后沿用点采样，首个相位用线性采样。
        if (i > 1) {
            g.steps.back().sampler = 2;
        }
        g.end[i] = int(g.steps.size());
    }
}

// 3.1 每个时刻独立推算。最细一级保留三个源帧的特征，其他层保留两帧。
void graph31(LsGraph& g) {
    int offset = 0;
    int channels = 4;
    if (g.fast) {
        offset = 23;
        channels = 2;
    }
    int w = g.w * g.scale / 100;
    int h = g.h * g.scale / 100;
    int levels = 6;
    if (h >= 512) {
        levels = 7;
    }
    g.levels = levels;
    Words data{};
    data[6] = bits(1.f / (float(g.scale) / 100.f));
    data[8] = bits(.5f);
    int cb = constant(g, data);
    auto color = layer(g, 153, {0}, g.w, g.h, 1, cb);
    auto oldColor = previous(g, color);
    Planes pyramid;
    for (int i = 0; i < 7; ++i) {
        pyramid.push_back(plane(g, w >> i, h >> i, mask));
    }
    emit(g, 154, color, pyramid, cb, 64, 64);
    Planes feature[7], old[7], oldest;
    for (int i = levels - 1; i >= 0; --i) {
        int x = up(w >> i, 2);
        int y = up(h >> i, 2);
        data[2] = i == levels - 1;
        data[3] = i == 2;
        int level = constant(g, data);
        auto t = layer(g, offset + 166, {pyramid[i]}, x, y, channels / 2, level);
        t = layer(g, offset + 167, t, x, y, channels / 2, level);
        x = up(x, 2);
        y = up(y, 2);
        t = layer(g, offset + 168, t, x, y, channels, level);
        feature[i] = layer(g, offset + 169, t, x, y, channels, level);
        old[i] = previous(g, feature[i]);
        if (i == 0) {
            oldest = previous(g, old[i]);
        }
    }
    int x = up(w, 4);
    int y = up(h, 4);
    auto t = join({oldest, old[0], feature[0]});
    for (int k = 174; k <= 177; ++k) {
        t = layer(g, offset + k, t, x, y, 2, cb);
        if (k == 174) {
            g.steps.back().sampler = 3;
        }
    }
    Planes confidence;
    for (int i = 0; i < 6; ++i) {
        confidence.push_back(plane(g, x >> i, y >> i, mask));
    }
    emit(g, offset + 178, t, confidence, cb, 32, 32);
    g.endFrame = int(g.steps.size());
    g.endPair = g.endFrame;
    for (int phase = 1; phase < g.factor; ++phase) {
        g.start[phase] = int(g.steps.size());
        data[7] = bits(float(phase) / g.factor);
        Planes flow, detail, weight;
        for (int i = levels - 1; i >= 0; --i) {
            x = up(w >> i, 4);
            y = up(h >> i, 4);
            data[2] = i == levels - 1;
            data[3] = i == 2;
            int level = constant(g, data);
            int c = std::min(i, 5);
            auto pair = join({old[i], feature[i]});
            auto coarse = flow;
            auto secondary = detail;
            int count = 1;
            if (i <= 2) {
                count = 2;
            }
            for (int j = 0; j < count; ++j) {
                auto input = coarse;
                if (j == 1) {
                    input = secondary;
                }
                auto a = layer(g, offset + 156, join({pair, input}), x, y, 3, level);
                g.steps.back().sampler = 3;
                int k = offset + 158 + j * 4;
                for (int l = 0; l < 3; ++l) {
                    a = layer(g, k + l, a, x, y, channels, level);
                }
                // 首层的光流槽为空，后面的遮罩槽编号不能前移。
                if (input.empty()) {
                    input.push_back(-1);
                }
                auto next = batch(g, x, y, 1, half4);
                emit(g, k + 3, join({a, input, {confidence[c]}}), next, level);
                if (j == 0) {
                    flow = next;
                } else if (j == 1) {
                    detail = next;
                }
            }
            if (i <= 2) {
                auto a = layer(g, offset + 157, join({pair, coarse, secondary}), x, y, channels / 2, level);
                g.steps.back().sampler = 3;
                for (int k = 170; k <= 172; ++k) {
                    a = layer(g, offset + k, a, x, y, channels / 2, level);
                }
                auto next = batch(g, x, y, 1, half4);
                emit(g, offset + 173, join({a, weight}), next, level);
                weight = next;
            }
        }
        emit(g, 155, join({oldColor, color, flow, detail, weight}), {g.output}, constant(g, data), 16, 16);
        g.end[phase] = int(g.steps.size());
    }
}

// 2 代的 1/2、1/3 和 1/4 时刻有独立权重。对称时刻反转帧对。
void graph20(LsGraph& g) {
    int levels = 5;
    if (g.h >= 512) {
        levels = 6;
    }
    g.levels = levels;
    int unit = 4 << (levels - 1);
    int w = up(g.w, unit) * unit;
    int h = up(g.h, unit) * unit;
    Words data{};
    data[2] = bits(1.f / g.w);
    data[3] = bits(1.f / g.h);
    data[4] = bits(1.f / w);
    data[5] = bits(1.f / h);
    data[9] = bits(1.f);
    int cb = constant(g, data);
    auto color = layer(g, 140, {0}, g.w, g.h, 1, cb);
    auto oldColor = previous(g, color);
    Planes pyramid;
    for (int i = 0; i < 7; ++i) {
        pyramid.push_back(plane(g, w >> i, h >> i, mask));
    }
    emit(g, 141, color, pyramid, cb, 64, 64);
    auto old = previous(g, pyramid);
    auto older = previous(g, {old[0]});
    auto oldest = previous(g, older);
    auto t = layer(g, 71, {oldest[0], older[0], old[0], pyramid[0]}, w / 2, h / 2, 2, cb);
    t = layer(g, 72, t, w / 2, h / 2, 2, cb);
    for (int k = 73; k <= 78; ++k) {
        t = layer(g, k, t, w / 4, h / 4, 4, cb);
    }
    Planes confidence;
    for (int i = 0; i < 6; ++i) {
        confidence.push_back(plane(g, w >> (i + 2), h >> (i + 2), mask));
    }
    emit(g, 79, t, confidence, cb, 32, 32);
    g.endFrame = int(g.steps.size());
    g.endPair = g.endFrame;
    for (int phase = 1; phase < g.factor; ++phase) {
        g.start[phase] = int(g.steps.size());
        int blend = 0;
        if (phase * 2 == g.factor) {
            blend = 80;
        } else if (g.factor == 3) {
            blend = 100;
        } else if (g.factor == 4) {
            blend = 120;
        }
        requireGraph(blend != 0);
        int conv = blend + 1;
        int low = 3, high = 6;
        if (g.fast) {
            conv = blend + 10;
            low = 2;
            high = 3;
        }
        bool reverse = phase * 2 > g.factor;
        Planes field;
        for (int i = levels - 1; i >= 0; --i) {
            int x = w >> i;
            int y = h >> i;
            data[4] = bits(1.f / x);
            data[5] = bits(1.f / y);
            data[6] = i == levels - 1;
            int level = constant(g, data);
            Planes pair = {old[i], pyramid[i]};
            if (reverse) {
                std::swap(pair[0], pair[1]);
            }
            if (!field.empty()) {
                auto warp = batch(g, x, y, 2, mask);
                emit(g, blend + 19, {pair[0], pair[1], field[0]}, warp, level, 16, 16);
                pair = {warp[0], warp[1], field[1]};
            }
            t = layer(g, conv, pair, x / 2, y / 2, low, level);
            t = layer(g, conv + 1, t, x / 2, y / 2, low, level);
            for (int k = 2; k <= 7; ++k) {
                t = layer(g, conv + k, t, x / 4, y / 4, high, level);
            }
            auto next = Planes{plane(g, x / 4, y / 4, half2), plane(g, x / 4, y / 4, half1)};
            if (field.empty()) {
                field = {-1, -1};
            }
            emit(g, conv + 8, join({t, field, {confidence[i]}}), next, level);
            field = next;
        }
        Planes pair = {oldColor[0], color[0]};
        if (reverse) {
            std::swap(pair[0], pair[1]);
        }
        emit(g, blend, join({pair, field}), {g.output}, cb, 16, 16);
        g.end[phase] = int(g.steps.size());
    }
}

// 只解析已锁定的整份镜像。每个着色器的序号是该构建中 DXBC 容器的文件顺序。
// 序号只对已核验的 3.3.0.0 快照有效。视图借用原始字节，仅供当次创建着色器。
using Bytecode = std::array<D3D12_SHADER_BYTECODE, 234>;
Bytecode shaderViews(const LsGraph& g, std::string_view image) {
    Bytecode code{};
    bool wanted[234]{};
    for (const auto& step : g.steps) {
        requireGraph(step.shader >= 0 && step.shader < 234);
        wanted[step.shader] = true;
    }
    int n = 0;
    size_t pos = 0;
    while ((pos = image.find("DXBC", pos)) != std::string_view::npos) {
        requireGraph(image.size() - pos >= 32 && n < 234);
        uint32_t size = 0;
        std::memcpy(&size, image.data() + pos + 24, sizeof(size));
        requireGraph(size >= 32 && size <= image.size() - pos);
        if (wanted[n]) {
            code[n] = {image.data() + pos, size};
        }
        pos += size;
        ++n;
    }
    requireGraph(n == 234);
    return code;
}
void createKernels(LsGraph& g, ID3D11Device* d, std::string_view image) {
    auto code = shaderViews(g, image);
    for (int i = 0; i < int(code.size()); ++i) {
        if (code[i].BytecodeLength) {
            requireGraph(SUCCEEDED(d->CreateComputeShader(code[i].pShaderBytecode, code[i].BytecodeLength, nullptr,
                                                          g.kernels[i].put())));
        }
    }
    for (auto& words : g.data) {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(words);
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        D3D11_SUBRESOURCE_DATA data{words.data()};
        com_ptr<ID3D11Buffer> b;
        requireGraph(SUCCEEDED(d->CreateBuffer(&desc, &data, b.put())));
        g.constants.push_back(std::move(b));
    }
    D3D11_SAMPLER_DESC s{};
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
    requireGraph(SUCCEEDED(d->CreateSamplerState(&s, g.sampler[0].put())));
    // 3.1 的历史与运动特征入口把纹理外部解释为白色，其余层使用黑色。
    std::fill_n(s.BorderColor, 4, 1.f);
    requireGraph(SUCCEEDED(d->CreateSamplerState(&s, g.sampler[3].put())));
    std::fill_n(s.BorderColor, 4, 0.f);
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    requireGraph(SUCCEEDED(d->CreateSamplerState(&s, g.sampler[2].put())));
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    requireGraph(SUCCEEDED(d->CreateSamplerState(&s, g.sampler[1].put())));
}

void planBindings(LsGraph& g, int first, int last) {
    // Plus 用单次绑定覆盖上一层的 SRV，多余尾槽置空。每一步仍要先解绑 UAV。
    UINT previous = 0;
    for (int i = first; i < last; ++i) {
        auto& step = g.steps[i];
        UINT n = UINT(step.in.size());
        step.bind = n;
        step.clear = n;
        if (g.plus) {
            step.bind = std::max(n, previous);
            if (i + 1 < last) {
                step.clear = 0;
            }
            previous = n;
        }
    }
}

void planStorage(LsGraph& g) {
    for (int i = 0; i < int(g.steps.size()); ++i) {
        const auto& s = g.steps[i];
        for (int k : s.out) {
            auto& p = g.planes.at(k);
            if (p.first < 0) {
                p.first = i;
            }
            p.last = i;
        }
        for (int k : s.in) {
            if (k > 0) {
                auto& p = g.planes.at(k);
                requireGraph(p.history || p.first >= 0);
                p.last = i;
            }
        }
    }
    // 同尺寸、同格式且活跃区间不相交才可复用。读写同一步时绝不共用。
    auto& owner = g.owner;
    for (int k = 1; k < int(g.planes.size()); ++k) {
        auto& p = g.planes[k];
        if (!p.history) {
            for (int i = 0; i < int(owner.size()); ++i) {
                const auto& q = g.planes[owner[i]];
                if (!q.history && q.last < p.first && p.w == q.w && p.h == q.h && p.format == q.format) {
                    p.slot = i;
                    owner[i] = k;
                    break;
                }
            }
        }
        if (p.slot >= 0) {
            continue;
        }
        int bytes = 4;
        if (p.format == mask) {
            bytes = 1;
        } else if (p.format == half1) {
            bytes = 2;
        } else if (p.format == half4) {
            bytes = 8;
        }
        g.bytes += uint64_t(p.w) * p.h * bytes;
        p.slot = int(owner.size());
        owner.push_back(k);
    }
}
void storage(LsGraph& g, ID3D11Device* d) {
    for (int id : g.owner) {
        auto& p = g.planes[id];
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = p.w;
        desc.Height = p.h;
        desc.Format = p.format;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        Storage a;
        requireGraph(SUCCEEDED(d->CreateTexture2D(&desc, nullptr, a.texture.put())));
        requireGraph(SUCCEEDED(d->CreateShaderResourceView(a.texture.get(), nullptr, a.srv.put())));
        requireGraph(SUCCEEDED(d->CreateUnorderedAccessView(a.texture.get(), nullptr, a.uav.put())));
        g.pool.push_back(std::move(a));
    }
}

void execute(LsGraph& g, ID3D11DeviceContext* ctx, int first, int last, ID3D11ShaderResourceView* src) {
    ID3D11SamplerState* samplers[] = {g.sampler[0].get(), g.sampler[1].get()};
    int sampling = g.steps[first].sampler;
    samplers[0] = g.sampler[sampling].get();
    ctx->CSSetSamplers(0, 2, samplers);
    ID3D11ShaderResourceView* none[16]{};
    ID3D11UnorderedAccessView* empty[8]{};
    int bound = -1;
    for (int i = first; i < last; ++i) {
        auto& s = g.steps[i];
        ID3D11ShaderResourceView* in[16]{};
        ID3D11UnorderedAccessView* out[8]{};
        for (int j = 0; j < int(s.in.size()); ++j) {
            int k = s.in[j];
            if (k == 0) {
                in[j] = src;
            } else if (k > 0) {
                in[j] = g.pool[g.planes[k].slot].srv.get();
            }
        }
        for (int j = 0; j < int(s.out.size()); ++j) {
            out[j] = g.pool[g.planes[s.out[j]].slot].uav.get();
        }
        if (sampling != s.sampler) {
            sampling = s.sampler;
            auto* state = g.sampler[sampling].get();
            ctx->CSSetSamplers(0, 1, &state);
        }
        if (bound != s.cb) {
            auto* cb = g.constants[s.cb].get();
            ctx->CSSetConstantBuffers(0, 1, &cb);
            bound = s.cb;
        }
        ctx->CSSetShader(g.kernels[s.shader].get(), nullptr, 0);
        ctx->CSSetShaderResources(0, s.bind, in);
        ctx->CSSetUnorderedAccessViews(0, UINT(s.out.size()), out, nullptr);
        ctx->Dispatch(s.gx, s.gy, 1);
        ctx->CSSetUnorderedAccessViews(0, UINT(s.out.size()), empty, nullptr);
        if (s.clear) {
            ctx->CSSetShaderResources(0, s.clear, none);
        }
    }
    ctx->CSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* buffer = nullptr;
    ctx->CSSetConstantBuffers(0, 1, &buffer);
    ID3D11SamplerState* blank[2]{};
    ctx->CSSetSamplers(0, 2, blank);
}
}


// 图号按模型和 Fast 保留不同个位。百位标识后端，千位标识 Plus。
// 仅用于建图和报告，不能根据图号范围推断模型能力或替代精确校验。
int selectLsGraph(const Config& c, const LsWeights& weights) {
    int standard = c.implementationStandard;
    if (standard == 2147483647) {
        if (!c.fg || c.scaling || c.hdr || c.adaptive || c.pacer || c.frayxel || c.fsr3() ||
            c.factor < 2 || c.factor > 20 || weights.image().size() != 6267904) {
            return 0;
        }
        auto digest = weights.digest();
        auto image3300 = "91BF76C28891DE37B93EBF34C21B4F195DA518A0A6F69E9F5DD642E04BB0D540";
        if (c.model == "lsfg4") {
            if (weights.build() == 27515791 && digest == image3300) {
                int graph = 40;
                if (c.fast) {
                    graph = 41;
                }
                if (c.renderer == "dx11") {
                    if (c.plusOptimizations) {
                        return graph + 1000;
                    }
                    return graph;
                } else if (c.renderer == "dx11-enhanced") {
                    if (c.plusOptimizations) {
                        return graph + 1100;
                    }
                    return graph + 100;
                } else if (c.renderer == "dx12") {
                    if (c.plusOptimizations) {
                        return graph + 1200;
                    }
                    return graph + 200;
#ifdef CHI_VULKAN
                } else if (c.renderer == "vulkan" && !c.dxgi) {
                    if (c.plusOptimizations) {
                        return graph + 1300;
                    }
                    return graph + 300;
#endif
                }
            }
        } else if (c.model == "lsfg") {
            if (weights.build() == 27515791 && digest == image3300) {
                int graph = 30;
                if (c.fast) {
                    graph = 31;
                }
                if (c.renderer == "dx11") {
                    if (c.plusOptimizations) {
                        return graph + 1000;
                    }
                    return graph;
                } else if (c.renderer == "dx11-enhanced") {
                    if (c.plusOptimizations) {
                        return graph + 1100;
                    }
                    return graph + 100;
                } else if (c.renderer == "dx12") {
                    if (c.plusOptimizations) {
                        return graph + 1200;
                    }
                    return graph + 200;
#ifdef CHI_VULKAN
                } else if (c.renderer == "vulkan" && !c.dxgi) {
                    if (c.plusOptimizations) {
                        return graph + 1300;
                    }
                    return graph + 300;
#endif
                }
            }
        } else if (c.model == "lsfg2") {
            if (weights.build() == 27515791 && digest == image3300 && c.factor <= 4) {
                int graph = 20;
                if (c.fast) {
                    graph = 21;
                }
                if (c.renderer == "dx11") {
                    if (c.plusOptimizations) {
                        return graph + 1000;
                    }
                    return graph;
                } else if (c.renderer == "dx11-enhanced") {
                    if (c.plusOptimizations) {
                        return graph + 1100;
                    }
                    return graph + 100;
                } else if (c.renderer == "dx12") {
                    if (c.plusOptimizations) {
                        return graph + 1200;
                    }
                    return graph + 200;
#ifdef CHI_VULKAN
                } else if (c.renderer == "vulkan" && !c.dxgi) {
                    if (c.plusOptimizations) {
                        return graph + 1300;
                    }
                    return graph + 300;
#endif
                }
            }
        }
    }
    return 0;
}

static std::shared_ptr<LsGraph> planGraph(const Config& c, int w, int h, const LsWeights& weights) {
    int route = selectLsGraph(c, weights);
    requireGraph(route > 0 && w >= 128 && h >= 128 && w <= 7680 && h <= 4320);
    auto ptr = std::make_shared<LsGraph>();
    auto& g = *ptr;
    g.model = c.model;
    g.renderer = c.renderer;
    g.w = w;
    g.h = h;
    g.route = route;
    g.weightHash = weights.digest();
    g.fast = c.fast;
    g.plus = c.plusOptimizations;
    g.factor = c.factor;
    g.scale = c.lsFlowScale;
    plane(g, w, h, rgba);
    g.output = plane(g, w, h, rgba);
    g.planes[g.output].history = true;
    int standard = c.implementationStandard;
    if (standard == 2147483647) {
        if (g.model == "lsfg4") {
            graph40(g);
        } else if (g.model == "lsfg") {
            graph31(g);
        } else if (g.model == "lsfg2") {
            requireGraph(c.factor <= 4);
            g.scale = 100;
            graph20(g);
        }
    }
    // 计算帧、帧对、各相位可分别中止，不能把清理推迟到下一段。
    planBindings(g, 0, g.endFrame);
    planBindings(g, g.endFrame, g.endPair);
    for (int i = 1; i < g.factor; ++i) {
        planBindings(g, g.start[i], g.end[i]);
    }
    planStorage(g);
    return ptr;
}

std::shared_ptr<LsGraph> makeLsGraph(ID3D11Device* d, const Config& c, int w, int h, const LsWeights& weights) {
    requireGraph(d && d->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0 && c.renderer != "dx12");
    auto ptr = planGraph(c, w, h, weights);
    auto& g = *ptr;
    createKernels(g, d, weights.image());
    storage(g, d);
    return ptr;
}

void lsFrame(LsGraph& g, ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* src, bool reset) {
    if (reset || g.fresh) {
        float zero[4]{};
        for (auto& p : g.planes) {
            if (p.history) {
                ctx->ClearUnorderedAccessViewFloat(g.pool[p.slot].uav.get(), zero);
            }
        }
        g.fresh = false;
    }
    for (auto i = g.rotate.rbegin(); i != g.rotate.rend(); ++i) {
        std::swap(g.planes[i->old].slot, g.planes[i->next].slot);
    }
    execute(g, ctx, 0, g.endFrame, src);
}

void lsPhase(LsGraph& g, ID3D11DeviceContext* ctx, int phase) {
    requireGraph(phase > 0 && phase < g.factor);
    if (phase == 1 && g.endPair > g.endFrame) {
        execute(g, ctx, g.endFrame, g.endPair, nullptr);
    }
    execute(g, ctx, g.start[phase], g.end[phase], nullptr);
}

ID3D11ShaderResourceView* lsOutput(const LsGraph& g) {
    return g.pool[g.planes[g.output].slot].srv.get();
}

// DX12 在项目的直接队列上提交计算指令，不把生成帧绕回 D3D11。描述符只在建图时写入。
struct LsGraph12 {
    com_ptr<ID3D12RootSignature> root;
    com_ptr<ID3D12PipelineState> pipeline[234];
    com_ptr<ID3D12DescriptorHeap> views, cpu, samplers;
    std::vector<com_ptr<ID3D12Resource>> images;
    std::vector<D3D12_RESOURCE_STATES> state;
    UINT stride = 0, samplerStride = 0;
    int current = 0;
};
namespace {
void signature12(LsGraph12& a, ID3D12Device* d) {
    D3D12_DESCRIPTOR_RANGE ranges[25]{};
    D3D12_ROOT_PARAMETER params[26]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants = {0, 0, 12};
    for (unsigned i = 0; i < 25; ++i) {
        if (i < 16) {
            ranges[i] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, i, 0, 0};
        } else if (i < 24) {
            ranges[i] = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, i - 16, 0, 0};
        } else if (i == 24) {
            ranges[i] = {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 2, 0, 0, 0};
        }
        params[i + 1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[i + 1].DescriptorTable = {1, &ranges[i]};
    }
    D3D12_ROOT_SIGNATURE_DESC spec{26, params};
    com_ptr<ID3DBlob> blob;
    requireGraph(SUCCEEDED(D3D12SerializeRootSignature(&spec, D3D_ROOT_SIGNATURE_VERSION_1, blob.put(), nullptr)));
    requireGraph(SUCCEEDED(d->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                  IID_PPV_ARGS(a.root.put()))));
    D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 8, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    requireGraph(SUCCEEDED(d->CreateDescriptorHeap(&desc, IID_PPV_ARGS(a.samplers.put()))));
    a.samplerStride = d->GetDescriptorHandleIncrementSize(desc.Type);
    auto cpu = a.samplers->GetCPUDescriptorHandleForHeapStart();
    for (int i = 0; i < 8; ++i) {
        D3D12_SAMPLER_DESC s{};
        s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
        s.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        s.MaxAnisotropy = 1;
        s.MaxLOD = D3D12_FLOAT32_MAX;
        if (i % 2 == 1) {
            s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        } else if (i == 4) {
            s.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        } else if (i == 6) {
            std::fill_n(s.BorderColor, 4, 1.f);
        }
        d->CreateSampler(&s, cpu);
        cpu.ptr += a.samplerStride;
    }
}

void images12(LsGraph& g, ID3D12Device* d, ID3D12Resource* first, ID3D12Resource* second, ID3D12Resource* output) {
    auto& a = *g.dx12;
    UINT count = UINT(g.owner.size());
    a.images.resize(count + 2);
    a.state.resize(count + 2, D3D12_RESOURCE_STATE_COMMON);
    a.images[count].copy_from(first);
    a.images[count + 1].copy_from(second);
    D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, count * 2 + 3,
                                    D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    a.stride = d->GetDescriptorHandleIncrementSize(desc.Type);
    requireGraph(SUCCEEDED(d->CreateDescriptorHeap(&desc, IID_PPV_ARGS(a.views.put()))));
    desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    requireGraph(SUCCEEDED(d->CreateDescriptorHeap(&desc, IID_PPV_ARGS(a.cpu.put()))));
    auto base = a.cpu->GetCPUDescriptorHandleForHeapStart();
    D3D12_SHADER_RESOURCE_VIEW_DESC nullView{};
    nullView.Format = rgba;
    nullView.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    nullView.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    nullView.Texture2D.MipLevels = 1;
    d->CreateShaderResourceView(nullptr, &nullView, base);
    for (UINT i = 0; i < count; ++i) {
        auto& p = g.planes[g.owner[i]];
        auto& res = a.images[i];
        if (int(i) == g.planes[g.output].slot) {
            res.copy_from(output);
        } else {
            D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
            D3D12_RESOURCE_DESC texture{D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, UINT64(p.w), UINT(p.h), 1, 1,
                                        p.format, {1, 0}, D3D12_TEXTURE_LAYOUT_UNKNOWN,
                                        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
            requireGraph(SUCCEEDED(d->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &texture,
                                                              D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                              IID_PPV_ARGS(res.put()))));
        }
        d->CreateUnorderedAccessView(res.get(), nullptr, nullptr, {base.ptr + (count + 3 + i) * a.stride});
    }
    for (UINT i = 0; i < count + 2; ++i) {
        d->CreateShaderResourceView(a.images[i].get(), nullptr, {base.ptr + (1 + i) * a.stride});
    }
    d->CopyDescriptorsSimple(desc.NumDescriptors, a.views->GetCPUDescriptorHandleForHeapStart(), base, desc.Type);
}

void transition12(LsGraph12& a, ID3D12GraphicsCommandList* cmd, int i, D3D12_RESOURCE_STATES after,
                  D3D12_RESOURCE_BARRIER* batch = nullptr, UINT* size = nullptr) {
    D3D12_RESOURCE_BARRIER b{};
    if (a.state[i] != after) {
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {a.images[i].get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a.state[i], after};
        a.state[i] = after;
    } else if (after == D3D12_RESOURCE_STATE_UNORDERED_ACCESS) {
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        b.UAV = {a.images[i].get()};
    } else {
        return;
    }
    if (batch) {
        batch[(*size)++] = b;
    } else {
        cmd->ResourceBarrier(1, &b);
    }
}

void dispatch12(LsGraph& g, ID3D12GraphicsCommandList* cmd, int first, int last, bool reset) {
    auto& a = *g.dx12;
    int count = int(g.owner.size());
    ID3D12DescriptorHeap* heaps[] = {a.views.get(), a.samplers.get()};
    cmd->SetDescriptorHeaps(2, heaps);
    cmd->SetComputeRootSignature(a.root.get());
    auto views = a.views->GetGPUDescriptorHandleForHeapStart();
    auto samplers = a.samplers->GetGPUDescriptorHandleForHeapStart();
    if (reset) {
        float zero[4]{};
        auto cpu = a.cpu->GetCPUDescriptorHandleForHeapStart();
        for (auto& p : g.planes) {
            if (p.history) {
                int k = p.slot;
                UINT offset = (count + 3 + k) * a.stride;
                transition12(a, cmd, k, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                cmd->ClearUnorderedAccessViewFloat({views.ptr + offset}, {cpu.ptr + offset},
                                                   a.images[k].get(), zero, 0, nullptr);
            }
        }
    }
    // 未绑定的输入要显式置空。首层省掉粗光流、次层开始启用时也不能沿用上一步。
    int bound[16]{};
    for (int i = 0; i < 16; ++i) {
        cmd->SetComputeRootDescriptorTable(1 + i, views);
    }
    int cb = -1, sampler = -1;
    for (int i = first; i < last; ++i) {
        auto& s = g.steps[i];
        // 一个 dispatch 至多 16 个输入、8 个输出。不能把屏障移过 dispatch。
        D3D12_RESOURCE_BARRIER barriers[24];
        UINT n = 0;
        D3D12_RESOURCE_BARRIER* batch = nullptr;
        if (g.plus) {
            batch = barriers;
        }
        cmd->SetPipelineState(a.pipeline[s.shader].get());
        if (cb != s.cb) {
            cb = s.cb;
            cmd->SetComputeRoot32BitConstants(0, 12, g.data[cb].data(), 0);
        }
        if (sampler != s.sampler) {
            sampler = s.sampler;
            cmd->SetComputeRootDescriptorTable(25, {samplers.ptr + sampler * 2 * a.samplerStride});
        }
        for (int j = 0; j < 16; ++j) {
            int slot = -1;
            if (j < int(s.in.size())) {
                int k = s.in[j];
                if (k == 0) {
                    slot = count + a.current;
                } else if (k > 0) {
                    slot = g.planes[k].slot;
                }
            }
            if (slot >= 0) {
                transition12(a, cmd, slot, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, batch, &n);
            }
            if (bound[j] != slot + 1) {
                bound[j] = slot + 1;
                cmd->SetComputeRootDescriptorTable(1 + j, {views.ptr + (slot + 1) * a.stride});
            }
        }
        for (int j = 0; j < int(s.out.size()); ++j) {
            int k = g.planes[s.out[j]].slot;
            transition12(a, cmd, k, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, batch, &n);
            cmd->SetComputeRootDescriptorTable(17 + j, {views.ptr + (count + 3 + k) * a.stride});
        }
        if (n) {
            cmd->ResourceBarrier(n, barriers);
        }
        cmd->Dispatch(s.gx, s.gy, 1);
    }
}
}

std::shared_ptr<LsGraph> makeLsGraph12(ID3D12Device* d, const Config& c, int w, int h, const LsWeights& weights,
                                       ID3D12Resource* first, ID3D12Resource* second, ID3D12Resource* output) {
    requireGraph(d && c.renderer == "dx12" && first && second && output);
    auto ptr = planGraph(c, w, h, weights);
    auto& g = *ptr;
    g.dx12 = std::make_shared<LsGraph12>();
    auto& a = *g.dx12;
    signature12(a, d);
    auto code = shaderViews(g, weights.image());
    for (int i = 0; i < int(code.size()); ++i) {
        if (code[i].BytecodeLength) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC spec{};
            spec.pRootSignature = a.root.get();
            spec.CS = code[i];
            requireGraph(SUCCEEDED(d->CreateComputePipelineState(&spec, IID_PPV_ARGS(a.pipeline[i].put()))));
        }
    }
    images12(g, d, first, second, output);
    return ptr;
}

void lsFrame12(LsGraph& g, ID3D12GraphicsCommandList* cmd, int current, bool reset) {
    auto& a = *g.dx12;
    a.current = current;
    for (auto i = g.rotate.rbegin(); i != g.rotate.rend(); ++i) {
        std::swap(g.planes[i->old].slot, g.planes[i->next].slot);
    }
    dispatch12(g, cmd, 0, g.endFrame, reset || g.fresh);
    transition12(a, cmd, int(g.owner.size()) + current, D3D12_RESOURCE_STATE_COMMON);
    g.fresh = false;
}

void lsPhase12(LsGraph& g, ID3D12GraphicsCommandList* cmd, int phase) {
    requireGraph(phase > 0 && phase < g.factor);
    int first = g.start[phase];
    if (phase == 1) {
        first = g.endFrame;
    }
    dispatch12(g, cmd, first, g.end[phase], false);
    transition12(*g.dx12, cmd, g.planes[g.output].slot, D3D12_RESOURCE_STATE_COMMON);
}

Json lsStats(const LsGraph& g) {
    std::string api = "dx11";
    if (g.dx12) {
        api = "dx12";
    }
    return {{"ls_compute", api}, {"weight_hash", g.weightHash}, {"model", g.model},
            {"width", g.w}, {"height", g.h}, {"ls_build", 27515791}, {"fast", g.fast},
            {"ls_graph", g.route}, {"ls_flow_scale", g.scale}, {"levels", g.levels}, {"renderer", g.renderer},
            {"frame_steps", g.endFrame}, {"pair_steps", g.endPair - g.endFrame}, {"phase_steps", g.end[1] - g.start[1]},
            {"textures", g.owner.size()}, {"texture_bytes", g.bytes}, {"plus_optimizations", g.plus}};
}
}
#endif
