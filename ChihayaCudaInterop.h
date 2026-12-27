#pragma once

#ifdef _WIN32

#include <array>
#include <cstdint>
#include <string>

struct ID3D11Texture2D;

namespace chihaya {

struct ChihayaCudaConfig {
    int standard = 0;
    int width = 0;
    int height = 0;
    int factor = 0;
    int scale = 0;
    int convolution = 0;
    int srFusion = 0;
    bool plus = false;
    std::string model;
    std::string graph;
    std::string renderer;
    std::string backend = "cuda";
    std::string srWeights = "base";
    std::array<char, 8> adapterLuid = {};
    unsigned int adapterNodeMask = 0;
};

// storage 0 为 DX11 纹理，1 为 Vulkan 导出的 OPAQUE_WIN32 线性缓冲。
// 外部句柄由调用方持有，会话销毁后调用方才可关闭或复用句柄。
struct ChihayaCudaImage {
    int storage = 0;
    ID3D11Texture2D *texture = nullptr;
    void *handle = nullptr;
    std::uint64_t allocationBytes = 0;
    std::uint64_t offset = 0;
    std::uint64_t pitch = 0;
    int width = 0;
    int height = 0;
    bool bgra = true;
    bool dedicated = false;
};

// kind 1 为 D3D12 fence，2 为 Vulkan binary，3 为 Vulkan timeline。
struct ChihayaCudaSemaphore {
    void *handle = nullptr;
    int kind = 0;
    std::uint64_t value = 0;
};

struct ChihayaCudaSync {
    std::array<ChihayaCudaSemaphore, 2> wait = {};
    std::array<ChihayaCudaSemaphore, 2> signal = {};
    int waitCount = 0;
    int signalCount = 0;
};

struct ChihayaCudaInterop;
bool chihayaCudaAvailable(const std::string &model);
int chihayaResourcesProbe(const std::string &root);
int chihayaInactiveSrProbe();
int chihayaCudaConvolutionProbe();

// 所有调用须在同一渲染线程串行执行。切设备、尺寸、图、模式时销毁重建。
ChihayaCudaInterop *chihayaCudaCreate(const ChihayaCudaConfig &config, std::string &error);
void chihayaCudaDestroy(ChihayaCudaInterop *session);
void chihayaCudaReset(ChihayaCudaInterop *session);
int chihayaCudaOutputCount(const ChihayaCudaInterop *session);
std::string chihayaCudaDispatch(const ChihayaCudaInterop *session);

// 调用前渲染器完成输入写入及上一组输出消费。外部缓冲必须提供跨 API 同步。
// 返回时所有输出及完成信号已在 GPU 完成，首对输出可立即消费。
// 输出数量恒为 factor，顺序为各中间相位，末尾为原尺寸或超分后的右端点。
// endpointOnly 仅保证末槽有效，用于首帧或断流恢复；同时建立下一对的左端 SR 缓存。
bool chihayaCudaProcess(ChihayaCudaInterop *session,
    const std::array<ChihayaCudaImage, 2> &input,
    const std::array<ChihayaCudaImage, 4> &output, int outputCount,
    std::uint64_t leftSequence, bool reset, const ChihayaCudaSync &sync, std::string &error,
    bool endpointOnly = false);

}
#endif
