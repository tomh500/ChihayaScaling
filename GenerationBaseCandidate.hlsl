StructuredBuffer<float4> weights : register(t2);
RWStructuredBuffer<float> mem : register(u0);
cbuffer Step : register(b0) {
    int op, dst, width, height;
    int input0, input1, iw, ih;
    int channels, stride, kernel, bias;
    int slope, param, offset, count;
    float scale, value, sx, sy;
};

float baseScalarWeight(int i) {
    return weights[i >> 2][i & 3];
}

float basePixel(int row, int x) {
    if (x >= 0 && x < iw) {
        return mem[row + x];
    }
    return 0;
}

// 精确 Base 的步长 1 卷积。每组权重供八个连续位置使用，不改变单输出的累加次序。
// 输入的十列滑窗覆盖八个输出；不使用共享内存、组屏障或新的权重打包。
[numthreads(4, 8, 1)]
void convolutionBaseX8(uint3 id : SV_DispatchThreadID) {
    int x = id.x * 8;
    int y = id.y;
    int co = id.z * 4;
    if (x >= width || y >= height || co >= count) {
        return;
    }
    float4 acc[8];
    [unroll]
    for (int initCo = 0; initCo < 4; ++initCo) {
        float initial = baseScalarWeight(bias + min(co + initCo, count - 1));
        acc[initCo * 2] = initial;
        acc[initCo * 2 + 1] = initial;
    }
    int start = kernel + id.z * channels * 9;
    [loop]
    for (int ci = 0; ci < channels - param; ++ci) {
        int i = ci;
        if (ci >= offset) {
            i += param;
        }
        [unroll]
        for (int ky = 0; ky < 3; ++ky) {
            int py = y + ky - 1;
            if (py < 0 || py >= ih) {
                continue;
            }
            int row = input0 + (i * ih + py) * iw;
            float4 a = float4(basePixel(row, x - 1), basePixel(row, x),
                              basePixel(row, x + 1), basePixel(row, x + 2));
            float4 b = float4(basePixel(row, x + 3), basePixel(row, x + 4),
                              basePixel(row, x + 5), basePixel(row, x + 6));
            float2 c = float2(basePixel(row, x + 7), basePixel(row, x + 8));
            [unroll]
            for (int kx = 0; kx < 3; ++kx) {
                float4 u = a;
                float4 v = b;
                if (kx == 1) {
                    u = float4(a.yzw, b.x);
                    v = float4(b.yzw, c.x);
                } else if (kx == 2) {
                    u = float4(a.zw, b.xy);
                    v = float4(b.zw, c.xy);
                }
                float4 w = weights[start + i * 9 + ky * 3 + kx];
                [unroll]
                for (int accCo = 0; accCo < 4; ++accCo) {
                    acc[accCo * 2] += u * w[accCo];
                    acc[accCo * 2 + 1] += v * w[accCo];
                }
            }
        }
    }
    [unroll]
    for (int outCo = 0; outCo < 4; ++outCo) {
        if (co + outCo >= count) {
            continue;
        }
        float gain = 1;
        if (slope >= 0) {
            gain = baseScalarWeight(slope + co + outCo);
        }
        [unroll]
        for (int part = 0; part < 2; ++part) {
            float4 v = acc[outCo * 2 + part];
            int base = dst + ((co + outCo) * height + y) * width + x + part * 4;
            [unroll]
            for (int j = 0; j < 4; ++j) {
                if (v[j] < 0) {
                    v[j] *= gain;
                }
                if (x + part * 4 + j < width) {
                    mem[base + j] = v[j];
                }
            }
        }
    }
}
