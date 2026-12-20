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
    float4 v=float4(0,mem[row],mem[row+1],0);
    if (x>0) {
        v.x=mem[row-1];
    }
    if (x+2<width) {
        v.w=mem[row+2];
    }
    return v;
}
[numthreads(16,2,1)]
void convolutionPlus(uint3 id : SV_DispatchThreadID) {
    int x=id.x*2, y=id.y*2, c=id.z*4;
    if (x>=width || y>=height) {
        return;
    }
    int firstTap=kernel+id.z*channels*9;
    float4 base;
    [unroll] for (int k=0;k<4;++k) base[k]=scalarWeight(bias+min(c+k,count-1));
    float4 s0=base, s1=base, s2=base, s3=base;
    int pos=y*width+x, plane=width*height;
    [loop] for (int ci=0;ci<channels-param;++ci) {
        int i=ci;
        if (ci>=offset) {
            i+=param;
        }
        int start=firstTap+i*9, row=input0+pos+i*plane;
        float4 a=0, e=0;
        if (y>0) {
            a=tileRow(row-width,x);
        }
        float4 b=tileRow(row,x);
        float4 d=tileRow(row+width,x);
        if (y+2<height) {
            e=tileRow(row+2*width,x);
        }
        [unroll] for (int j=0;j<3;++j) {
            float4 u=a, v=b;
            if (j==1) {
                u=b;
                v=d;
            } else if (j==2) {
                u=d;
                v=e;
            }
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
            if (slope>=0) {
                float gain=scalarWeight(slope+ch);
                [unroll] for (int lane=0;lane<4;++lane) {
                    if (z[lane]<0) {
                        z[lane]*=gain;
                    }
                }
            }
            int addr=dst+ch*plane+pos;
            mem[addr]=z.x;
            mem[addr+1]=z.y;
            mem[addr+width]=z.z;
            mem[addr+width+1]=z.w;
        }
    }
}

#ifndef CHI_SPIRV
Texture2D<float4> r3First : register(t0);
Texture2D<float4> r3Second : register(t1);
SamplerState r3Linear : register(s0);
cbuffer R3Time : register(b1) { float r3Phase; };

float r3Interpolate(int base, int2 p, float2 f) {
    int a=base+p.y*iw+p.x;
    int dx=min(1,iw-1-p.x);
    int dy=min(1,ih-1-p.y)*iw;
    return lerp(lerp(mem[a],mem[a+dx],f.x),lerp(mem[a+dy],mem[a+dy+dx],f.x),f.y);
}

float3 r3Difference(float2 a, float2 b) {
    return r3First.SampleLevel(r3Linear,a,0).rgb-r3Second.SampleLevel(r3Linear,b,0).rgb;
}

// 对 A(p+t*d)-B(p-(1-t)*d) 线性化。两端的梯度同号，
// 正则化避免单色边缘沿切线方向漂移。所有增量都以内部像素为单位。
float3 r3Gradient(float2 a, float2 b, float2 stepUV) {
    float3 ga=r3First.SampleLevel(r3Linear,a+stepUV,0).rgb-r3First.SampleLevel(r3Linear,a-stepUV,0).rgb;
    float3 gb=r3Second.SampleLevel(r3Linear,b+stepUV,0).rgb-r3Second.SampleLevel(r3Linear,b-stepUV,0).rgb;
    return lerp(gb,ga,r3Phase);
}

[numthreads(8,8,1)]
void r3Refine(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy>=uint2(width,height))) {
        return;
    }
    // 四分之一尺寸的 x65 以本层像素为单位。一次插值直达半尺寸存储、
    // 全尺寸位移，和渲染端原有的中心坐标及线性相位投影保持一致。
    float2 q=clamp((float2(id.xy)+.5)*.5-.5,0,float2(iw,ih)-1);
    int2 p=int2(q);
    float2 f=frac(q);
    float4 flow;
    [unroll] for (int k=0;k<4;++k) {
        flow[k]=4*r3Interpolate(input0+k*iw*ih,p,f);
    }
    float vis=r3Interpolate(input1,p,f);
    float2 invSize=1/float2(sx,sy);
    float2 center=2*float2(id.xy)+1;
    float2 a=(center+flow.xy)*invSize;
    float2 b=(center+flow.zw)*invSize;
    float2 margin=min(min(a,b),1-max(a,b));
    // 遮挡、越界区域沿用网络预测。限制每步长度，
    // 只在实际重新采样后颜色误差下降时接受相对位移修正。
    [branch] if (abs(vis)<4 && all(margin>=2*invSize)) {
        float3 diff=r3Difference(a,b);
        float err=dot(diff,diff);
        [branch] if (err>.0001 && err<.48) {
            float3 gx=r3Gradient(a,b,float2(.5*invSize.x,0));
            float3 gy=r3Gradient(a,b,float2(0,.5*invSize.y));
            float regularizer=.0016+.04*err;
            float xx=dot(gx,gx)+regularizer, yy=dot(gy,gy)+regularizer, xy=dot(gx,gy);
            float u=dot(diff,gx), v=dot(diff,gy);
            float2 delta=float2(xy*v-yy*u,xy*u-xx*v)/(xx*yy-xy*xy);
            delta*=rsqrt(1+dot(delta,delta)) * saturate(2-.5*abs(vis));
            float4 candidate=flow+float4(r3Phase*delta,(r3Phase-1)*delta);
            float3 check=r3Difference((center+candidate.xy)*invSize,(center+candidate.zw)*invSize);
            if (dot(check,check)<err) {
                flow=candidate;
                err=dot(check,check);
            }
        }
        // 匀速轨迹应满足 (1-t)A+tB=0。仅在两帧能互相解释时消除共同漂移，
        // 保留两端的相对位移，避免把物体的运动带入静止背景。
        float2 drift=lerp(flow.xy,flow.zw,r3Phase);
        float trust=saturate(1-err*20)*saturate(2-.5*abs(vis));
        drift*=trust*rsqrt(1+.25*dot(drift,drift));
        flow-=drift.xyxy;
    }
    int start=dst+id.y*width+id.x;
    int plane=width*height;
    [unroll] for (int j=0;j<4;++j) {
        mem[start+j*plane]=flow[j];
    }
    mem[start+4*plane]=vis;
}

// 横向 F(4,3) 的 6 个输入点覆盖连续 4 个输出，首尾各补一个零。
void r3TransformRow(int row, int x, out float v[6]) {
    float a=0, f=0;
    if (x>0) {
        a=mem[row-1];
    }
    if (x+4<width) {
        f=mem[row+4];
    }
    float b=mem[row], c=mem[row+1], d=mem[row+2], e=mem[row+3];
    float u=e-4*c, t=d-4*b, s=e-c, r=2*(d-b);
    v[0]=4*a-5*c+e;
    v[1]=u+t;
    v[2]=u-t;
    v[3]=s+r;
    v[4]=s-r;
    v[5]=4*b-5*d+f;
}

// R3 的末级每线程算 4×2 个位置、4 个通道。纵向直接点积，
// 上下两个输出共用三行权重。每行只在跨通道累加完成后做一次逆变换。
[numthreads(8,4,1)]
void convolutionR3Row4(uint3 id : SV_DispatchThreadID) {
    int x=id.x*4, y=id.y*2, c=id.z*4;
    if (x>=width || y>=height) {
        return;
    }
    int pos=y*width+x, plane=width*height;
    int start=op+id.z*channels*18;
    float4 acc[12];
    [unroll] for (int k=0;k<12;++k) {
        acc[k]=0;
    }
    [loop] for (int i=0;i<channels;++i) {
        int row=input0+pos+i*plane;
        float a[6], b[6], d[6], e[6];
        [unroll] for (int z=0;z<6;++z) {
            a[z]=0;
            e[z]=0;
        }
        if (y>0) {
            r3TransformRow(row-width,x,a);
        }
        r3TransformRow(row,x,b);
        r3TransformRow(row+width,x,d);
        if (y+2<height) {
            r3TransformRow(row+2*width,x,e);
        }
        [unroll] for (int j=0;j<6;++j) {
            int tap=start+i*18+j;
            float4 k0=weights[tap], k1=weights[tap+6], k2=weights[tap+12];
            acc[j]+=a[j]*k0;
            acc[j]+=b[j]*k1;
            acc[j]+=d[j]*k2;
            acc[j+6]+=b[j]*k0;
            acc[j+6]+=d[j]*k1;
            acc[j+6]+=e[j]*k2;
        }
    }
    [unroll] for (int r=0;r<2;++r) {
        int p=r*6;
        float4 u=acc[p+1]+acc[p+2], v=acc[p+1]-acc[p+2];
        float4 s=acc[p+3]+acc[p+4], t=acc[p+3]-acc[p+4];
        float4 z0=acc[p]+u+s, z1=v+2*t, z2=u+4*s, z3=v+8*t+acc[p+5];
        [unroll] for (int m=0;m<4;++m) {
            float4 z=float4(z0[m],z1[m],z2[m],z3[m])+scalarWeight(bias+c+m);
            float gain=scalarWeight(slope+c+m);
            int addr=dst+(c+m)*plane+pos+r*width;
            [unroll] for (int lane=0;lane<4;++lane) {
                if (z[lane]<0) {
                    z[lane]*=gain;
                }
                mem[addr+lane]=z[lane];
            }
        }
    }
}

float4 winogradInput(float4 v) {
    return float4(v.x-v.z,v.y+v.z,v.z-v.y,v.y-v.w);
}

// R3 实验入口。每个 2x2 块先求 B^T d B，跨输入通道累加后只做一次 A^T M A。
// 每通道的乘法从 36 组降到 16 组，代价是更多累加寄存器和变换后的 FP32 权重。
[numthreads(16,2,1)]
void convolutionWinograd(uint3 id : SV_DispatchThreadID) {
    int x=id.x*2, y=id.y*2, c=id.z*4;
    if (x>=width || y>=height) {
        return;
    }
    int pos=y*width+x, plane=width*height;
    int firstTap=op+id.z*channels*16;
    float4 sums[16];
    [unroll] for (int k=0;k<16;++k) {
        sums[k]=0;
    }
    [loop] for (int ci=0;ci<channels-param;++ci) {
        int i=ci;
        if (ci>=offset) {
            i+=param;
        }
        int row=input0+i*plane+pos;
        float4 a=0, e=0;
        if (y>0) {
            a=winogradInput(tileRow(row-width,x));
        }
        float4 b=winogradInput(tileRow(row,x));
        float4 d=winogradInput(tileRow(row+width,x));
        if (y+2<height) {
            e=winogradInput(tileRow(row+2*width,x));
        }
        int start=firstTap+i*16;
        [unroll] for (int j=0;j<4;++j) {
            sums[j]+=(a[j]-d[j])*weights[start+j];
            sums[4+j]+=(b[j]+d[j])*weights[start+4+j];
            sums[8+j]+=(d[j]-b[j])*weights[start+8+j];
            sums[12+j]+=(b[j]-e[j])*weights[start+12+j];
        }
    }
    float4 upper[4], lower[4];
    [unroll] for (int col=0;col<4;++col) {
        upper[col]=sums[col]+sums[4+col]+sums[8+col];
        lower[col]=sums[4+col]-sums[8+col]-sums[12+col];
    }
    float4 p=upper[0]+upper[1]+upper[2], q=upper[1]-upper[2]-upper[3];
    float4 r=lower[0]+lower[1]+lower[2], s=lower[1]-lower[2]-lower[3];
    [unroll] for (int m=0;m<4;++m) {
        int ch=c+m;
        if (ch>=count) {
            continue;
        }
        float4 z=float4(p[m],q[m],r[m],s[m])+scalarWeight(bias+ch);
        if (slope>=0) {
            float gain=scalarWeight(slope+ch);
            [unroll] for (int lane=0;lane<4;++lane) {
                if (z[lane]<0) {
                    z[lane]*=gain;
                }
            }
        }
        int addr=dst+ch*plane+pos;
        mem[addr]=z.x;
        mem[addr+1]=z.y;
        mem[addr+width]=z.z;
        mem[addr+width+1]=z.w;
    }
}
#endif
