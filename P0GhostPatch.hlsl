Texture2D<float4> sourceA : register(t0);
Texture2D<float4> sourceB : register(t1);
Texture2D<float4> oldMotion : register(t2);
RWTexture2D<float4> newMotion : register(u0);
RWTexture2D<float> packedMotion : register(u1);
cbuffer Size : register(b0) {
    int w, h, qw, qh;
    int radius, unused0, unused1, unused2;
};
#ifndef P0_PATCH_BASINS
#define P0_PATCH_BASINS 1
#endif

int2 bounded(int2 p) {
    return clamp(p, 0, int2(w - 1, h - 1));
}
float3 colorAt(int2 p, bool reverse) {
    if (reverse) {
        return sourceB[bounded(p)].rgb;
    }
    return sourceA[bounded(p)].rgb;
}
float support(float3 c, float3 v) {
    float3 d = c - v;
    return exp(-dot(d, d) / (.08 * .08));
}
float costAt(int2 p, int2 d, bool reverse, float3 center, float feature[81]) {
    float3 targetCenter = colorAt(p + d, !reverse);
    float3 reference = center;
#ifdef P0_PATCH_RELATIVE_CENTER
    // 各自中心归一消除微光照偏置，绝对中心色差仍参与匹配置信度。
    reference = targetCenter;
#endif
    float error = 0;
    [loop] for (int k = 0; k < 81; ++k) {
        int2 q = p + int2(k % 9 - 4, k / 9 - 4);
        error += abs(feature[k] - support(reference, colorAt(q + d, !reverse)));
    }
    error /= 81;
    error += dot(abs(center - targetCenter), float3(1, 1, 1)) / 3;
    return error;
}

// 输出位移为 A 到 B 的全分辨率像素。低纹理或孔径歧义不生成种子。
[numthreads(8, 8, 1)]
void p0Match(uint3 id : SV_DispatchThreadID) {
    if (id.x >= qw || id.y >= qh) {
        return;
    }
    int2 p = int2(id.xy) * 4 + 1;
    float3 center = colorAt(p, false);
    float feature[81];
    float sum = 0;
    float squares = 0;
    [loop] for (int k = 0; k < 81; ++k) {
        float v = support(center, colorAt(p + int2(k % 9 - 4, k / 9 - 4), false));
        feature[k] = v;
        sum += v;
        squares += v * v;
    }
    if (squares / 81 - (sum / 81) * (sum / 81) < .015) {
        newMotion[id.xy] = 0;
        return;
    }
    float errors[25 + 25 * P0_PATCH_BASINS];
    int2 offsets[25 + 25 * P0_PATCH_BASINS];
    int count = 0;
    float best = 1e20;
    int2 motion = 0;
    [loop] for (int y = -8; y <= 8; y += 4) {
        [loop] for (int x = -8; x <= 8; x += 4) {
            float e = costAt(p, int2(x, y), false, center, feature);
            errors[count] = e;
            offsets[count] = int2(x, y);
            ++count;
            if (e < best) {
                best = e;
                motion = int2(x, y);
            }
        }
    }
    int2 coarse = motion;
#if P0_PATCH_BASINS > 1
    // 保留多个粗盆地；细搜去重，避免低代价真对应完全不进入候选集。
    bool chosen[25];
    [unroll] for (int k = 0; k < 25; ++k) {
        chosen[k] = false;
    }
    [loop] for (int basin = 0; basin < P0_PATCH_BASINS; ++basin) {
        float lowest = 1e20;
        int selected = 0;
        [loop] for (int k = 0; k < 25; ++k) {
            if (!chosen[k] && errors[k] < lowest) {
                lowest = errors[k];
                selected = k;
            }
        }
        chosen[selected] = true;
        coarse = offsets[selected];
        [loop] for (int y = -2; y <= 2; ++y) {
            [loop] for (int x = -2; x <= 2; ++x) {
                int2 d = clamp(coarse + int2(x, y), -8, 8);
                bool visited = false;
                [loop] for (int k = 0; k < count; ++k) {
                    if (all(offsets[k] == d)) {
                        visited = true;
                    }
                }
                if (visited) {
                    continue;
                }
                float e = costAt(p, d, false, center, feature);
                errors[count] = e;
                offsets[count] = d;
                ++count;
                if (e < best) {
                    best = e;
                    motion = d;
                }
            }
        }
    }
#else
    [loop] for (int y = -2; y <= 2; ++y) {
        [loop] for (int x = -2; x <= 2; ++x) {
            int2 d = clamp(coarse + int2(x, y), -8, 8);
            float e = costAt(p, d, false, center, feature);
            errors[count] = e;
            offsets[count] = d;
            ++count;
            if (e < best) {
                best = e;
                motion = d;
            }
        }
    }
#endif
    float next = 1e20;
    [loop] for (int k = 0; k < count; ++k) {
        int2 d = offsets[k] - motion;
        if (dot(d, d) >= 9) {
            next = min(next, errors[k]);
        }
    }
    // 最优落在有限搜索边界时，真实运动可能在窗口外，不能把截断值当小运动。
    if (best >= .035 || next - best <= .008 || abs(motion.x) >= 8 || abs(motion.y) >= 8) {
        newMotion[id.xy] = 0;
        return;
    }
    int2 target = p + motion;
    center = colorAt(target, true);
    [loop] for (int k = 0; k < 81; ++k) {
        feature[k] = support(center, colorAt(target + int2(k % 9 - 4, k / 9 - 4), true));
    }
    float backError = 1e20;
    int2 back = 0;
    count = 0;
    [loop] for (int y = -8; y <= 8; y += 4) {
        [loop] for (int x = -8; x <= 8; x += 4) {
            float e = costAt(target, int2(x, y), true, center, feature);
            errors[count] = e;
            offsets[count] = int2(x, y);
            ++count;
            if (e < backError) {
                backError = e;
                back = int2(x, y);
            }
        }
    }
#ifdef P0_PATCH_REVERSE_REFINE
#if P0_PATCH_BASINS > 1
    [unroll] for (int k = 0; k < 25; ++k) {
        chosen[k] = false;
    }
    [loop] for (int basin = 0; basin < P0_PATCH_BASINS; ++basin) {
        float lowest = 1e20;
        int selected = 0;
        [loop] for (int k = 0; k < 25; ++k) {
            if (!chosen[k] && errors[k] < lowest) {
                lowest = errors[k];
                selected = k;
            }
        }
        chosen[selected] = true;
        int2 reverseCoarse = offsets[selected];
        [loop] for (int y = -2; y <= 2; ++y) {
            [loop] for (int x = -2; x <= 2; ++x) {
                int2 d = clamp(reverseCoarse + int2(x, y), -8, 8);
                bool visited = false;
                [loop] for (int k = 0; k < count; ++k) {
                    if (all(offsets[k] == d)) {
                        visited = true;
                    }
                }
                if (visited) {
                    continue;
                }
                float e = costAt(target, d, true, center, feature);
                errors[count] = e;
                offsets[count] = d;
                ++count;
                if (e < backError) {
                    backError = e;
                    back = d;
                }
            }
        }
    }
#else
    int2 reverseCoarse = back;
    [loop] for (int y = -2; y <= 2; ++y) {
        [loop] for (int x = -2; x <= 2; ++x) {
            int2 d = clamp(reverseCoarse + int2(x, y), -8, 8);
            float e = costAt(target, d, true, center, feature);
            if (e < backError) {
                backError = e;
                back = d;
            }
        }
    }
#endif
#endif
    if (length(float2(back + motion)) > 2) {
        newMotion[id.xy] = 0;
        return;
    }
    newMotion[id.xy] = float4(motion, best, next - best);
}

[numthreads(8, 8, 1)]
void p0Spread(uint3 id : SV_DispatchThreadID) {
    if (id.x >= qw || id.y >= qh) {
        return;
    }
    float4 found = oldMotion[id.xy];
    if (found.w > 0) {
        newMotion[id.xy] = found;
        return;
    }
    int2 p = int2(id.xy) * 4 + 1;
    float3 c = colorAt(p, false);
    float best = 1e20;
    [loop] for (int y = -1; y <= 1; ++y) {
        [loop] for (int x = -1; x <= 1; ++x) {
            int2 q = clamp(int2(id.xy) + int2(x, y) * radius, 0, int2(qw - 1, qh - 1));
            float4 proposal = oldMotion[q];
            if (proposal.w <= 0) {
                continue;
            }
            float error = dot(abs(c - colorAt(p + int2(proposal.xy), true)), float3(1, 1, 1)) / 3;
            [unroll] for (int k = 1; k <= 5; ++k) {
                int2 samplePoint = int2(round(lerp(float2(p), float2(q * 4 + 1), float(k) / 5)));
                error = max(error, length(c - colorAt(samplePoint, false)));
            }
            if (error < .06 && error < best) {
                best = error;
                found = proposal;
            }
        }
    }
    newMotion[id.xy] = found;
}

[numthreads(8, 8, 1)]
void p0Pack(uint3 id : SV_DispatchThreadID) {
    if (id.x >= w || id.y >= h) {
        return;
    }
    int2 p = int2(id.xy);
    int2 base = p / 4;
    float3 c = colorAt(p, false);
    float4 v = 0;
    float best = 1e20;
    [loop] for (int y = -1; y <= 1; ++y) {
        [loop] for (int x = -1; x <= 1; ++x) {
            int2 q = clamp(base + int2(x, y), 0, int2(qw - 1, qh - 1));
            float4 candidate = oldMotion[q];
            if (candidate.w <= .008) {
                continue;
            }
            int2 seed = q * 4 + 1;
            if (length(c - colorAt(seed, false)) > .08 ||
                length(c - colorAt(p + int2(candidate.xy), true)) > .08) {
                continue;
            }
            float distance = dot(float2(seed - p), float2(seed - p));
            if (distance < best) {
                best = distance;
                v = candidate;
            }
        }
    }
    float code = 0;
    if (v.w > 0) {
        code = 4096 + round(v.x) + 8 + 32 * (round(v.y) + 8);
    }
    packedMotion[id.xy] = code;
}
