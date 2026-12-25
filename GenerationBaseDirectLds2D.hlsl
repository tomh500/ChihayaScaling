StructuredBuffer<float4> weights : register(t2);
RWStructuredBuffer<float> mem : register(u0);
cbuffer Step : register(b0) {
    int op, dst, width, height;
    int input0, input1, iw, ih;
    int channels, stride, kernel, bias;
    int slope, param, offset, count;
    float scale, value, sx, sy;
};

groupshared float direct2dV[480];
groupshared float direct2dU[576];

float direct2dWeight(int i) {
    return weights[i >> 2][i & 3];
}

// 4x2 个 tile 共用 10x6 patch；权重沿用独立 direct pack，累加次序不变。
[numthreads(8, 8, 1)]
void convolutionBaseDirectLds2D(uint3 group : SV_GroupID, uint tid : SV_GroupIndex) {
    int tile = tid & 7;
    int co = tid >> 3;
    int tx = tile & 3;
    int ty = tile >> 2;
    int x = int(group.x) * 8 + tx * 2;
    int y = int(group.y) * 4 + ty * 2;
    int coOut = int(group.z) * 8 + co;
    int active = channels - param;
    int blocks = (active + 7) >> 3;
    float4 acc = direct2dWeight(bias + min(coOut, count - 1));
    [loop]
    for (int batch = 0; batch < blocks; ++batch) {
        int ciLoad = batch * 8 + co;
        int i = ciLoad;
        if (ciLoad >= offset) {
            i += param;
        }
        [unroll]
        for (int j = 0; j < 8; ++j) {
            uint p = uint(tile) + uint(j) * 8u;
            if (p < 60u) {
                int px = int(group.x) * 8 + int(p % 10u) - 1;
                int py = int(group.y) * 4 + int(p / 10u) - 1;
                float v = 0;
                if (ciLoad < active && px >= 0 && px < iw && py >= 0 && py < ih) {
                    v = mem[input0 + (i * ih + py) * iw + px];
                }
                direct2dV[co * 60 + p] = v;
            }
        }
        int start = op + (int(group.z) * blocks + batch) * 144;
        [unroll]
        for (int load = 0; load < 3; ++load) {
            int k = int(tid) + load * 64;
            if (k < 144) {
                float4 w = weights[start + k];
                direct2dU[k * 4] = w.x;
                direct2dU[k * 4 + 1] = w.y;
                direct2dU[k * 4 + 2] = w.z;
                direct2dU[k * 4 + 3] = w.w;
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
                    float4 v = float4(direct2dV[row], direct2dV[row + 1],
                                      direct2dV[row + 10], direct2dV[row + 11]);
                    float w = direct2dU[(ci * 9 + ky * 3 + kx) * 8 + co];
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
        gain = direct2dWeight(slope + coOut);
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
