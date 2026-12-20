#pragma once
#include <cstdint>
#include <memory>

namespace chihaya {
#ifdef _WIN32
struct Network;
struct Config;
struct VulkanDevice;
#endif
enum class ScaleFilter { Linear, Nearest, Enhance, LanczosPlus, Bicubic, Fsr, Nis, Lanczos };
class VulkanOutput {
    struct State;
    std::unique_ptr<State> state;
public:
#ifdef _WIN32
    VulkanOutput(std::shared_ptr<VulkanDevice>&, uintptr_t window, unsigned width, unsigned height, bool vsync,float scale=0);
#else
    VulkanOutput(void* display, uintptr_t window, unsigned width, unsigned height, bool vsync,float scale=0);
#endif
    ~VulkanOutput();
    const char* deviceName() const;
#ifdef _WIN32
    void model(Network&, const Config&);
    void prepareMode(ScaleFilter);
    void interpolate(const void* previous, int phase, int factor);
    void openFrayxel(const Config&);
    unsigned frayxel(const void* bgra,double pts,bool reset);
    void selectPhase(int phase);
    uint64_t frayxelBytes() const;
    double pairMs() const;
    double midMs() const;
#endif
    void present(const void* bgra, unsigned pitch, ScaleFilter filter, float strength=0.85f);
    void present(const void* bgra, unsigned pitch, bool linear) {
        present(bgra,pitch,linear ? ScaleFilter::Linear : ScaleFilter::Nearest);
    }
};
}
