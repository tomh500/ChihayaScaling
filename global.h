#pragma once

extern int buildBranch;
extern int buildChannel;
extern bool debugBuild;
extern bool previewBuild;
extern int cudnnBuildVersion;
extern int releaseStandard;
extern int draftStandard;
extern int draftFocusSeconds;
extern int releaseFocusSeconds;
extern int defaultStandard;
extern char branchName[];
extern char buildRevision[];
extern char releaseVersion[];
extern char displayVersion[];
extern char programVersion[];

#ifdef _WIN32
#include <atomic>
#include <nlohmann/json_fwd.hpp>

struct SettingRange {
    const char *name;
    int min, max;
};
extern SettingRange settingRanges[38];
struct SettingPreset {
    int model, size, mode, target, latency, depth, sync, filter, strength;
};
extern SettingPreset settingPresets[4];
extern double inputRates[16];
extern double displayRates[26];
extern nlohmann::json defaultSettings;
extern bool fixOutputPointer;
extern bool aboutLayout;
extern bool annotateJapanese;
extern int columnWidth;
extern int leftHud;
extern int topHud;
extern int hudWidth;
extern int hudHeight;
extern int manualPause;
extern int fsrModelIndex;
extern int fsrFilterIndex;
extern int firstLsfg;
extern int lsfg2Index;
extern int retiredLsfg;
extern int lsfg4Id;
extern int firstLsFilter;
extern int lastLsFilter;

namespace chihaya {
enum class Locale;
extern std::atomic<Locale> activeLocale;
// Keep the original seven filter IDs stable in saved profiles.
struct LosslessFilter {
    const char* name;
    int type, subtype, sharpness;
};
extern LosslessFilter lsFilters[11];
struct GraphKernel {
    const char *name;
    int resource;
};
extern GraphKernel graphKernels[34];
}

extern int convolutionKernel;
extern int plusKernel;
extern int unitStrideKernel;
extern int winogradKernel;
extern int litePairKernel;
extern int rifeInputKernel;
extern int rifeConvKernel;
extern int rifePackKernel;
extern int rifeUnpackKernel;
extern int rifePairKernel;
extern int rifeCarryKernel;
extern int r3Row4Kernel;
extern int r3UnitKernel;
extern int r3RefineKernel;
extern int r3TileKernel;
extern int r3WideKernel;
extern int r3QuadKernel;
extern int fg2PackNormalKernel;
extern int fg2PackPlusKernel;
extern int fg2PackTwoNormalKernel;
extern int fg2PackTwoPlusKernel;
extern int liteCo8Kernel;
extern int liteSpatialKernel;
extern int baseX8Kernel;
extern int liteEnhancedKernel;
extern int liteDx12Kernel;
extern int baseDirectLdsKernel;
extern int baseDirectLds2dKernel;
extern int baseDirectLdsRowsKernel;
extern int proDirectLds2dKernel;
extern int baseBlockKernel;
#endif
