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

float3 p0PatchMotion(float2 uv) {
    int2 p = clamp(int2(uv * float2(width, height)), 0, int2(width - 1, height - 1));
    int code = int(round(protection[p]));
    if (code < 4096) {
        return 0;
    }
    int bits = code - 4096;
    float2 motion = float2((bits & 31) - 8, (bits >> 5) - 8);
    return float3(motion, 1);
}

float3 p0PatchAtB(float2 uv) {
    [loop] for (int y = -2; y <= 2; ++y) {
        [loop] for (int x = -2; x <= 2; ++x) {
            float3 proposal = p0PatchMotion(uv + float2(x, y) * 4 / float2(width, height));
            if (proposal.z <= 0) {
                continue;
            }
            float2 a = uv - proposal.xy / float2(width, height);
            float3 checked = p0PatchMotion(a);
            if (checked.z > 0 && length(checked.xy - proposal.xy) < .5 &&
                length(sampleFrame(first, a) - sampleFrame(second, uv)) < .08) {
                return checked;
            }
        }
    }
    return 0;
}

float3 p0PatchTouchesA(float2 uv) {
    [loop] for (int y = -1; y <= 1; ++y) {
        [loop] for (int x = -1; x <= 1; ++x) {
            float3 proposal = p0PatchMotion(uv + float2(x, y) * 2 / float2(width, height));
            if (proposal.z > 0) {
                return proposal;
            }
        }
    }
    return 0;
}

float3 p0PatchTouchesB(float2 uv) {
    [loop] for (int y = -1; y <= 1; ++y) {
        [loop] for (int x = -1; x <= 1; ++x) {
            float3 proposal = p0PatchAtB(uv + float2(x, y) * 2 / float2(width, height));
            if (proposal.z > 0) {
                return proposal;
            }
        }
    }
    return 0;
}

float4 p0PatchResult(float3 rgb, int branch) {
#ifdef P0_PATCH_BRANCHES
    return float4(float(branch) / 255, 0, 0, 1);
#else
    return float4(rgb, 1);
#endif
}

float4 p0PatchGenerate(float4 pos : SV_POSITION, float2 uv : TEXCOORD) : SV_Target {
    float2 size = float2(width, height);
    // 输出处找A域的短轨迹，检验反查后的A/B确实相符，不冻结原位raw。
    [loop] for (int y = -2; y <= 2; ++y) {
        [loop] for (int x = -2; x <= 2; ++x) {
            float3 proposal = p0PatchMotion(uv + float2(x, y) * 4 / size);
            if (proposal.z <= 0) {
                continue;
            }
            float2 a = uv - t * proposal.xy / size;
            float2 b = uv + (1 - t) * proposal.xy / size;
            float3 checked = p0PatchMotion(a);
            float3 ca = sampleFrame(first, a);
            float3 cb = sampleFrame(second, b);
            if (checked.z > 0 && length(checked.xy - proposal.xy) < .5 && length(ca - cb) < .08) {
                return p0PatchResult(lerp(ca, cb, t), 1);
            }
        }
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
    // 反查足迹命中跟踪域后，将源位置沿其轨迹投回当前相位，再检验位置一致性。
    float3 trackedA = p0PatchTouchesA(a);
    float3 trackedB = p0PatchTouchesB(b);
    bool rejectA = trackedA.z > 0 && length((a - uv) * size + t * trackedA.xy) > 2;
    bool rejectB = trackedB.z > 0 && length((b - uv) * size - (1 - t) * trackedB.xy) > 2;
    bool localA = p0PatchMotion(uv).z > 0;
    bool localB = p0PatchAtB(uv).z > 0;
    if (!rejectA && !rejectB && !localA && !localB) {
#ifdef P0_PATCH_BRANCHES
        return p0PatchResult(0, 0);
#else
        return generate(pos, uv);
#endif
    }
    float3 raw = lerp(first[int2(pos.xy)].rgb, second[int2(pos.xy)].rgb, t);
    if (rejectA && rejectB) {
        return p0PatchResult(raw, 2);
    }
    float3 ca = sampleFrame(first, a);
    float3 cb = sampleFrame(second, b);
    if (rejectA) {
        return p0PatchResult(saturate(cb), 3);
    }
    if (rejectB) {
        return p0PatchResult(saturate(ca), 4);
    }
    float3 z = float3(mapAt(input1, q, 0), mapAt(input1, q, 1), mapAt(input1, q, 2));
    float3 weights = exp(z - max(z.x, max(z.y, z.z)));
    float wa = (weights.x + .5 * weights.z) * (1 - 2 * k);
    float wb = (weights.y + .5 * weights.z) * (1 + 2 * k);
    wa /= max(1e-6, wa + wb);
    // 只在已跟踪域的旧位置去除raw残留；域外继续原generate。
    return p0PatchResult(saturate(lerp(cb, ca, wa)), 5);
}
