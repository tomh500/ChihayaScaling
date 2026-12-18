#pragma once
#include <cstdint>
#include <memory>

namespace chihaya {
struct Network;
struct Config;
enum class ScaleFilter { Linear, Nearest, Enhance, LanczosPlus, Bicubic, Fsr, Nis };
class VulkanOutput {
    struct State;
    std::unique_ptr<State> state;
public:
    VulkanOutput(void* display, uintptr_t window, unsigned width, unsigned height, bool vsync,float scale=0);
    ~VulkanOutput();
    const char* deviceName() const;
#ifdef _WIN32
    void model(Network&, const Config&);
    void interpolate(const void* previous, int phase, int factor);
    double pairMs() const;
    double midMs() const;
#endif
    void present(const void* bgra, unsigned pitch, ScaleFilter filter, float strength=0.85f);
    void present(const void* bgra, unsigned pitch, bool linear) {
        present(bgra,pitch,linear ? ScaleFilter::Linear : ScaleFilter::Nearest);
    }
};
}
