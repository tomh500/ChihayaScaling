// 与 Generation.h 的 Args 和原版卷积共享常量布局、四通道权重和张量存储区。
StructuredBuffer<float4> weights : register(t2);
float scalarWeight(uint i) { return weights[i>>2][i&3]; }
#ifdef CHI_SPIRV
[[vk::binding(7)]]
#endif
RWStructuredBuffer<float> mem : register(u0);
#ifdef CHI_SPIRV
[[vk::push_constant]]
#endif
cbuffer Step : register(b0) {
    int op, dst, width, height;
    int input0, input1, iw, ih;
    int channels, stride, kernel, bias;
    int slope, param, offset, count;
    float scale, value, sx, sy;
};

// 步长为 1 且宽高为偶数时，2×2 个输出共用 4×4 输入和九组权重。
// 各像素仍按原有顺序做 FP32 累加，输入范围外的采样点补零。
float4 tileRow(int row, int x) {
    return float4(x>0 ? mem[row-1] : 0, mem[row], mem[row+1], x+2<width ? mem[row+2] : 0);
}
[numthreads(16,2,1)]
void convolutionPlus(uint3 id : SV_DispatchThreadID) {
    int x=id.x*2, y=id.y*2, c=id.z*4;
    if (x>=width || y>=height) return;
    int firstTap=kernel+id.z*channels*9;
    float4 base;
    [unroll] for (int k=0;k<4;++k) base[k]=scalarWeight(bias+min(c+k,count-1));
    float4 s0=base, s1=base, s2=base, s3=base;
    int pos=y*width+x, plane=width*height;
    [loop] for (int ci=0;ci<channels-param;++ci) {
        int i=ci<offset ? ci : ci+param;
        int start=firstTap+i*9, row=input0+pos+i*plane;
        float4 a=y>0 ? tileRow(row-width,x) : 0;
        float4 b=tileRow(row,x);
        float4 d=tileRow(row+width,x);
        float4 e=y+2<height ? tileRow(row+2*width,x) : 0;
        [unroll] for (int j=0;j<3;++j) {
            float4 u=j==0 ? a : j==1 ? b : d;
            float4 v=j==0 ? b : j==1 ? d : e;
            int tap=start+j*3;
            float4 k0=weights[tap], k1=weights[tap+1], k2=weights[tap+2];
            s0+=u.x*k0;
            s0+=u.y*k1;
            s0+=u.z*k2;
            s1+=u.y*k0;
            s1+=u.z*k1;
            s1+=u.w*k2;
            s2+=v.x*k0;
            s2+=v.y*k1;
            s2+=v.z*k2;
            s3+=v.y*k0;
            s3+=v.z*k1;
            s3+=v.w*k2;
        }
    }
    [unroll] for (int m=0;m<4;++m) {
        int ch=c+m;
        if (ch<count) {
            float4 z=float4(s0[m],s1[m],s2[m],s3[m]);
            if (slope>=0) z=z<0 ? z*scalarWeight(slope+ch) : z;
            int addr=dst+ch*plane+pos;
            mem[addr]=z.x;
            mem[addr+1]=z.y;
            mem[addr+width]=z.z;
            mem[addr+width+1]=z.w;
        }
    }
}
