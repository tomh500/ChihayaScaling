// FlyHigh pair classifier: measure the change, then search only for plausible cuts.
Texture2D<float4> a : register(t0);
Texture2D<float4> b : register(t1);
SamplerState bilinear : register(s0);
RWStructuredBuffer<uint> data : register(u0);
static const float3 luma = float3(0.2126,0.7152,0.0722);
static const uint pixels = 96*54;
static const uint tiles = 10+2*pixels;

groupshared float changes[72];
[numthreads(8,9,1)]
void compare(uint3 id:SV_DispatchThreadID,uint i:SV_GroupIndex) {
    float2 uv=(id.xy+0.5)/float2(48,27);
    float3 delta=b.SampleLevel(bilinear,uv,0).rgb-a.SampleLevel(bilinear,uv,0).rgb;
    uint diff=uint(dot(abs(delta),float3(255,255,255)));
    InterlockedAdd(data[0],diff);
    InterlockedMax(data[1],diff);
    changes[i]=dot(delta,luma);
    GroupMemoryBarrierWithGroupSync();
    if (!i) {
        float sum=0,total=0;
        for (int j=0;j<72;++j) { sum+=changes[j]; total+=abs(changes[j]); }
        if (abs(sum)>=0.74*total) InterlockedMax(data[2],uint(round(abs(sum)*255/72)));
    }
}
uint pack(float3 v) {
    uint3 p=uint3(round(v*255));
    return p.x | (p.y<<8) | (p.z<<16);
}
[numthreads(8,6,1)]
void cells(uint3 id:SV_DispatchThreadID) {
    if (data[0]<0.03*48*27*765) return;
    float3 ca=0,cb=0;
    for (uint i=0;i<16;++i) {
        float2 uv=(id.xy+(float2(i%4,i/4)+0.5)*0.25)/float2(96,54);
        ca+=a.SampleLevel(bilinear,uv,0).rgb/16;
        cb+=b.SampleLevel(bilinear,uv,0).rgb/16;
    }
    uint pos=10+id.y*96+id.x;
    data[pos]=pack(ca);
    data[pos+pixels]=pack(cb);
    float light=dot(cb-ca,luma)*1020;
    InterlockedAdd(data[light>0?5:6],uint(abs(light)));
}
float3 pixel(uint layer,int2 p) {
    uint v=data[10+layer*pixels+p.y*96+p.x];
    return float3(v&255,(v>>8)&255,(v>>16)&255);
}
bool search() {
    return data[0]>=0.06*48*27*765 || (data[0]>=0.045*48*27*765 && data[2]>=32);
}
groupshared uint best, still;
[numthreads(64,1,1)]
void movement(uint3 group:SV_GroupID,uint lane:SV_GroupIndex) {
    if (!lane) { best=0; still=0; }
    GroupMemoryBarrierWithGroupSync();
    int2 origin=int2(group.xy)*int2(8,6);
    uint layer=group.z;
    if (search()) {
        for (uint s=lane;s<825;s+=64) {
            int2 shift=int2(s%33,s/33)-int2(16,12);
            if (any(origin+shift<0) || any(origin+shift>int2(88,48))) continue;
            float error=0;
            [loop] for (uint i=0;i<48;++i) {
                int2 p=origin+int2(i%8,i/8);
                error+=dot(abs(pixel(layer,p+shift)-pixel(1-layer,p)),float3(1,1,1));
            }
            if (all(shift==0)) still=uint(error);
            uint cost=uint(error)+6*(abs(shift.x)+abs(shift.y));
            InterlockedMax(best,((65535-cost)<<10)|(825-s));
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane || !best) return;
    uint k=825-(best&1023);
    int2 d=int2(k%33,k/33);
    uint err=65535-(best>>10)-6*(abs(d.x-16)+abs(d.y-12));
    float3 avg=0;
    [loop] for (uint j=0;j<48;++j) avg+=pixel(1-layer,origin+int2(j%8,j/8))/48;
    float contrast=0;
    [loop] for (uint n=0;n<48;++n)
        contrast+=dot(abs(pixel(1-layer,origin+int2(n%8,n/8))-avg),float3(1,1,1));
    data[tiles+layer*108+group.y*12+group.x]=uint(d.y*64+d.x) |
        (err>1728?0x80000000u:0u) | (still>1152?0x40000000u:0u) | (contrast>400?0x20000000u:0u);
}
int2 shiftOf(uint v) { return int2(v&63,(v>>6)&63); }
[numthreads(64,1,1)]
void summarize(uint3 id:SV_DispatchThreadID) {
    if (!search() || id.x>=216) return;
    uint i=id.x, tile=data[tiles+i];
    uint textured=(tile>>29)&1, lost=tile>>31;
    InterlockedAdd(data[3],lost);
    InterlockedAdd(data[7],textured);
    InterlockedAdd(data[8],lost&textured);
    if (!(tile&0x40000000)) return;
    int2 p=int2(i%12,(i%108)/12);
    for (uint n=0;n<4;++n) {
        int2 q=p+int2(int(n==0)-int(n==1),int(n==2)-int(n==3));
        if (any(q<0) || any(q>=int2(12,9))) continue;
        uint other=data[tiles+(i/108)*108+q.y*12+q.x];
        if (all(abs(shiftOf(tile)-shiftOf(other))<=2)) return;
    }
    InterlockedAdd(data[4],1);
    InterlockedAdd(data[9],textured);
}
