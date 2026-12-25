// P0 显式候选：原模型与原着色器原文保留，只有新入口引用保护函数。
#include "Generation.hlsl"

float p0Difference(float3 a, float3 b) {
    float3 d = abs(a - b);
    return max(d.x, max(d.y, d.z));
}

bool p0PatchAgrees(int2 p) {
    [loop] for (int y = -1; y <= 1; ++y) {
        [loop] for (int x = -1; x <= 1; ++x) {
            int2 q = pixel(p + int2(x, y));
            if (p0Difference(first[q].rgb, second[q].rgb) > 2.0 / 255) {
                return false;
            }
        }
    }
    return true;
}

float p0PatchContrast(int2 p, float3 c) {
    float contrast = 0;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            contrast = max(contrast, p0Difference(c, first[pixel(p + int2(x, y))].rgb));
        }
    }
    return contrast;
}

bool p0Stable(int2 p) {
    p = pixel(p);
    if (!p0PatchAgrees(p)) {
        return false;
    }
    float3 c = first[p].rgb;
    int hits = 0;
    // 必须在至少两个方向找到同位一致的局部对比边缘，排除纯色巧合。
    [loop] for (int j = 0; j < 8; ++j) {
        int2 d = int2(j % 3 - 1, j / 3 - 1);
        if (j >= 4) {
            d = int2((j + 1) % 3 - 1, (j + 1) / 3 - 1);
        }
        bool found = false;
        [loop] for (int r = 4; r <= 16; r += 4) {
            int2 q = pixel(p + d * r);
            if (p0PatchContrast(q, c) > .08 && p0PatchAgrees(q)) {
                found = true;
                break;
            }
        }
        if (found) {
            ++hits;
        }
        if (hits >= 2) {
            return true;
        }
    }
    return false;
}

float4 p0Generate(float4 pos : SV_POSITION, float2 uv : TEXCOORD) : SV_Target {
    int2 here = int2(pos.xy);
    float3 raw = lerp(first[here].rgb, second[here].rgb, t);
    if (p0Stable(here)) {
        return float4(raw, 1);
    }
    float2 internal = float2(sx, sy);
    float2 p = uv * internal * .25 - .5;
    float2 edge = min(4, (float2(iw, ih) - 1) * .5);
    float2 q = clamp(p, edge, float2(iw, ih) - 1 - edge);
    float k = linearPhase * (t - .5);
    if (k != 0) {
        float2 origin = p;
        [unroll] for (int j = 0; j < 2; ++j) {
            float2 d = float2(mapAt(input0, q, 2) - mapAt(input0, q, 0),
                              mapAt(input0, q, 3) - mapAt(input0, q, 1));
            p = origin - .25 * k * d;
            q = clamp(p, edge, float2(iw, ih) - 1 - edge);
        }
    }
    float2 a = uv + (1 + 2 * k) * float2(mapAt(input0, q, 0), mapAt(input0, q, 1)) / internal;
    float2 b = uv + (1 - 2 * k) * float2(mapAt(input0, q, 2), mapAt(input0, q, 3)) / internal;
    bool rejectA = length((a - uv) * float2(width, height)) > 8 && p0Stable(int2(a * float2(width, height)));
    bool rejectB = length((b - uv) * float2(width, height)) > 8 && p0Stable(int2(b * float2(width, height)));
    if (!rejectA && !rejectB) {
        return generate(pos, uv);
    }
    if (rejectA && rejectB) {
        return float4(raw, 1);
    }
    float3 rgb = sampleFrame(first, a);
    if (rejectA) {
        rgb = sampleFrame(second, b);
    }
    return float4(saturate(rgb), 1);
}
