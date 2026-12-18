// 离线核对两套公式。工具箱依赖 128 位整数，不参与 MSVC 客户端构建。
#define NINA_NO_MAIN
#include "../nina.cpp"

// 对应 Scaling.hlsl 的单轴权重。这里保留单精度，便于发现相消和舍入问题。
static array<float, 4> accelerated(float f) {
    float t = min(f, 1 - f);
    float s = sin(t * 1.57079632679f), c = cos(t * 1.57079632679f);
    array<float, 4> d = {1 + t, t, 1 - t, 2 - t};
    array<float, 4> w = {-c, s, c, -s};
    if (t < 1e-6f) {
        w = {0, 1, 0, 0};
    } else {
        for (int i = 0; i < 4; ++i) w[i] /= d[i] * d[i];
        float norm = accumulate(w.begin(), w.end(), 0.f);
        for (auto& v : w) v /= norm;
    }
    if (f > .5f) reverse(w.begin(), w.end());
    return w;
}

int main() {
    // 精确参考式 L(x) = sinc(x) sinc(x/2)，零点取连续极限。
    const mfuc a = PI * x;
    const mfuc kernel = 2 * sin(a) * sin(a / 2) / square(a);
    ld worst = 0, drift = 0;
    auto check = [&](float f) {
        array<ld, 4> ref{};
        for (int i = 0; i < 4; ++i) {
            ld distance = i - 1 - ld(f);
            ref[i] = distance == 0 ? 1 : kernel(distance);
        }
        ld sum = accumulate(ref.begin(), ref.end(), 0.L);
        auto w = accelerated(f);
        for (int i = 0; i < 4; ++i) {
            if (!isfinite(w[i]) || !isfinite(ref[i] / sum)) throw runtime_error("non-finite weight");
            worst = max(worst, abs(w[i] - ref[i] / sum));
        }
        drift = max(drift, abs(accumulate(w.begin(), w.end(), 0.L) - 1));
    };
    for (int i = 0; i <= 65536; ++i) check(i / 65536.f);
    for (float t : {1e-7f, 9.99e-7f, 1e-6f, 1.001e-6f}) {
        check(t);
        check(1 - t);
    }
    cout << "maxWeightError=" << worst << " maxSumError=" << drift << '\n';
    return worst > 1e-6L || drift > 5e-7L;
}
