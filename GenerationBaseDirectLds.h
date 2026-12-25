#pragma once
#include <stdexcept>
#include <vector>

// 原 co4 核只重排为 [co8 块][compact-ci8 块][ci8][tap9][co8]，数值不变。
inline int packBaseDirectLds(std::vector<float> &weights, int base, int inputs,
                             int outputs, int offset, int skip) {
    if (base < 0 || inputs <= 0 || inputs > 512 || outputs <= 0 || outputs > 512 ||
        offset < 0 || skip < 0 || skip >= inputs || offset > inputs - skip ||
        weights.size() % 4 != 0) {
        throw std::invalid_argument("Invalid Base direct LDS shape");
    }
    size_t source = size_t(base) * 4;
    size_t size = size_t((outputs + 3) / 4) * inputs * 36;
    if (source > weights.size() || size > weights.size() - source) {
        throw std::invalid_argument("Invalid Base direct LDS source");
    }
    int active = inputs - skip;
    int blocks = (active + 7) / 8;
    size_t extra = size_t((outputs + 7) / 8) * blocks * 576;
    if (weights.size() > 16 * 1024 * 1024 || extra > 16 * 1024 * 1024 - weights.size()) {
        throw std::length_error("Base direct LDS weights exceed arena limit");
    }
    int start = int(weights.size() / 4);
    weights.resize(weights.size() + extra, 0);
    for (int co = 0; co < outputs; ++co) {
        for (int ci = 0; ci < active; ++ci) {
            int i = ci;
            if (ci >= offset) {
                i += skip;
            }
            for (int p = 0; p < 9; ++p) {
                size_t src = (size_t(base) + ((co / 4) * inputs + i) * 9 + p) * 4 + co % 4;
                size_t dst = size_t(start) * 4 +
                    (size_t((co / 8) * blocks + ci / 8) * 8 + ci % 8) * 72 + p * 8 + co % 8;
                weights[dst] = weights[src];
            }
        }
    }
    return start;
}
