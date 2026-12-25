StructuredBuffer<float4> weights : register(t2);
RWStructuredBuffer<float> mem : register(u0);
cbuffer Step : register(b0) {
    int op, dst, width, height;
    int input0, input1, iw, ih;
    int channels, stride, kernel, bias;
    int slope, param, offset, count;
    float scale, value, sx, sy;
};

float enhancedWeight(int i) {
    return weights[i >> 2][i & 3];
}

float4 enhancedRow(int row, int x) {
    float4 v = float4(0, mem[row], mem[row + 1], 0);
    if (x > 0) {
        v.x = mem[row - 1];
    }
    if (x + 2 < width) {
        v.w = mem[row + 2];
    }
    return v;
}

// Enhanced 的独立资源，不改变已测 DX11 核；同一输入块供八个通道复用。
[numthreads(16, 2, 1)]
void convolutionLiteEnhanced(uint3 id : SV_DispatchThreadID) {
    int x = id.x * 2;
    int y = id.y * 2;
    int co = id.z * 8;
    if (x >= width || y >= height) {
        return;
    }
    float4 acc[8];
    [unroll]
    for (int initCo = 0; initCo < 8; ++initCo) {
        acc[initCo] = enhancedWeight(bias + co + initCo);
    }
    int plane = width * height;
    int pos = y * width + x;
    int start = kernel + id.z * 2 * channels * 9;
    [loop]
    for (int ci = 0; ci < channels; ++ci) {
        int row = input0 + ci * plane + pos;
        float4 a = 0;
        if (y > 0) {
            a = enhancedRow(row - width, x);
        }
        float4 b = enhancedRow(row, x);
        float4 c = enhancedRow(row + width, x);
        float4 d = 0;
        if (y + 2 < height) {
            d = enhancedRow(row + 2 * width, x);
        }
        [unroll]
        for (int ky = 0; ky < 3; ++ky) {
            float4 u = a;
            float4 v = b;
            if (ky == 1) {
                u = b;
                v = c;
            } else if (ky == 2) {
                u = c;
                v = d;
            }
            int tap = start + ci * 9 + ky * 3;
            float4 w0 = weights[tap];
            float4 w1 = weights[tap + 1];
            float4 w2 = weights[tap + 2];
            float4 w3 = weights[tap + channels * 9];
            float4 w4 = weights[tap + channels * 9 + 1];
            float4 w5 = weights[tap + channels * 9 + 2];
            [unroll]
            for (int accCo = 0; accCo < 4; ++accCo) {
                acc[accCo] += float4(u.x, u.y, v.x, v.y) * w0[accCo];
                acc[accCo] += float4(u.y, u.z, v.y, v.z) * w1[accCo];
                acc[accCo] += float4(u.z, u.w, v.z, v.w) * w2[accCo];
                acc[accCo + 4] += float4(u.x, u.y, v.x, v.y) * w3[accCo];
                acc[accCo + 4] += float4(u.y, u.z, v.y, v.z) * w4[accCo];
                acc[accCo + 4] += float4(u.z, u.w, v.z, v.w) * w5[accCo];
            }
        }
    }
    [unroll]
    for (int outCo = 0; outCo < 8; ++outCo) {
        float4 v = acc[outCo];
        if (slope >= 0) {
            float gain = enhancedWeight(slope + co + outCo);
            [unroll]
            for (int j = 0; j < 4; ++j) {
                if (v[j] < 0) {
                    v[j] *= gain;
                }
            }
        }
        int base = dst + (co + outCo) * plane + pos;
        mem[base] = v.x;
        mem[base + 1] = v.y;
        mem[base + width] = v.z;
        mem[base + width + 1] = v.w;
    }
}
