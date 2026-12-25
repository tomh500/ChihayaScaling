#pragma once

namespace chihaya {
// 只有独立实验链接的 wrapper 注册此入口；正式 Render12 不增加成员或分支。
using P0GhostFlowReader = std::vector<float> (*)(Render12 &);
inline P0GhostFlowReader p0GhostFlowReader = nullptr;
using P0GhostProtectionInstaller = void (*)(Render12 &, const wchar_t *);
inline P0GhostProtectionInstaller p0GhostProtectionInstaller = nullptr;
using P0GhostPatchPreparer = void (*)(Render12 &, const wchar_t *);
inline P0GhostPatchPreparer p0GhostPatchPreparer = nullptr;
using P0GhostProtectionMeasure = void (*)(Render12 &, Network &, int);
inline P0GhostProtectionMeasure p0GhostProtectionMeasure = nullptr;
using P0GhostProtectionBranches = void (*)(Render12 &, Network &, int, const wchar_t *);
inline P0GhostProtectionBranches p0GhostProtectionBranches = nullptr;
}
