StructuredBuffer<float4> weights : register(t2);
RWStructuredBuffer<float> mem : register(u0);
cbuffer Step : register(b0) {
    int op, dst, width, height;
    int input0, input1, iw, ih;
    int channels, stride, kernel, bias;
    int slope, param, offset, count;
    float scale, value, sx, sy;
};

groupshared float rowsV[480];
groupshared float rowsU[576];

float rowsWeight(int i) {
    return weights[i >> 2][i & 3];
}

// 每行由八个 tile 载入前八列，tile0/1 补末两列，免去 patch 除模。
[numthreads(8, 8, 1)]
void convolutionBaseDirectLdsRows(uint3 group : SV_GroupID, uint tid : SV_GroupIndex) {
    int tile = tid & 7;
    int co = tid >> 3;
    int tx = tile & 3;
    int ty = tile >> 2;
    int x = int(group.x) * 8 + tx * 2;
    int y = int(group.y) * 4 + ty * 2;
    int coOut = int(group.z) * 8 + co;
    int active = channels - param;
    int blocks = (active + 7) >> 3;
    float4 acc = rowsWeight(bias + min(coOut, count - 1));
    [loop]
    for (int batch = 0; batch < blocks; ++batch) {
        int ciLoad = batch * 8 + co;
        int i = ciLoad;
        if (ciLoad >= offset) {
            i += param;
        }
        [unroll]
        for (int ry = 0; ry < 6; ++ry) {
            int px = int(group.x) * 8 + tile - 1;
            int py = int(group.y) * 4 + ry - 1;
            float a = 0;
            float b = 0;
            if (ciLoad < active && py >= 0 && py < ih) {
                int base = input0 + (i * ih + py) * iw;
                if (px >= 0 && px < iw) {
                    a = mem[base + px];
                }
                if (tile < 2 && px + 8 < iw) {
                    b = mem[base + px + 8];
                }
            }
            rowsV[co * 60 + ry * 10 + tile] = a;
            if (tile < 2) {
                rowsV[co * 60 + ry * 10 + tile + 8] = b;
            }
        }
        int start = op + (int(group.z) * blocks + batch) * 144;
        [unroll]
        for (int load = 0; load < 3; ++load) {
            int k = int(tid) + load * 64;
            if (k < 144) {
                float4 w = weights[start + k];
                rowsU[k * 4] = w.x;
                rowsU[k * 4 + 1] = w.y;
                rowsU[k * 4 + 2] = w.z;
                rowsU[k * 4 + 3] = w.w;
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
                    int row = ci * 60 + (ty * 2 + ky) * 10 + tx * 2 + kx;
                    float4 v = float4(rowsV[row], rowsV[row + 1], rowsV[row + 10], rowsV[row + 11]);
                    float w = rowsU[(ci * 9 + ky * 3 + kx) * 8 + co];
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
        gain = rowsWeight(slope + coOut);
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
