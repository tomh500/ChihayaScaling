#pragma once
#include "Resource.h"
#include <d3d11.h>
#include <winrt/base.h>

namespace chihaya {
using winrt::com_ptr;

// 与 Generation.hlsl 和 GenerationPlus.hlsl 的 Step 常量缓冲区保持一致。
struct Args {
    int op = 0, dst = 0, w = 0, h = 0;
    int a = 0, b = 0, iw = 0, ih = 0;
    int channels = 0, stride = 1, kernel = 0, bias = 0;
    int slope = -1, param = 0, offset = 0, count = 0;
    float scale = 1, value = 0, sx = 0, sy = 0;
    bool operator==(const Args &) const = default;
};
static_assert(sizeof(Args) == 80);

struct GraphKernel {
    const char *name;
    int resource = IDR_GENERATION;
};
inline constexpr int convolutionKernel = 1, plusKernel = 4, unitStrideKernel = 5;
inline constexpr int winogradKernel = 6, litePairKernel = 7;
inline constexpr int rifeInputKernel = 8, rifeConvKernel = 9, rifePackKernel = 10, rifeUnpackKernel = 11;
inline constexpr int rifePairKernel = 12, rifeCarryKernel = 13;
inline constexpr int r3Row4Kernel = 14;
inline constexpr int r3UnitKernel = 15;
inline constexpr int r3RefineKernel = 16;
inline constexpr int r3TileKernel = 17;
inline constexpr int r3WideKernel = 18;
inline constexpr int r3QuadKernel = 19;
inline constexpr int fg2PackNormalKernel = 20;
inline constexpr int fg2PackPlusKernel = 21;
inline constexpr int fg2PackTwoNormalKernel = 22;
inline constexpr int fg2PackTwoPlusKernel = 23;
inline int liteCo8Kernel = 24;
inline int liteSpatialKernel = 25;
inline int baseX8Kernel = 26;
inline int liteEnhancedKernel = 27;
inline int liteDx12Kernel = 28;
inline int baseDirectLdsKernel = 29;
inline int baseDirectLds2dKernel = 30;
inline int baseDirectLdsRowsKernel = 31;
inline int proDirectLds2dKernel = 32;
inline int baseBlockKernel = 33;
inline constexpr GraphKernel graphKernels[] = {
    {"evaluate"},       {"convolution"}, {"matchCells"}, {"inputPlanes"}, {"convolutionPlus", IDR_GENERATION_PLUS},
    {"convolutionUnit"}, {"convolutionWinograd", IDR_GENERATION_PLUS}, {"convolutionLitePair"},
    {"rifeInput"}, {"rifeConv"}, {"rifePack"}, {"rifeUnpack"}, {"rifePair"}, {"rifeCarry"},
    {"convolutionR3Row4", IDR_GENERATION_PLUS}, {"convolutionR3Unit"}, {"r3Refine", IDR_GENERATION_PLUS},
    {"convolutionR3Tile"}, {"convolutionR3Wide"}, {"convolutionR3Quad"},
    {"packFg2Normal"}, {"packFg2Plus"}, {"packFg2TwoNormal"}, {"packFg2TwoPlus"},
    {"convolutionLiteCo8", IDR_GENERATION_LITE_CO8},
    {"convolutionLiteSpatial", IDR_GENERATION_LITE_SPATIAL},
    {"convolutionBaseX8", IDR_GENERATION_BASE_X8},
    {"convolutionLiteEnhanced", IDR_GENERATION_LITE_ENHANCED},
    {"convolutionLiteEnhanced", IDR_GENERATION_LITE_ENHANCED},
    {"convolutionBaseDirectLds", IDR_GENERATION_BASE_DIRECT_LDS},
    {"convolutionBaseDirectLds2D", IDR_GENERATION_BASE_DIRECT_LDS_2D},
    {"convolutionBaseDirectLdsRows", IDR_GENERATION_BASE_DIRECT_LDS_ROWS},
    {"convolutionBaseDirectLds2D", IDR_GENERATION_BASE_DIRECT_LDS_2D},
    {"convolutionBaseBlock", IDR_GENERATION_BASE_BLOCK}};
struct Dispatch {
    int shader, x, y, z;
    com_ptr<ID3D11Buffer> args;
    Args constants;
    int candidate = 0;
};
// 工作草案 FSFG 的预热按同一组三个时间戳选最快整次，避免拼接不同轮次。
struct FsfgTiming {
    uint64_t valid = 0, invalid = 0;
    double best = 0, pair = 0;

    void record(uint64_t a, uint64_t b, uint64_t c, uint64_t hz, bool extra) {
        if (!hz || a >= c || (!extra && (a >= b || b >= c))) {
            ++invalid;
            return;
        }
        ++valid;
        if (extra) {
            return;
        }
        double ms = 1000. * (c - a) / hz;
        if (!best || ms < best) {
            best = ms;
            pair = 1000. * (b - a) / hz;
        }
    }
};
struct Network {
    std::string weightHash;
    int draftFsfg = 0;
    int draftHead = 0;
    int draftScratch = 0;
    int draftPacked = 0;
    UINT scratchSavedBytes = 0;
    UINT hudWords = 0;
    UINT pinWords = 0;
    com_ptr<ID3D11ComputeShader> pinStats;
    com_ptr<ID3D11UnorderedAccessView> pinOutput;
    com_ptr<ID3D11ShaderResourceView> pinInput;
    bool rife = false;
    Args render;
    std::vector<float> rawWeights;
    UINT arenaBytes = 0;
    uint64_t streamBytes = 0;
    int pairSlices = 1;
    std::string model;
    int width = 0, height = 0, passes = 0;
    com_ptr<ID3D11ComputeShader> detectHud, lockHud, ageHud;
    com_ptr<ID3D11UnorderedAccessView> history;
    com_ptr<ID3D11ShaderResourceView> ages;
    com_ptr<ID3D11ComputeShader> detector[4];
    com_ptr<ID3D11Buffer> stats, readback;
    com_ptr<ID3D11UnorderedAccessView> results;
    double moving[3]{}, drift = 0, mean = 0;
    std::vector<Dispatch> plan, carried;
    size_t kernelCount = plusKernel;
    int plusNodes = 0;
    int winogradNodes = 0;
    int r3Row4Nodes = 0;
    int r3UnitNodes = 0;
    bool r3EnhancedTile = false;
    int r3TileNodes = 0;
    int r3TileMode = 0;
    int renderMode = 0;
    bool r3Refine = false;
    bool rifeCarry = false;
    bool usesCandidate(size_t index) const {
        if (index == rifeCarryKernel) {
            return rife && !carried.empty();
        }
        for (const auto &dispatch : plan) {
            if (dispatch.candidate == int(index)) {
                return true;
            }
        }
        return false;
    }
    int r3MergedAdds = 0;
    int r3PyramidFusions = 0;
    bool r3Head5 = false, r3SharedTail = false;
    int phaseStart = 0;
    bool trajectory = false, previousPair = false, linear = false;
    const Dispatch &step(size_t i) const {
        if (previousPair && i < carried.size() && (!rife || rifeCarry)) {
            return carried[i];
        }
        return plan[i];
    }
    com_ptr<ID3D11ComputeShader> kernels[std::size(graphKernels)];
    com_ptr<ID3D11PixelShader> generate;
    com_ptr<ID3D11SamplerState> sampler;
    com_ptr<ID3D11ShaderResourceView> weights, maps, mask;
    com_ptr<ID3D11UnorderedAccessView> arena;
    com_ptr<ID3D11Buffer> time, output;
};
void resetHud(ID3D11DeviceContext *, Network &);
bool testMatch(ID3D11Device *, ID3D11DeviceContext *);
bool testPackedVisibility(ID3D11Device *, ID3D11DeviceContext *, int);
void detectHud(ID3D11DeviceContext *, const Network &, int, int);
bool sceneCut(ID3D11DeviceContext *, Network &, ID3D11ShaderResourceView *, ID3D11ShaderResourceView *, double);
bool classifyScene(Network &, const UINT *);
Network loadNetwork(ID3D11Device *, int, int, const Config &, const DXGI_ADAPTER_DESC1 *gpu = nullptr);
int convolutionMode(const Config &);
void prepareKernel(ID3D11Device *, Network &, int);
void selectKernel(Network &, int);
void interpolate(ID3D11DeviceContext *, Network &, ID3D11ShaderResourceView *, ID3D11ShaderResourceView *,
                 ID3D11VertexShader *, ID3D11RenderTargetView *, int, int, int, int, ID3D11Query *split = nullptr);
} // 命名空间 chihaya
