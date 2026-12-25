#pragma once
#include <array>
#include <stdexcept>
#include <vector>

inline std::array<float, 4> baseWinogradWeightRow(float a, float b, float c) {
    return {a, (a + b + c) * .5f, (a - b + c) * .5f, c};
}

// 保留原 co4 权重，在末尾追加 [co8 块][ci8 块][变换分量][ci8][co8]。
// ci 轴压去已知全零区间；返回值仍以 float4 为单位，供候选的 op 常量使用。
inline int packBaseWinogradLds(std::vector<float> &weights, int base, int inputs,
                               int outputs, int offset, int skip) {
    if (base < 0 || inputs <= 0 || inputs > 512 || outputs <= 0 || outputs > 512 ||
        offset < 0 || skip < 0 || skip >= inputs || offset > inputs - skip ||
        weights.size() % 4 != 0) {
        throw std::invalid_argument("Invalid Base Winograd LDS shape");
    }
    size_t source = size_t(base) * 4;
    size_t size = size_t((outputs + 3) / 4) * inputs * 36;
    if (source > weights.size() || size > weights.size() - source) {
        throw std::invalid_argument("Invalid Base Winograd LDS source");
    }
    int channels = inputs - skip;
    int blocks = (channels + 7) / 8;
    size_t extra = size_t((outputs + 7) / 8) * blocks * 1024;
    if (weights.size() > 16 * 1024 * 1024 || extra > 16 * 1024 * 1024 - weights.size()) {
        throw std::length_error("Base Winograd LDS weights exceed arena limit");
    }
    int start = int(weights.size() / 4);
    weights.resize(weights.size() + extra, 0);
    for (int co = 0; co < outputs; ++co) {
        for (int ci = 0; ci < channels; ++ci) {
            int i = ci;
            if (ci >= offset) {
                i += skip;
            }
            std::array<float, 4> rows[3];
            for (int ky = 0; ky < 3; ++ky) {
                size_t src = (size_t(base) + ((co / 4) * inputs + i) * 9 + ky * 3) * 4 + co % 4;
                rows[ky] = baseWinogradWeightRow(weights[src], weights[src + 4], weights[src + 8]);
            }
            for (int x = 0; x < 4; ++x) {
                auto column = baseWinogradWeightRow(rows[0][x], rows[1][x], rows[2][x]);
                for (int y = 0; y < 4; ++y) {
                    size_t dst = size_t(start) * 4 +
                        (size_t((co / 8) * blocks + ci / 8) * 16 + y * 4 + x) * 64 +
                        ci % 8 * 8 + co % 8;
                    weights[dst] = column[y];
                }
            }
        }
    }
    return start;
}
