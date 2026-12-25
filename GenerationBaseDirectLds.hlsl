StructuredBuffer<float4> weights : register(t2);
RWStructuredBuffer<float> mem : register(u0);
cbuffer Step : register(b0) {
    int op, dst, width, height;
    int input0, input1, iw, ih;
    int channels, stride, kernel, bias;
    int slope, param, offset, count;
    float scale, value, sx, sy;
};

groupshared float directV[576];
groupshared float directU[576];

float directLdsWeight(int i) {
    return weights[i >> 2][i & 3];
}

float directLdsPixel(int row, int x) {
    if (x >= 0 && x < iw) {
        return mem[row + x];
    }
    return 0;
}

// 每线程只累加一个 co 的 2x2 输出，ci/ky/kx 次序与原直接卷积相同。
// 64 线程共享 ci8 的 18x4 patch 和 co8 原权重，不复用旧 r3Wide 入口。
[numthreads(8, 8, 1)]
void convolutionBaseDirectLds(uint3 group : SV_GroupID, uint tid : SV_GroupIndex) {
    int tile = tid & 7;
    int co = tid >> 3;
    int x = int(group.x) * 16 + tile * 2;
    int y = int(group.y) * 2;
    int coOut = int(group.z) * 8 + co;
    int active = channels - param;
    int blocks = (active + 7) >> 3;
    float4 acc = directLdsWeight(bias + min(coOut, count - 1));
    [loop]
    for (int batch = 0; batch < blocks; ++batch) {
        int ciLoad = batch * 8 + co;
        int i = ciLoad;
        if (ciLoad >= offset) {
            i += param;
        }
        [unroll]
        for (int ky = 0; ky < 4; ++ky) {
            int py = y + ky - 1;
            float a = 0;
            float b = 0;
            float c = 0;
            if (ciLoad < active && py >= 0 && py < ih) {
                int row = input0 + (i * ih + py) * iw;
                a = directLdsPixel(row, x - 1);
                b = directLdsPixel(row, x);
                if (tile < 2) {
                    c = directLdsPixel(row, int(group.x) * 16 + 15 + tile);
                }
            }
            int base = co * 72 + ky * 18;
            directV[base + tile * 2] = a;
            directV[base + tile * 2 + 1] = b;
            if (tile < 2) {
                directV[base + 16 + tile] = c;
            }
        }
        int start = op + (int(group.z) * blocks + batch) * 144;
        [unroll]
        for (int j = 0; j < 3; ++j) {
            int k = int(tid) + j * 64;
            if (k < 144) {
                float4 w = weights[start + k];
                directU[k * 4] = w.x;
                directU[k * 4 + 1] = w.y;
                directU[k * 4 + 2] = w.z;
                directU[k * 4 + 3] = w.w;
            }
        }
        GroupMemoryBarrierWithGroupSync();
        int n = min(8, active - batch * 8);
        [loop]
        for (int ci = 0; ci < n; ++ci) {
            [unroll]
            for (int ky = 0; ky < 3; ++ky) {
                [unroll]
                for (int kx = 0; kx < 3; ++kx) {
                    int row = ci * 72 + ky * 18 + tile * 2 + kx;
                    float4 v = float4(directV[row], directV[row + 1],
                                      directV[row + 18], directV[row + 19]);
                    float w = directU[(ci * 9 + ky * 3 + kx) * 8 + co];
                    acc += v * w;
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (x >= width || y >= height || coOut >= count) {
        return;
    }
    float gain = 1;
    if (slope >= 0) {
        gain = directLdsWeight(slope + coOut);
    }
    [unroll]
    for (int j = 0; j < 4; ++j) {
        if (acc[j] < 0) {
            acc[j] *= gain;
        }
        int px = x + j % 2;
        int py = y + j / 2;
        if (px < width && py < height) {
            mem[dst + (coOut * height + py) * width + px] = acc[j];
        }
    }
}
