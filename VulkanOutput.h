#pragma once
#include <cstdint>
#include <memory>

namespace chihaya {
class VulkanOutput {
    struct State;
    std::unique_ptr<State> state;
public:
    VulkanOutput(void* display, uintptr_t window, unsigned width, unsigned height, bool vsync);
    ~VulkanOutput();
    const char* deviceName() const;
    void present(const void* bgra, unsigned pitch, bool linear);
};
}
