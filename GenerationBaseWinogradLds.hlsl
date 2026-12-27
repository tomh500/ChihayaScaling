StructuredBuffer<float4> weights : register(t2);
RWStructuredBuffer<float> mem : register(u0);
cbuffer Step : register(b0) {
    int op, dst, width, height;
    int input0, input1, iw, ih;
    int channels, stride, kernel, bias;
    int slope, param, offset, count;
    float scale, value, sx, sy;
};

groupshared float baseV[1024];
groupshared float baseU[1024];

float baseLdsWeight(int i) {
    return weights[i >> 2][i & 3];
}

float baseLdsPixel(int row, int x) {
    if (x >= 0 && x < iw) {
        return mem[row + x];
    }
    return 0;
}

float4 baseLdsRow(int ci, int x, int y) {
    if (y < 0 || y >= ih) {
        return 0;
    }
    int row = input0 + (ci * ih + y) * iw;
    float4 v = float4(baseLdsPixel(row, x - 1), baseLdsPixel(row, x),
                      baseLdsPixel(row, x + 1), baseLdsPixel(row, x + 2));
    return float4(v.x - v.z, v.y + v.z, v.z - v.y, v.y - v.w);
}

void baseLdsPut(float4 v, int row, int k) {
    int base = row * 256 + k;
    baseV[base] = v.x;
    baseV[base + 64] = v.y;
    baseV[base + 128] = v.z;
    baseV[base + 192] = v.w;
}

// 二维 F(2x2,3x3) 的数学与旧核相同；这里改为 co1，并协作装入八通道一批。
// 64 线程覆盖 8 个横向 tile、8 个输出通道，只有 16 个标量累加器。
// 尾 tile/ci/co 必须填零，所有线程经过同样的两次屏障。
[numthreads(8, 8, 1)]
void convolutionBaseWinogradLds(uint3 group : SV_GroupID, uint tid : SV_GroupIndex) {
    int tile = tid % 8;
    int co = tid / 8;
    int x = (group.x * 8 + tile) * 2;
    int y = group.y * 2;
    int coOut = group.z * 8 + co;
    int active = channels - param;
    int blocks = (active + 7) >> 3;
    float4 acc0 = 0;
    float4 acc1 = 0;
    float4 acc2 = 0;
    float4 acc3 = 0;
    [loop]
    for (int batch = 0; batch < blocks; ++batch) {
        int ciLoad = batch * 8 + tid / 8;
        int i = ciLoad;
        if (ciLoad >= offset) {
            i += param;
        }
        float4 a = 0;
        float4 b = 0;
        float4 c = 0;
        float4 d = 0;
        if (ciLoad < active && x < width && y < height) {
            a = baseLdsRow(i, x, y - 1);
            b = baseLdsRow(i, x, y);
            c = baseLdsRow(i, x, y + 1);
            d = baseLdsRow(i, x, y + 2);
        }
        baseLdsPut(a - c, 0, tid);
        baseLdsPut(b + c, 1, tid);
        baseLdsPut(c - b, 2, tid);
        baseLdsPut(b - d, 3, tid);
        int start = op + (group.z * blocks + batch) * 256;
        [unroll]
        for (int j = 0; j < 4; ++j) {
            int k = tid + j * 64;
            float4 w = weights[start + k];
            baseU[k * 4] = w.x;
            baseU[k * 4 + 1] = w.y;
            baseU[k * 4 + 2] = w.z;
            baseU[k * 4 + 3] = w.w;
        }
        GroupMemoryBarrierWithGroupSync();
        [loop]
        for (int ci = 0; ci < 8; ++ci) {
            int k = ci * 8 + tile;
            int j = ci * 8 + co;
            float4 a = float4(baseV[k], baseV[k + 64], baseV[k + 128], baseV[k + 192]);
            float4 b = float4(baseU[j], baseU[j + 64], baseU[j + 128], baseU[j + 192]);
            acc0 += a * b;
            a = float4(baseV[k + 256], baseV[k + 320], baseV[k + 384], baseV[k + 448]);
            b = float4(baseU[j + 256], baseU[j + 320], baseU[j + 384], baseU[j + 448]);
            acc1 += a * b;
            a = float4(baseV[k + 512], baseV[k + 576], baseV[k + 640], baseV[k + 704]);
            b = float4(baseU[j + 512], baseU[j + 576], baseU[j + 640], baseU[j + 704]);
            acc2 += a * b;
            a = float4(baseV[k + 768], baseV[k + 832], baseV[k + 896], baseV[k + 960]);
            b = float4(baseU[j + 768], baseU[j + 832], baseU[j + 896], baseU[j + 960]);
            acc3 += a * b;
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (x >= width || y >= height || coOut >= count) {
        return;
    }
    float4 a = acc0 + acc1 + acc2;
    float4 b = acc1 - acc2 - acc3;
    float4 v = float4(a.x + a.y + a.z, a.y - a.z - a.w,
                      b.x + b.y + b.z, b.y - b.z - b.w);
    v += baseLdsWeight(bias + coOut);
    float gain = 1;
    if (slope >= 0) {
        gain = baseLdsWeight(slope + coOut);
    }
    [unroll]
    for (int j = 0; j < 4; ++j) {
        if (v[j] < 0) {
            v[j] *= gain;
        }
        int px = x + j % 2;
        int py = y + j / 2;
        if (px < width && py < height) {
            mem[dst + (coOut * height + py) * width + px] = v[j];
        }
    }
}
