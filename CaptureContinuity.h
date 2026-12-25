#pragma once
#include <cstdint>

namespace chihaya {
inline bool acceptCaptureTimestamp(int implementation, int64_t ticks, int64_t &last) {
    if (implementation == 0) {
        return true;
    }
    // 使用 WGC 原始 100ns 整数，避免毫秒转换掩盖重复和倒退。
    if (ticks <= 0 || ticks <= last) {
        return false;
    }
    last = ticks;
    return true;
}
}
