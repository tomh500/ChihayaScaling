#ifdef _WIN32
#include "pch.h"
#include "Settings.h"
#include "Strings.h"
#include "Resource.h"
#endif
#include "global.h"

// 分支 0 其他，1 base，2 dev，3 sq，4 based。渠道 0 其他，1 Release，2 Development，3 Nightly。
int buildBranch = CHI_BRANCH_ID;
int buildChannel = CHI_CHANNEL_ID;
char branchName[] = CHI_BRANCH_NAME;
char buildRevision[] = CHI_REVISION;
char releaseVersion[] = CHI_RELEASE_TEXT;
char displayVersion[] = DISPLAY_VERSION;
#ifdef _WIN32
char programVersion[] = CHI_PROGRAM_VERSION;
#else
char programVersion[] = DISPLAY_VERSION;
#endif
int releaseStandard = 103;
#ifdef CHI_CUDNN_BUILD_VERSION
int cudnnBuildVersion = CHI_CUDNN_BUILD_VERSION;
#else
int cudnnBuildVersion = 0;
#endif
int draftStandard = 2147483647;
int draftFocusSeconds = 3;
int releaseFocusSeconds = 5;
#ifdef _DEBUG
bool debugBuild = true;
#else
bool debugBuild = false;
#endif
#ifdef CHI_PREVIEW_BUILD
bool previewBuild = true;
int defaultStandard = draftStandard;
#else
bool previewBuild = false;
int defaultStandard = releaseStandard;
#endif

#ifdef _WIN32
bool fixOutputPointer = true;
bool aboutLayout = false;
bool annotateJapanese = false;
int columnWidth = 404;
int leftHud = 40;
int topHud = 256;
int hudWidth = 480;
int hudHeight = 270;
int manualPause = -2;
int fsrModelIndex = -2;
int fsrFilterIndex = -2;
int firstLsfg = 3;
int lsfg2Index = 4;
int retiredLsfg = 5;
int lsfg4Id = 6;
int firstLsFilter = 7;

nlohmann::json defaultSettings = nlohmann::json::parse(R"({
    "Generate":true, "Sharp":true, "Full":true, "Mode":0, "Target":120, "Fast":false,
    "Ratio":0, "Sync":0, "Latency":1, "Depth":3, "Gpu":0, "Clip":true, "Cursor":false,
    "Show":true, "Responsive":false, "Nearest":false, "Warp":false, "Fov":106,
    "ToggleEnabled":false, "ToggleKey":"F8", "PauseEnabled":false, "PauseKey":"F9",
    "Filter":-1, "Strength":85, "WarpStrength":100, "Osd":1, "Corner":0, "Color":0,
    "CustomPreset":false, "Fsr3Upscale":false, "Fsr3Generate":false,
    "Font":18, "Alpha":75, "Csv":false, "OsdEnabled":false, "OsdKey":"F10", "Theme":0,
    "Screen":null, "AutoStart":false, "Executable":null, "Dxgi":false, "Hdr":false,
    "Independent":true, "PointerScale":100, "ProcessName":null, "WindowKey":null,
    "SuperResolutionEnabled":true, "FrameModel":1, "MotionSize":0, "BlendMode":0,
    "FrameEngine":0, "FluxModel":0, "RifeModel":0, "FxMode":0, "FxVersion":0, "FxBackend":0, "FxWide":false, "FxPixel":false,
    "Backend":0, "Autotune":false, "AnchorMode":0, "Crosswind":false, "Vernier":false,
    "NativeHdr":false, "Ladder":false, "Warmup":false, "SlicePair":false, "EvenSource":false,
    "HalfFast":false, "AutoSpread":false, "Arrival":false,
    "HudPin":true, "Trajectory":0, "MiddleWarp":false, "RenderPath":0, "LinearTime":0,
    "MotionPasses":0, "RepairMode":0, "Smart":false, "FollowRefresh":false, "SceneGuard":true,
    "Countdown":0, "Regions":null, "Crop":null, "Schema":1, "Rows":null, "StaticHud":false, "GpuId":null,
    "CaptureCard":0, "Transfer":0, "TransferLimit":0, "FallbackEnabled":true, "Renderer":"auto"
})");

namespace chihaya {
std::atomic<Locale> activeLocale{resolveLocale(0, false)};
LosslessFilter lsFilters[] = {
    {"LS1", 1, 0, 4},          {"LS1 Performance", 1, 1, 4}, {"LS FSR", 2, 0, 10},
    {"LS NIS", 3, 0, 10},      {"LS SGSR", 4, 0, 0},         {"LS Bicubic CAS", 5, 0, 10},
    {"LS Anime4K M", 6, 1, 0}, {"LS xBR", 7, 0, 0},          {"LS Sharp Bilinear", 8, 0, 0},
    {"LS Integer", 9, 0, 0},   {"LS Nearest", 10, 0, 0}};
}
int lastLsFilter = firstLsFilter + int(std::size(chihaya::lsFilters)) - 1;
chihaya::GraphKernel chihaya::graphKernels[] = {
    {"evaluate", IDR_GENERATION},       {"convolution", IDR_GENERATION}, {"matchCells", IDR_GENERATION}, {"inputPlanes", IDR_GENERATION}, {"convolutionPlus", IDR_GENERATION_PLUS},
    {"convolutionUnit", IDR_GENERATION}, {"convolutionWinograd", IDR_GENERATION_PLUS}, {"convolutionLitePair", IDR_GENERATION},
    {"rifeInput", IDR_GENERATION}, {"rifeConv", IDR_GENERATION}, {"rifePack", IDR_GENERATION}, {"rifeUnpack", IDR_GENERATION}, {"rifePair", IDR_GENERATION}, {"rifeCarry", IDR_GENERATION},
    {"convolutionR3Row4", IDR_GENERATION_PLUS}, {"convolutionR3Unit", IDR_GENERATION}, {"r3Refine", IDR_GENERATION_PLUS},
    {"convolutionR3Tile", IDR_GENERATION}, {"convolutionR3Wide", IDR_GENERATION}, {"convolutionR3Quad", IDR_GENERATION},
    {"packFg2Normal", IDR_GENERATION}, {"packFg2Plus", IDR_GENERATION}, {"packFg2TwoNormal", IDR_GENERATION}, {"packFg2TwoPlus", IDR_GENERATION},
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
int convolutionKernel = 1;
int plusKernel = 4;
int unitStrideKernel = 5;
int winogradKernel = 6;
int litePairKernel = 7;
int rifeInputKernel = 8;
int rifeConvKernel = 9;
int rifePackKernel = 10;
int rifeUnpackKernel = 11;
int rifePairKernel = 12;
int rifeCarryKernel = 13;
int r3Row4Kernel = 14;
int r3UnitKernel = 15;
int r3RefineKernel = 16;
int r3TileKernel = 17;
int r3WideKernel = 18;
int r3QuadKernel = 19;
int fg2PackNormalKernel = 20;
int fg2PackPlusKernel = 21;
int fg2PackTwoNormalKernel = 22;
int fg2PackTwoPlusKernel = 23;
int liteCo8Kernel = 24;
int liteSpatialKernel = 25;
int baseX8Kernel = 26;
int liteEnhancedKernel = 27;
int liteDx12Kernel = 28;
int baseDirectLdsKernel = 29;
int baseDirectLds2dKernel = 30;
int baseDirectLdsRowsKernel = 31;
int proDirectLds2dKernel = 32;
int baseBlockKernel = 33;
SettingRange settingRanges[] = {
    {"FrameEngine", 0, 8},
    {"FluxModel", 0, 2},
    {"RifeModel", 0, 1},
    {"FxMode", 0, 5},
    {"FxVersion", 0, 3},
    {"FxBackend", 0, 2},
    {"Schema", 1, 1},
    {"Mode", 0, 4},
    {"FrameModel", 0, lsfg4Id},
    {"MotionSize", 0, 9},
    {"Filter", -1, lastLsFilter},
    {"Target", 24, 360},
    {"Depth", 1, 3},
    {"Latency", 1, 3},
    {"Osd", 0, 2},
    {"Font", 12, 36},
    {"Alpha", 0, 100},
    {"Fov", 10, 170},
    {"Countdown", 0, 15},
    {"Ratio", 0, 4},
    {"Sync", 0, 2},
    {"MotionPasses", 0, 4},
    {"RepairMode", 0, 3},
    {"Trajectory", 0, 2},
    {"RenderPath", 0, 2},
    {"LinearTime", 0, 2},
    {"BlendMode", 0, 2},
    {"Strength", 0, 100},
    {"WarpStrength", 0, 100},
    {"PointerScale", 50, 300},
    {"CaptureCard", 0, 2},
    {"Transfer", 0, 2},
    {"TransferLimit", 0, 2},
    {"Gpu", 0, 2},
    {"Corner", 0, 3},
    {"Color", 0, 2},
    {"Backend", 0, 1},
    {"AnchorMode", 0, 3}
};
SettingPreset settingPresets[] = {
    {1, 2, 0, 144, 1, 2, 1, 1, 0},
    {1, 3, 0, 120, 1, 3, 0, 0, 85},
    {1, 1, 1, 120, 2, 3, 0, 4, 60},
    {1, 0, 1, 60, 3, 3, 0, 3, 0}
};
double inputRates[] = {
        24000. / 1001,  24, 25, 30000. / 1001, 30, 48000. / 1001, 48, 50, 60000. / 1001, 60, 72, 75, 90, 100,
        120000. / 1001, 120};
double displayRates[] = {1000, 750, 600, 540, 500, 480, 390, 360, 300, 280, 240, 200, 185,
                                    180,  175, 170, 165, 160, 144, 120, 100, 90,  75,  72,  60,  50};
#endif
