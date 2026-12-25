StructuredBuffer<float4> weights : register(t2);
RWStructuredBuffer<float> mem : register(u0);
cbuffer Step : register(b0) {
    int op, dst, width, height;
    int input0, input1, iw, ih;
    int channels, stride, kernel, bias;
    int slope, param, offset, count;
    float scale, value, sx, sy;
};

float liteWeight(int i) {
    return weights[i >> 2][i & 3];
}

float litePixel(int row, int x) {
    if (x >= 0 && x < iw) {
        return mem[row + x];
    }
    return 0;
}

// 精确 Lite 的步长 2 卷积。四个位置的输入同时供八个输出通道使用。
// 不改变 ci、ky、kx 的累加次序，也不使用组共享内存或组同步。
[numthreads(8,4,1)]
void convolutionLiteCo8(uint3 id : SV_DispatchThreadID) {
    int x = id.x * 4;
    int y = id.y;
    int co = id.z * 8;
    if (x >= width || y >= height) {
        return;
    }
    float4 acc[8];
    [unroll]
    for (int co0 = 0; co0 < 8; ++co0) {
        acc[co0] = liteWeight(bias + co + co0);
    }
    int start = kernel + id.z * 2 * channels * 9;
    [loop]
    for (int ci = 0; ci < channels; ++ci) {
        [unroll]
        for (int ky = 0; ky < 3; ++ky) {
            int py = y * 2 + ky - 1;
            if (py < 0 || py >= ih) {
                continue;
            }
            int row = input0 + (ci * ih + py) * iw;
            int px = x * 2 - 1;
            float4 a = float4(litePixel(row, px), litePixel(row, px + 2),
                             litePixel(row, px + 4), litePixel(row, px + 6));
            float4 b = float4(litePixel(row, px + 1), litePixel(row, px + 3),
                             litePixel(row, px + 5), litePixel(row, px + 7));
            float4 c = float4(a.yzw, litePixel(row, px + 8));
            int tap = start + ci * 9 + ky * 3;
            float4 w0 = weights[tap];
            float4 w1 = weights[tap + 1];
            float4 w2 = weights[tap + 2];
            float4 w3 = weights[tap + channels * 9];
            float4 w4 = weights[tap + channels * 9 + 1];
            float4 w5 = weights[tap + channels * 9 + 2];
            [unroll]
            for (int co1 = 0; co1 < 4; ++co1) {
                acc[co1] += a * w0[co1];
                acc[co1] += b * w1[co1];
                acc[co1] += c * w2[co1];
                acc[co1 + 4] += a * w3[co1];
                acc[co1 + 4] += b * w4[co1];
                acc[co1 + 4] += c * w5[co1];
            }
        }
    }
    [unroll]
    for (int co2 = 0; co2 < 8; ++co2) {
        float4 v = acc[co2];
        if (slope >= 0) {
            float gain = liteWeight(slope + co + co2);
            [unroll]
            for (int j = 0; j < 4; ++j) {
                if (v[j] < 0) {
                    v[j] *= gain;
                }
            }
        }
        int base = dst + ((co + co2) * height + y) * width + x;
        [unroll]
        for (int j = 0; j < 4; ++j) {
            if (x + j < width) {
                mem[base + j] = v[j];
            }
        }
    }
}
