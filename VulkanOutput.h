#pragma once
#include <cstdint>
#include <memory>
#include <string_view>

namespace chihaya {
#ifdef _WIN32
struct Network;
struct Config;
struct PhasePlan;
struct VulkanDevice;
#endif
enum class ScaleFilter { Linear, Nearest, Enhance, LanczosPlus, Bicubic, Fsr, Nis, Lanczos };
class VulkanOutput {
    struct State;
    std::unique_ptr<State> state;
public:
#ifdef _WIN32
    VulkanOutput(std::shared_ptr<VulkanDevice>&, uintptr_t window, unsigned width, unsigned height, bool vsync,
                 float scale=0,bool hdr=false,std::string_view gpu={});
#else
    VulkanOutput(void* display, uintptr_t window, unsigned width, unsigned height, bool vsync,float scale=0);
#endif
    ~VulkanOutput();
    const char* deviceName() const;
#ifdef _WIN32
    void model(Network&, const Config&);
    const char* deviceId() const;
    void prepareMode(ScaleFilter);
    void interpolate(const void* previous, int phase, int factor);
    void openFrayxel(const Config&);
    unsigned frayxel(const void* bgra,double pts,bool reset,double target);
    const PhasePlan& frayxelPlan() const;
    void selectPhase(int phase);
    uint64_t frayxelBytes() const;
    bool frayxelBalancedActive() const;
    double pairMs() const;
    double midMs() const;
    double extraMs() const;
#endif
    void present(const void* bgra, unsigned pitch, ScaleFilter filter, float strength=0.85f);
    void present(const void* bgra, unsigned pitch, bool linear) {
        auto filter = ScaleFilter::Nearest;
        if (linear) {
            filter = ScaleFilter::Linear;
        }
        present(bgra,pitch,filter);
    }
};
}
