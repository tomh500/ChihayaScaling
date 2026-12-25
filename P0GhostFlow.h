#pragma once

namespace chihaya {
// 只有独立实验链接的 wrapper 注册此入口；正式 Render12 不增加成员或分支。
using P0GhostFlowReader = std::vector<float> (*)(Render12 &);
inline P0GhostFlowReader p0GhostFlowReader = nullptr;
}
