Texture2D<float4> previous : register(t0);
Texture2D<float4> current : register(t1);
RWTexture2D<float2> vectors : register(u0);
RWTexture2D<float> depth : register(u1);
cbuffer Params : register(b0) { int2 size; uint reset; };

// 每个 8x8 块以稀疏亮度 SAD 从粗到细搜索当前帧到上一帧的位置。
// 同分时优先短向量，避免静止桌面和重复纹理漂移。
groupshared float scores[64];
groupshared int2 best;
[numthreads(8,8,1)]
void estimate(uint2 block : SV_GroupID, uint2 tid : SV_GroupThreadID, uint lane : SV_GroupIndex) {
    const float3 luma = float3(.2126, .7152, .0722);
    if (!lane) best = 0;
    GroupMemoryBarrierWithGroupSync();
    if (!reset) {
        [loop] for (int step = 4; step > 0; step /= 2) {
            int2 v = best + (int2(tid) - 3) * step;
            float cost = .002 * dot(float2(v), float2(v));
            [unroll] for (int y = 1; y < 8; y += 2) {
                [unroll] for (int x = 1; x < 8; x += 2) {
                    int2 p = min(int2(block * 8) + int2(x,y), size - 1);
                    int2 q = clamp(p + v, 0, size - 1);
                    cost += abs(dot(current[p].rgb - previous[q].rgb, luma));
                }
            }
            scores[lane] = cost;
            GroupMemoryBarrierWithGroupSync();
            if (!lane) {
                int winner = 0;
                [loop] for (int i = 1; i < 64; ++i)
                    if (scores[i] < scores[winner]) winner = i;
                best += (int2(winner % 8, winner / 8) - 3) * step;
            }
            GroupMemoryBarrierWithGroupSync();
        }
    }
    uint2 pixel = block * 8 + tid;
    if (all(pixel < uint2(size))) {
        vectors[pixel] = best;
        depth[pixel] = .9;
    }
}
