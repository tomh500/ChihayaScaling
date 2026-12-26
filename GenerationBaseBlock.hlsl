StructuredBuffer<float4> weights : register(t2);
RWStructuredBuffer<float> mem : register(u0);
cbuffer Step : register(b0) {
    int op, dst, width, height;
    int input0, input1, iw, ih;
    int channels, stride, kernel, bias;
    int slope, param, offset, count;
    float scale, value, sx, sy;
};

// Base DX11 专用。一个组算 8x8x16 个输出，四个通道共用同一片输入。
groupshared float pixels[400];
groupshared float4 taps[144];

float scalar(int i) {
    return weights[i >> 2][i & 3];
}

[numthreads(16, 4, 1)]
void convolutionBaseBlock(uint3 group : SV_GroupID, uint tid : SV_GroupIndex) {
    int tx = (tid & 3) * 2;
    int ty = ((tid >> 2) & 3) * 2;
    int bank = tid >> 4;
    int co = int(group.z) * 16 + bank * 4;
    int x = int(group.x) * 8;
    int y = int(group.y) * 8;
    int active = channels - param;
    float4 initial = 0;
    if (co < count) {
        [unroll]
        for (int k = 0; k < 4; ++k) {
            initial[k] = scalar(bias + co + k);
        }
    }
    float4 a = initial;
    float4 b = initial;
    float4 c = initial;
    float4 d = initial;
    [loop]
    for (int base = 0; base < active; base += 4) {
        [unroll]
        for (uint p = tid; p < 400; p += 64) {
            int ci = base + int(p / 100u);
            int px = x + int(p % 10u) - 1;
            int py = y + int(p / 10u % 10u) - 1;
            float v = 0;
            if (ci < active && px >= 0 && px < iw && py >= 0 && py < ih) {
                if (ci >= offset) {
                    ci += param;
                }
                v = mem[input0 + (ci * ih + py) * iw + px];
            }
            pixels[p] = v;
        }
        [unroll]
        for (uint j = tid; j < 144; j += 64) {
            int block = int(group.z) * 4 + int(j / 36u);
            int ci = base + int(j / 9u % 4u);
            float4 w = 0;
            if (block * 4 < count && ci < active) {
                if (ci >= offset) {
                    ci += param;
                }
                w = weights[kernel + (block * channels + ci) * 9 + int(j % 9u)];
            }
            taps[j] = w;
        }
        GroupMemoryBarrierWithGroupSync();
        // 沿用 ci、ky、kx 的累加顺序。尾通道、边缘线程也必须完成屏障。
        [loop]
        for (int i = 0; i < min(4, active - base); ++i) {
            [unroll]
            for (int ky = 0; ky < 3; ++ky) {
                [unroll]
                for (int kx = 0; kx < 3; ++kx) {
                    int row = i * 100 + (ty + ky) * 10 + tx + kx;
                    float4 w = taps[bank * 36 + i * 9 + ky * 3 + kx];
                    a += pixels[row] * w;
                    b += pixels[row + 1] * w;
                    c += pixels[row + 10] * w;
                    d += pixels[row + 11] * w;
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
    x += tx;
    y += ty;
    if (x >= width || y >= height || co >= count) {
        return;
    }
    [unroll]
    for (int k = 0; k < 4; ++k) {
        int outBase = dst + ((co + k) * height + y) * width + x;
        float gain = scalar(slope + co + k);
        float4 v = float4(a[k], b[k], c[k], d[k]);
        [unroll]
        for (int j = 0; j < 4; ++j) {
            if (v[j] < 0) {
                v[j] *= gain;
            }
        }
        mem[outBase] = v.x;
        if (x + 1 < width) {
            mem[outBase + 1] = v.y;
        }
        if (y + 1 < height) {
            mem[outBase + width] = v.z;
            if (x + 1 < width) {
                mem[outBase + width + 1] = v.w;
            }
        }
    }
}
