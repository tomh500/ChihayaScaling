#pragma once
#ifdef _WIN32
#include "ChihayaCudaInterop.h"
#include <memory>

namespace chihaya {
// 独立开发模型呈现器，不复用旧模型的 Vulkan 设备或 CPU 上传路径。
struct ChihayaVulkan {
    struct Data;
    std::unique_ptr<Data> data;
    ChihayaVulkan(void *window, const std::array<char, 8> &luid, int w, int h, bool vsync, float ratio, bool nearest = false);
    ~ChihayaVulkan();
    std::array<ChihayaCudaImage, 4> outputs() const;
    ChihayaCudaSync beginGroup();
    void present(int slot);
    void finishGroup();
    const char *deviceName() const;
};
}
#endif
