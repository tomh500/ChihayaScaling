#pragma once
#include <cstdint>
#include <memory>

namespace chihaya {
enum class ScaleFilter { Linear, Nearest, Enhance, LanczosPlus, Bicubic, Fsr, Nis };
class VulkanOutput {
    struct State;
    std::unique_ptr<State> state;
public:
    VulkanOutput(void* display, uintptr_t window, unsigned width, unsigned height, bool vsync);
    ~VulkanOutput();
    const char* deviceName() const;
    void present(const void* bgra, unsigned pitch, ScaleFilter filter, float strength=0.85f);
    void present(const void* bgra, unsigned pitch, bool linear) {
        present(bgra,pitch,linear ? ScaleFilter::Linear : ScaleFilter::Nearest);
    }
};
}
