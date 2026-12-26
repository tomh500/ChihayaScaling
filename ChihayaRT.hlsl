// chihaya.rt.motion.v2 的单次双向流采样。仅处理 SDR 原图，坐标与累积位移使用 FP32。
cbuffer Grid : register(b0) {
    uint2 sourceSize;
    uint2 motionSize;
    uint stride;
};
Texture2D<float4> frameA : register(t0);
Texture2D<float4> frameB : register(t1);
Texture2D<float4> flow : register(t2);
Texture2D<float> logits : register(t3);
SamplerState clampLinear : register(s0);
RWStructuredBuffer<uint2> inputPair : register(u0);

float3 box(Texture2D<float4> src, int2 p) {
    int2 q = p * stride;
    float3 rgb = src[q].rgb;
    if (stride == 2) {
        rgb = (rgb + src[q + int2(1, 0)].rgb + src[q + int2(0, 1)].rgb + src[q + 1].rgb) * 0.25;
    }
    return rgb;
}

// 步长 2 仅在池化时丢弃奇数尺寸的尾行或尾列，避免将边缘复制进平均值。
float3 reduceFrame(Texture2D<float4> src, float2 uv) {
    int2 size = int2(sourceSize / stride);
    float2 q = clamp(uv * size - 0.5, 0, size - 1);
    int2 a = int2(q);
    int2 b = min(a + 1, size - 1);
    float2 f = q - a;
    float3 top = lerp(box(src, a), box(src, int2(b.x, a.y)), f.x);
    float3 bottom = lerp(box(src, int2(a.x, b.y)), box(src, b), f.x);
    return lerp(top, bottom, f.y);
}

// 部分 SM5 驱动将正数向零截断。比较两侧的半精度数，正中取偶数。
uint nearestHalf(float v) {
    uint a = f32tof16(v);
    float x = f16tof32(a);
    if (x == v) {
        return a;
    }
    uint b = a + 1;
    if (x > v) {
        b = a - 1;
    }
    float da = abs(x - v);
    float db = abs(f16tof32(b) - v);
    if (db < da || (db == da && (a & 1u))) {
        return b;
    }
    return a;
}

[numthreads(8, 8, 1)]
void rtReduce(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= motionSize) || id.z >= 2) {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / motionSize;
    float3 rgb;
    if (id.z == 0) {
        rgb = reduceFrame(frameA, uv);
    } else {
        rgb = reduceFrame(frameB, uv);
    }
    uint3 bits = uint3(nearestHalf(rgb.r), nearestHalf(rgb.g), nearestHalf(rgb.b));
    uint index = (id.z * motionSize.y + id.y) * motionSize.x + id.x;
    inputPair[index] = uint2(bits.x | (bits.y << 16), bits.z);
}

// 归一化位移 dx / 网格宽 等价于先乘原宽 / 网格宽、再除以原宽。
// 先对 logit 插值，再转为前帧权重。保持原始纹理分辨率。
float4 rtCompose(float4 pos : SV_POSITION) : SV_Target {
    float2 uv = pos.xy / sourceSize;
    // 硬件采样器的分数精度会在遮罩突变处放大偏差，网格数据用 FP32 插值。
    float2 q = clamp(uv * motionSize - 0.5, 0, int2(motionSize) - 1);
    int2 p0 = int2(q);
    int2 p1 = min(p0 + 1, int2(motionSize) - 1);
    int2 px = int2(p1.x, p0.y);
    int2 py = int2(p0.x, p1.y);
    float2 f = q - p0;
    float4 d = lerp(lerp(flow[p0], flow[px], f.x), lerp(flow[py], flow[p1], f.x), f.y);
    float logit = lerp(lerp(logits[p0], logits[px], f.x), lerp(logits[py], logits[p1], f.x), f.y);
    float alpha = 1.0 / (1.0 + exp(-clamp(logit, -20, 20)));
    float3 a = frameA.SampleLevel(clampLinear, uv + d.xy / motionSize, 0).rgb;
    float3 b = frameB.SampleLevel(clampLinear, uv + d.zw / motionSize, 0).rgb;
    return float4(saturate(lerp(b, a, alpha)), 1);
}
