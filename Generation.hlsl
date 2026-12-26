// D3D11 和 D3D12 共用的 FlyHigh 模型算子。
// 依据 getflyhigh 的模型规范及引擎实现，来源见 NOTICE.txt。
Texture2D<float4> first : register(t0);
Texture2D<float4> second : register(t1);
SamplerState bilinear : register(s0);
StructuredBuffer<float4> weights : register(t2);
float scalarWeight(uint i) { return weights[i>>2][i&3]; }
#ifdef CHI_SPIRV
[[vk::binding(7)]]
#endif
RWStructuredBuffer<float> mem : register(u0);
StructuredBuffer<float> maps : register(t3);
Texture2D<float> protection : register(t4);

#ifdef CHI_SPIRV
[[vk::push_constant]]
#endif
cbuffer Step : register(b0) {
    int op, dst, width, height;
    int input0, input1, iw, ih;
    int channels, stride, kernel, bias;
    int slope, param, offset, count;
    float scale, value, sx, sy;
#ifdef CHI_SPIRV
    float t, previousPair, linearPhase, padding;
};
#else
};
cbuffer Time : register(b1) { float t, previousPair, linearPhase, padding; };
#endif

// Practical-RIFE 使用像素优先的四通道组。复用原来的结构化缓冲区，位转换保留半精度原码。
#ifndef CHI_SPIRV
float4 rifeHalf(uint2 v) {
    return float4(f16tof32(v.x),f16tof32(v.x>>16),f16tof32(v.y),f16tof32(v.y>>16));
}
float4 rifeRead(int i) {
    return rifeHalf(asuint(float2(mem[2*i],mem[2*i+1])));
}
void rifeWrite(int i,float4 v) {
    uint4 bits=f32tof16(v);
    mem[2*i]=asfloat(bits.x|(bits.y<<16));
    mem[2*i+1]=asfloat(bits.z|(bits.w<<16));
}
float4 rifeSample(int base,float2 p,int groups,bool outputMap) {
    p=clamp(p,0,int2(iw,ih)-1);
    int2 q=int2(p);
    float2 f=frac(p);
    int a=base+(q.y*iw+q.x)*groups;
    int dx=min(1,iw-1-q.x)*groups;
    int dy=min(1,ih-1-q.y)*iw*groups;
    float4 v[4];
    [unroll] for (int k=0;k<4;k++) {
        int i=a+(k&1)*dx+(k>>1)*dy;
        if (outputMap) {
            v[k]=rifeHalf(asuint(float2(maps[2*i],maps[2*i+1])));
        } else {
            v[k]=rifeRead(i);
        }
    }
    return lerp(lerp(v[0],v[1],f.x),lerp(v[2],v[3],f.x),f.y);
}
[numthreads(8,8,1)]
void rifeInput(uint3 id:SV_DispatchThreadID) {
    if (any(id.xy>=uint2(width,height))) {
        return;
    }
    int i=id.y*width+id.x;
    float2 uv=(float2(id.xy)+.5)/float2(width,height);
    rifeWrite(i,float4(first.SampleLevel(bilinear,uv,0).rgb,0));
    rifeWrite(i+width*height,float4(second.SampleLevel(bilinear,uv,0).rgb,0));
}
// 沿用上一对 B 的四通道特征，直接搬运两个半精度对，避免半精度往返转换。
[numthreads(8,8,1)]
void rifeCarry(uint3 id:SV_DispatchThreadID) {
    if (any(id.xy>=uint2(width,height))) {
        return;
    }
    int i=id.y*width+id.x, n=width*height;
    int src=2*(3*n+i), dest=2*(2*n+i);
    mem[dest]=mem[src];
    mem[dest+1]=mem[src+1];
    float2 uv=(float2(id.xy)+.5)/float2(width,height);
    rifeWrite(i,float4(first.SampleLevel(bilinear,uv,0).rgb,0));
    rifeWrite(i+n,float4(second.SampleLevel(bilinear,uv,0).rgb,0));
}
// 步长 1 的相邻输出共用一次 4x4 权重解码。保持每个像素的 tap、通道累加顺序。
[numthreads(8,8,1)]
void rifePair(uint3 id:SV_DispatchThreadID) {
    int2 p=int2(id.x*2,id.y);
    if (p.x>=width || p.y>=height) {
        return;
    }
    float4 a=weights[bias+id.z], b=a;
    [loop] for (int y=0;y<3;y++) {
        int row=p.y+y-1;
        if (row<0 || row>=ih) {
            continue;
        }
        [loop] for (int x=0;x<3;x++) {
            int col=p.x+x-1;
            int src=input0+(row*iw+col)*channels;
            int start=kernel+(id.z*9+y*3+x)*channels*2;
            [loop] for (int c=0;c<channels;c++) {
                uint4 u=asuint(weights[start+c*2]);
                uint4 r=asuint(weights[start+c*2+1]);
                float4x4 w=float4x4(rifeHalf(u.xy),rifeHalf(u.zw),rifeHalf(r.xy),rifeHalf(r.zw));
                if (col>=0) {
                    a+=mul(w,rifeRead(src+c));
                }
                if (col+1<iw) {
                    b+=mul(w,rifeRead(src+channels+c));
                }
            }
        }
    }
    int i=(p.y*width+p.x)*count+id.z;
    if (param) {
        a+=rifeRead(input0+i);
        b+=rifeRead(input0+i+count);
    }
    rifeWrite(dst+i,max(a,a*.2));
    rifeWrite(dst+i+count,max(b,b*.2));
}
[numthreads(8,8,1)]
void rifeConv(uint3 id:SV_DispatchThreadID) {
    if (any(id.xy>=uint2(width,height))) {
        return;
    }
    int2 p=int2(id.xy);
    int group=id.z, taps=9, side=3;
    int2 origin=p*stride-1, parity=0;
    if (stride<0) {
        // 四倍上采样将末层反卷积的四个子像素直接散到最终位置。
        int2 q=p;
        if (stride==-4) {
            group+=((p.y&1)*2+(p.x&1))*4;
            q=p>>1;
        }
        parity=q&1;
        origin=(q>>1)+parity-1;
        taps=16;
        side=2;
    }
    float4 result=weights[bias+group];
    [loop] for (int y=0;y<side;y++) {
        [loop] for (int x=0;x<side;x++) {
            int2 q=origin+int2(x,y);
            if (any(q<0) || any(q>=int2(iw,ih))) {
                continue;
            }
            int tap=y*3+x;
            if (stride<0) {
                int2 k=3-parity-2*int2(x,y);
                tap=k.y*4+k.x;
            }
            int src=input0+(q.y*iw+q.x)*channels;
            int start=kernel+(group*taps+tap)*channels*2;
            [loop] for (int c=0;c<channels;c++) {
                float4 v=rifeRead(src+c);
                uint4 u=asuint(weights[start+c*2]);
                uint4 r=asuint(weights[start+c*2+1]);
                result+=float4(dot(rifeHalf(u.xy),v),dot(rifeHalf(u.zw),v),
                               dot(rifeHalf(r.xy),v),dot(rifeHalf(r.zw),v));
            }
        }
    }
    int i=(p.y*width+p.x)*count+id.z;
    if (param) {
        result+=rifeRead(input0+i);
    }
    if (stride>0) {
        result=max(result,result*.2);
    }
    rifeWrite(dst+i,result);
}
[numthreads(8,8,1)]
void rifePack(uint3 id:SV_DispatchThreadID) {
    if (any(id.xy>=uint2(width,height))) {
        return;
    }
    float2 p=(float2(id.xy)+.5)*float2(iw,ih)/float2(width,height)-.5;
    int i=dst+(id.y*width+id.x)*channels, n=iw*ih;
    float4 flow=0, m=0;
    if (channels==7) {
        flow=rifeSample(input0,p,1,false);
        m=rifeSample(input1,p,3,false);
        float4 v=rifeSample(input1+1,p,3,false);
        float4 u=rifeSample(input1+2,p,3,false);
        rifeWrite(i+4,float4(m.yzw,v.x));
        rifeWrite(i+5,float4(v.yzw,u.x));
        rifeWrite(i+6,flow/scale);
    }
    float4 a=rifeSample(0,p+flow.xy,1,false);
    float4 b=rifeSample(n,p+flow.zw,1,false);
    float4 fa=rifeSample(n*2,p+flow.xy,1,false);
    float4 fb=rifeSample(n*3,p+flow.zw,1,false);
    rifeWrite(i,float4(a.rgb,b.r));
    rifeWrite(i+1,float4(b.gb,fa.xy));
    rifeWrite(i+2,float4(fa.zw,fb.xy));
    rifeWrite(i+3,float4(fb.zw,t,m.x));
}
[numthreads(8,8,1)]
void rifeUnpack(uint3 id:SV_DispatchThreadID) {
    if (any(id.xy>=uint2(width,height))) {
        return;
    }
    float2 p=(float2(id.xy)+.5)*float2(iw,ih)/float2(width,height)-.5;
    int i=id.y*width+id.x;
    float4 flow=rifeSample(dst,p,4,false)*scale;
    if (channels==7) {
        flow+=rifeRead(input0+i);
    }
    rifeWrite(input0+i,flow);
    rifeWrite(input1+i*3,rifeSample(dst+1,p,4,false));
    rifeWrite(input1+i*3+1,rifeSample(dst+2,p,4,false));
    rifeWrite(input1+i*3+2,float4(rifeSample(dst+3,p,4,false).x,0,0,0));
}
#ifndef OUTPUT_PIXEL
groupshared float rifeErrors[256];
[numthreads(16,16,1)]
void rifeDiff(uint3 id:SV_DispatchThreadID,uint i:SV_GroupIndex) {
    uint2 size=uint2(iw,ih);
    uint2 p=(id.xy*size+size/2u)/16u;
    float2 uv=(p+.5)/size;
    float3 a=f16tof32(f32tof16(first.SampleLevel(bilinear,uv,0).rgb));
    float3 b=f16tof32(f32tof16(second.SampleLevel(bilinear,uv,0).rgb));
    float3 d=abs(a-b);
    rifeErrors[i]=(d.x+d.y+d.z)/3;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint stepSize=128;stepSize>0;stepSize>>=1) {
        if (i<stepSize) {
            rifeErrors[i]+=rifeErrors[i+stepSize];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (i==0) {
        mem[0]=asfloat(uint(saturate(rifeErrors[0]/256)*1000000));
    }
}
#endif
float4 rifeGenerate(float4 pos:SV_POSITION,float2 uv:TEXCOORD):SV_Target {
    // 手动保护区使用输出分辨率的原帧像素，避免光流扭曲 HUD。
    int2 here=int2(pos.xy);
    if (offset && protection[here]>0) {
        return float4(lerp(first[here].rgb,second[here].rgb,t),1);
    }
    float2 size=float2(iw,ih);
    float2 p=uv*size-.5;
    float4 flow=rifeSample(input0,p,1,true);
    float mask=rifeSample(input1,p,3,true).x;
    float3 a=first.SampleLevel(bilinear,uv+flow.xy/size,0).rgb;
    float3 b=second.SampleLevel(bilinear,uv+flow.zw/size,0).rgb;
    float alpha=1/(1+exp(-clamp(mask,-20,20)));
    return float4(saturate(a*alpha+b*(1-alpha)),1);
}
#endif

int indexAt(int base,int2 p,int c) {
    p=clamp(p,0,int2(iw,ih)-1);
    return base+(c*ih+p.y)*iw+p.x;
}
float readAt(int base,float2 p,int c) {
    int2 q=int2(floor(p));
    float2 f=frac(p);
    return lerp(lerp(mem[indexAt(base,q,c)],mem[indexAt(base,q+int2(1,0),c)],f.x),
                lerp(mem[indexAt(base,q+int2(0,1),c)],mem[indexAt(base,q+1,c)],f.x),f.y);
}
float luma(int2 p) {
    int a=indexAt(input0,p,0), n=iw*ih;
    return 0.114*mem[a]+0.587*mem[a+n]+0.299*mem[a+2*n];
}

// 模型只看压进 sRGB 范围的副本，插帧仍读线性 scRGB，保留高光和负分量。
float3 analysisView(float3 rgb) {
    float3 x=max(rgb-.5,0)*2;
    float3 v=saturate(min(rgb,.5)+.5*x*(1+x/361)/(1+x));
    return lerp(12.92*v,1.055*pow(v,1.0/2.4)-.055,step(.0031308,v));
}
// 每次采样同时提供三个输入通道。保留原来的 8×8 滤波器，补齐后的图像边界仍截断采样范围。
float3 downsample(Texture2D<float4> frame,int2 p) {
    float3 sum=0;
    float total=0;
    [loop] for (int dy=-2;dy<6;++dy) {
        int y=4*p.y+dy;
        if (y<0 || y>=ih) continue;
        float wy=1-abs((dy-1.5)/4);
        [unroll] for (int dx=-2;dx<6;++dx) {
            int x=4*p.x+dx;
            if (x<0 || x>=iw) continue;
            float weight=wy*(1-abs((dx-1.5)/4));
            float2 uv=min(float2(x,y)+0.5,float2(sx,sy)-0.5)/float2(sx,sy);
            float3 color=frame.SampleLevel(bilinear,uv,0).bgr;
            if (bias!=0) {
                color=analysisView(color);
            }
            sum+=weight*color;
            total+=weight;
        }
    }
    return sum/total;
}
float grayAt(Texture2D<float4> frame,float2 uv) {
    return dot(frame.SampleLevel(bilinear,uv,0).rgb,float3(.299,.587,.114));
}
// 在四分之一网格上先投票找整数位移，再用局部梯度修正亚像素。
// TODO: 补齐上游的多尺度候选和传播，用大幅平移及弱纹理片段逐层核对位移图。
void correctMotion(int2 p) {
    int n=width*height, i=p.y*width+p.x;
    float2 size=float2(sx,sy), uv=(p+.5)*4/size;
    float2 a=float2(mem[input0+i],mem[input0+n+i]);
    float2 b=float2(mem[input0+2*n+i],mem[input0+3*n+i]);
    float2 delta=b-a;
    if ((param&1) && dot(delta,delta)>4) {
        float2 candidate=round(delta);
        int votes=0;
        [loop] for (int j=0;j<9;j++) {
            int2 q=clamp(p+int2(j%3,j/3)-1,0,int2(width,height)-1);
            int k=input0+q.y*width+q.x;
            float2 d=float2(mem[k+2*n]-mem[k],mem[k+3*n]-mem[k+n]);
            votes+=int(all(abs(d-candidate)<.75));
        }
        if (votes>=6) {
            float original=0, corrected=0;
            [loop] for(int j=0;j<9;j++) {
                float2 q=uv+(int2(j%3,j/3)-1)/size;
                original+=abs(grayAt(first,q+a/size)-grayAt(second,q+b/size));
                corrected+=abs(grayAt(first,q-.5*candidate/size)-grayAt(second,q+.5*candidate/size));
            }
            if (corrected+.01<original) {a=-.5*candidate;b=.5*candidate;}
        }
    }
    if (param&2) {
        float xx=.001, xy=0, yy=.001, rr=0;
        float2 rhs=0;
        [loop] for(int j=0;j<25;j++) {
            float2 q=uv+(int2(j%5,j/5)-2)/size;
            float2 qa=q+a/size, qb=q+b/size;
            float2 dx=float2(1/sx,0), dy=float2(0,1/sy);
            float2 g=.5*float2(grayAt(second,qb+dx)-grayAt(second,qb-dx),
                                grayAt(second,qb+dy)-grayAt(second,qb-dy));
            float r=grayAt(second,qb)-grayAt(first,qa);
            xx+=g.x*g.x; xy+=g.x*g.y; yy+=g.y*g.y; rhs+=r*g; rr+=r*r;
        }
        float2 shift=-float2(yy*rhs.x-xy*rhs.y,xx*rhs.y-xy*rhs.x)/max(xx*yy-xy*xy,1e-8);
        if(all(abs(shift)<=1)) {
            shift*=.5*saturate((-dot(shift,rhs)/(rr+1e-6)-.1)/.4);
            a-=shift; b+=shift;
        }
    }
    mem[dst+i]=a.x; mem[dst+n+i]=a.y;
    mem[dst+2*n+i]=b.x; mem[dst+3*n+i]=b.y;
}
[numthreads(8,8,1)]
void inputPlanes(uint3 id : SV_DispatchThreadID) {
    if (id.x>=uint(width) || id.y>=uint(height)) return;
    [branch] if (op==22) {correctMotion(id.xy);return;}
    float3 color;
    [branch] if (op==23) {
        float2 uv=min(float2(id.xy)+0.5,float2(sx,sy)-0.5)/float2(sx,sy);
        if (param==0) {
            color=first.SampleLevel(bilinear,uv,0).bgr;
        } else {
            color=second.SampleLevel(bilinear,uv,0).bgr;
        }
        if (bias!=0) {
            color=analysisView(color);
        }
    } else if (param==0) {
        color=downsample(first,id.xy);
    } else {
        color=downsample(second,id.xy);
    }
    int i=dst+id.y*width+id.x, n=width*height;
    mem[i]=color.x;
    mem[i+n]=color.y;
    mem[i+2*n]=color.z;
}

// 四个相邻像素共享权重，四个输出通道共用每一行输入。
float pixelAt(int row, int x) {
    if (x>=0 && x<iw) {
        return mem[row+x];
    }
    return 0;
}
void convolveRow(uint3 id, int stepSize, int rows) {
    int x=id.x*4,y=id.y*rows,c=id.z*4;
    if (x>=width || y>=height) {
        return;
    }
    int2 p=int2(x,y)*stepSize-1;
    float4 sum[8];
    [unroll] for (int outPlane=0;outPlane<4;++outPlane) {
        sum[outPlane]=scalarWeight(bias+min(c+outPlane,count-1));
        sum[outPlane+4]=sum[outPlane];
    }
    int start=kernel+id.z*channels*9;
    // 拼接输入可能包含全零的初始隐藏状态。跳过这些通道，仍按原来的跨度访问权重和输入。
    [loop] for (int ci=0;ci<channels-param;++ci) {
        int i=ci;
        if (ci>=offset) {
            i+=param;
        }
        // Lite 步长 2 时两行输出共用中间一行输入，原来的两组 3 行合为 5 行。
        [unroll] for (int j=0;j<2*rows+1;++j) {
            int sy0=p.y+j;
            if (sy0<0 || sy0>=ih) {
                continue;
            }
            int row=input0+(i*ih+sy0)*iw;
            float4 a,b,d;
            if (stepSize==1) {
                a=float4(pixelAt(row,p.x),pixelAt(row,p.x+1),pixelAt(row,p.x+2),pixelAt(row,p.x+3));
                b=float4(a.yzw,pixelAt(row,p.x+4));
                d=float4(b.yzw,pixelAt(row,p.x+5));
            } else {
                a=float4(pixelAt(row,p.x),pixelAt(row,p.x+2),pixelAt(row,p.x+4),pixelAt(row,p.x+6));
                b=float4(pixelAt(row,p.x+1),pixelAt(row,p.x+3),pixelAt(row,p.x+5),pixelAt(row,p.x+7));
                d=float4(a.yzw,pixelAt(row,p.x+8));
            }
            [unroll] for (int r=0;r<rows;++r) {
                int localY=j-2*r;
                if (localY>=0 && localY<3) {
                    int tap=start+i*9+localY*3;
                    float4 ka=weights[tap],kb=weights[tap+1],kd=weights[tap+2];
                    [unroll] for (int k=0;k<4;++k) {
                        sum[r*4+k]+=a*ka[k];
                        sum[r*4+k]+=b*kb[k];
                        sum[r*4+k]+=d*kd[k];
                    }
                }
            }
        }
    }
    [unroll] for (int slot=0;slot<4*rows;++slot) {
        int plane=slot%4;
        if (c+plane>=count) {
            continue;
        }
        float4 v=sum[slot];
        if (slope>=0) {
            float gain=scalarWeight(slope+c+plane);
            [unroll] for (int lane=0;lane<4;lane++) {
                if (v[lane]<0) {
                    v[lane]*=gain;
                }
            }
        }
        int base=dst+((c+plane)*height+y+slot/4)*width+x;
        [unroll] for (int l=0;l<4;++l) {
            if (x+l<width) {
                mem[base+l]=v[l];
            }
        }
    }
}

[numthreads(8,8,1)]
void convolution(uint3 id : SV_DispatchThreadID) {
    convolveRow(id,stride,1);
}

#ifndef CHI_SPIRV
[numthreads(8,8,1)]
void convolutionLitePair(uint3 id : SV_DispatchThreadID) {
    convolveRow(id,2,2);
}
#endif

// 建图时已确认步长为 1，编译器可删除循环内的跨像素采样分支。
[numthreads(8,4,1)]
void convolutionUnit(uint3 id : SV_DispatchThreadID) {
    convolveRow(id,1,1);
}

#ifndef CHI_SPIRV
#ifndef OUTPUT_PIXEL
// 建图保证每组覆盖完整的 16×4×32 块，所有线程经过同一组屏障。
// 一次暂存两个输入通道，含边缘的一圈零填充。每线程沿纵向累加四行，
// 相邻线程读连续的列，八组输出通道共用输入，十六列共用权重。
groupshared float r3Patch[2*6*18];
groupshared float4 r3Taps[8*18];
// 宽块让同一组权重覆盖 128 个像素。边缘空列和尾通道继续参与装载与屏障，
// 写回前再裁掉，保证 24、48、56 通道的卷积和非整块宽度也能复用。
// 两个入口分别编译，旧核仍只分配两通道的共享内存。
groupshared float r3WidePatch[2*6*34];
groupshared float r3QuadPatch[4*6*34];
groupshared float4 r3QuadTaps[8*36];
void r3Block(uint3 group, uint3 lane, uint tid, const int batch) {
    int x=group.x*32, y=group.y*4;
    int c=group.z*32+lane.y*4;
    int plane=width*height;
    float4 initial=0;
    if (c<count) {
        [unroll] for (int m=0;m<4;++m) {
            initial[m]=scalarWeight(bias+c+m);
        }
    }
    float4 s0=initial, s1=initial, s2=initial, s3=initial;
    [loop] for (int i=0;i<channels;i+=batch) {
        [unroll] for (int j=0;j<batch;++j) {
            int index=tid+256*j;
            if (index<204*batch) {
                int px=x+index%34-1, py=y+(index/34)%6-1;
                float pixel=0;
                if (px>=0 && px<width && py>=0 && py<height) {
                    pixel=mem[input0+(i+index/204)*plane+py*width+px];
                }
                if (batch==4) {
                    r3QuadPatch[index]=pixel;
                } else {
                    r3WidePatch[index]=pixel;
                }
            }
        }
        [unroll] for (int t=tid;t<72*batch;t+=256) {
            int bank=group.z*8+t/(9*batch);
            float4 tap=0;
            if (bank*4<count) {
                tap=weights[kernel+(bank*channels+i)*9+t%(9*batch)];
            }
            if (batch==4) {
                r3QuadTaps[t]=tap;
            } else {
                r3Taps[t]=tap;
            }
        }
        GroupMemoryBarrierWithGroupSync();
        [unroll] for (int k=0;k<9*batch;++k) {
            int src=lane.x+(k/9)*204+((k/3)%3)*34+k%3;
            if (batch==4) {
                float4 tap=r3QuadTaps[lane.y*36+k];
                s0+=r3QuadPatch[src]*tap;
                s1+=r3QuadPatch[src+34]*tap;
                s2+=r3QuadPatch[src+68]*tap;
                s3+=r3QuadPatch[src+102]*tap;
            } else {
                float4 tap=r3Taps[lane.y*18+k];
                s0+=r3WidePatch[src]*tap;
                s1+=r3WidePatch[src+34]*tap;
                s2+=r3WidePatch[src+68]*tap;
                s3+=r3WidePatch[src+102]*tap;
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (x+int(lane.x)>=width || c>=count) {
        return;
    }
    [unroll] for (int n=0;n<4;++n) {
        float4 value4=float4(s0[n],s1[n],s2[n],s3[n]);
        float gain=scalarWeight(slope+c+n);
        int addr=dst+(c+n)*plane+y*width+x+lane.x;
        [unroll] for (int r=0;r<4;++r) {
            if (value4[r]<0) {
                value4[r]*=gain;
            }
            mem[addr+r*width]=value4[r];
        }
    }
}

[numthreads(32,8,1)]
void convolutionR3Wide(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID, uint tid : SV_GroupIndex) {
    r3Block(group,lane,tid,2);
}
[numthreads(32,8,1)]
void convolutionR3Quad(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID, uint tid : SV_GroupIndex) {
    r3Block(group,lane,tid,4);
}
[numthreads(16,8,1)]
void convolutionR3Tile(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID, uint tid : SV_GroupIndex) {
    int x=group.x*16, y=group.y*4;
    int c=group.z*32+lane.y*4;
    int plane=width*height;
    float4 initial;
    [unroll] for (int m=0;m<4;++m) {
        initial[m]=scalarWeight(bias+c+m);
    }
    float4 s0=initial, s1=initial, s2=initial, s3=initial;
    [loop] for (int i=0;i<channels;i+=2) {
        [unroll] for (int j=0;j<2;++j) {
            int index=tid+128*j;
            if (index<216) {
                int px=x+index%18-1, py=y+(index/18)%6-1;
                float pixel=0;
                if (px>=0 && px<width && py>=0 && py<height) {
                    pixel=mem[input0+(i+index/108)*plane+py*width+px];
                }
                r3Patch[index]=pixel;
            }
            if (index<144) {
                int bank=group.z*8+index/18;
                r3Taps[index]=weights[kernel+(bank*channels+i)*9+index%18];
            }
        }
        GroupMemoryBarrierWithGroupSync();
        [unroll] for (int k=0;k<18;++k) {
            int src=lane.x+(k/9)*108+((k/3)%3)*18+k%3;
            float4 tap=r3Taps[lane.y*18+k];
            s0+=r3Patch[src]*tap;
            s1+=r3Patch[src+18]*tap;
            s2+=r3Patch[src+36]*tap;
            s3+=r3Patch[src+54]*tap;
        }
        GroupMemoryBarrierWithGroupSync();
    }
    [unroll] for (int n=0;n<4;++n) {
        float4 value4=float4(s0[n],s1[n],s2[n],s3[n]);
        float gain=scalarWeight(slope+c+n);
        int addr=dst+(c+n)*plane+y*width+x+lane.x;
        [unroll] for (int r=0;r<4;++r) {
            if (value4[r]<0) {
                value4[r]*=gain;
            }
            mem[addr+r*width]=value4[r];
        }
    }
}
#endif

// R3 普通模式候选。建图限定步长 1、输入输出同尺寸、宽为 4 的倍数、高为偶数。
// 两行输出共用中间两行输入，仍按输入通道、核行、核列的顺序累加。
[numthreads(8,4,1)]
void convolutionR3Unit(uint3 id : SV_DispatchThreadID) {
    int x=id.x*4, y=id.y*2, c=id.z*4;
    if (x>=width || y>=height) {
        return;
    }
    int start=kernel+id.z*channels*9;
    int plane=width*height, pos=y*width+x;
    float4 sum[8];
    [unroll] for (int ch=0;ch<4;++ch) {
        sum[ch]=scalarWeight(bias+min(c+ch,count-1));
        sum[ch+4]=sum[ch];
    }
    [loop] for (int ci=0;ci<channels-param;++ci) {
        int i=ci;
        if (ci>=offset) {
            i+=param;
        }
        int base=input0+i*plane+pos;
        [unroll] for (int j=0;j<4;++j) {
            int rowY=y+j-1;
            if (rowY<0 || rowY>=height) {
                continue;
            }
            int row=base+(j-1)*width;
            float4 b=float4(mem[row],mem[row+1],mem[row+2],mem[row+3]);
            float4 a=float4(0,b.xyz), d=float4(b.yzw,0);
            if (x>0) {
                a.x=mem[row-1];
            }
            if (x+4<width) {
                d.w=mem[row+4];
            }
            [unroll] for (int r=0;r<2;++r) {
                int localY=j-r;
                if (localY>=0 && localY<3) {
                    int tap=start+i*9+localY*3;
                    float4 ka=weights[tap], kb=weights[tap+1], kd=weights[tap+2];
                    [unroll] for (int k=0;k<4;++k) {
                        sum[r*4+k]+=a*ka[k];
                        sum[r*4+k]+=b*kb[k];
                        sum[r*4+k]+=d*kd[k];
                    }
                }
            }
        }
    }
    [unroll] for (int slot=0;slot<8;++slot) {
        int channel=c+slot%4;
        if (channel>=count) {
            continue;
        }
        float4 v=sum[slot];
        if (slope>=0) {
            float gain=scalarWeight(slope+channel);
            [unroll] for (int lane=0;lane<4;++lane) {
                if (v[lane]<0) {
                    v[lane]*=gain;
                }
            }
        }
        int addr=dst+channel*plane+pos+(slot>>2)*width;
        [unroll] for (int l=0;l<4;++l) {
            mem[addr+l]=v[l];
        }
    }
}
#endif

#ifndef OUTPUT_PIXEL
// 参考 FlyHigh 0ced994 的 gmatch.wgsl，每组 16 个查询共享 32 个键。
// 每行占 17 个 float4，避免线程同时读取不同行时发生存储体冲突。
groupshared float4 queries[16*17], keys[32*17];
groupshared float inverseNorm[32];
groupshared float2 cellXY[32];

float4 feature4(uint start,uint n,uint cell,uint block) {
    uint i=start+cell+4*block*n;
    return float4(mem[i],mem[i+n],mem[i+2*n],mem[i+3*n]);
}
[numthreads(256,1,1)]
void matchCells(uint3 group : SV_GroupID,uint tid : SV_GroupIndex) {
    uint n=width*height, dir=group.y, row=tid/16, lane=tid%16;
    uint pos=group.x*16+row, a=input0, b=input1;
    if (dir!=0) {
        a=input1;
        b=input0;
    }
    float4 q=0;
    if (pos<n) q=feature4(a,n,pos,lane);
    queries[row*17+lane]=q;
    GroupMemoryBarrierWithGroupSync();
    float norm=0, peak=-1e30, sum=0;
    float2 center=0;
    [unroll] for (uint j=0;j<16;j++) {
        float4 v=queries[row*17+j];
        norm+=dot(v,v);
    }
    float gain=exp(scalarWeight(kernel))/max(sqrt(norm),1e-12);
    [loop] for (uint tile=0;tile<n;tile+=32) {
        uint size=min(32u,n-tile);
        GroupMemoryBarrierWithGroupSync();
        [unroll] for (uint i=0;i<2;i++) {
            uint k=tid%32, block=tid/32+8*i;
            float4 v=0;
            if (k<size) v=feature4(b,n,tile+k,block);
            keys[k*17+block]=v;
        }
        GroupMemoryBarrierWithGroupSync();
        if (tid<32) {
            float length2=0;
            [unroll] for (uint u=0;u<16;u++) {
                float4 v=keys[tid*17+u];
                length2+=dot(v,v);
            }
            inverseNorm[tid]=1/max(sqrt(length2),1e-12);
            cellXY[tid]=float2((tile+tid)%uint(width),(tile+tid)/uint(width));
        }
        GroupMemoryBarrierWithGroupSync();
        // 先独立计算点积，再按键的顺序合并。
        float2 dots=0;
        [unroll] for (uint c=0;c<16;c++) {
            float4 v=queries[row*17+c];
            dots+=float2(dot(v,keys[lane*17+c]),dot(v,keys[(lane+16)*17+c]));
        }
        [unroll] for (uint part=0;part<2;part++) {
            uint k=lane+part*16;
            if (k<size) {
                float score=dots[part]*gain*inverseNorm[k];
                float top=max(score,peak);
                float r=exp(peak-top), w=exp(score-top);
                center=center*r+cellXY[k]*w;
                sum=sum*r+w;
                peak=top;
            }
        }
    }
    // 复用键的共享存储区，暂存每个查询的 16 份局部 softmax 结果。
    GroupMemoryBarrierWithGroupSync();
    keys[tid]=float4(peak,sum,center);
    GroupMemoryBarrierWithGroupSync();
    if (lane!=0 || pos>=n) return;
    float best=-1e30;
    [unroll] for (uint l=0;l<16;l++) best=max(best,keys[row*16+l].x);
    float3 total=0;
    [unroll] for (uint p=0;p<16;p++) {
        float4 state=keys[row*16+p];
        total+=state.yzw*exp(state.x-best);
    }
    float2 flow=total.yz/total.x-float2(pos%uint(width),pos/uint(width));
    mem[dst+2*dir*n+pos]=flow.x;
    mem[dst+(2*dir+1)*n+pos]=flow.y;
    mem[dst+(4+dir)*n+pos]=1/total.x;
}
#endif

[numthreads(8,8,1)]
void evaluate(uint3 id : SV_DispatchThreadID) {
    int x=id.x,y=id.y,c=id.z;
    if (x>=width || y>=height) return;
    int2 p=int2(x,y);
    int n=width*height, i=y*width+x, j=c*n+i;
    float v=0;
    switch(op) {
    case 2: v=readAt(input0,(p+0.5)*0.5-0.5,c); break;
    // R3 Plus 的光流换算放在插值或残差相加之后，直接写入下一层需要的像素单位。
    case 24: {
        precise float flow = readAt(input0, (p + 0.5) * 0.5 - 0.5, c);
        v = flow * 2.0;
        break;
    }
    case 25: {
        precise float flow = mem[input0 + j] + mem[input1 + j];
        v = flow * 2.0;
        break;
    }
    case 3: v=readAt(input0,p*2+0.5,c); break;
    case 4: v=mem[input0+j]+mem[input1+j]; break;
    case 5: v=mem[input0+j]*scale; break;
    case 6: v=luma(p); break;
    case 7: {
        int span=2*param+1;
        int2 delta=int2(c%span,c/span)-param;
        [unroll] for (int k=0;k<9;++k) {
            int2 q=p+int2(k%3,k/3)-1;
            if (all(q>=0) && q.x<width && q.y<height)
                v+=abs(mem[indexAt(input0,q,0)]-mem[indexAt(input1,q+delta,0)]);
        }
        v/=9;
        break;
    }
    case 8: v=readAt(input0,p+float2(mem[input1+i],mem[input1+n+i]),c); break;
    case 9: {
        float phase=t;
        if (param!=0) {
            phase=1-t;
        }
        v=mem[input0+j]*2*phase;
        break;
    }
    case 10: {
        v=value;
        if (param!=0) {
            v=t;
        }
        break;
    }
    case 11: {
        float scores[9], top=-1e30, denom=0;
        int2 q=p/2;
        [unroll] for (int k=0;k<9;++k) {
            scores[k]=mem[indexAt(input0,q,4*k+2*(y%2)+x%2)];
            top=max(top,scores[k]);
        }
        [unroll] for (int l=0;l<9;++l) {
            float w=exp(scores[l]-top);
            int2 r=q+int2(l%3,l/3)-1;
            denom+=w;
            if (all(r>=0) && r.x<iw && r.y<ih) v+=w*mem[indexAt(input1,r,c)];
        }
        v/=denom;
        break;
    }
    case 12: {
        v=scalarWeight(param+c);
        [unroll] for (int k=0;k<64;++k)
            v+=scalarWeight(slope+c*64+k)*max(0,scalarWeight(kernel+k)*t+scalarWeight(bias+k));
        break;
    }
    case 13: v=mem[input0+j]*(1+mem[input1+c])+mem[input1+c+channels]; break;
    case 14: {
        float3 z=float3(mem[input0+i],mem[input0+n+i],mem[input0+2*n+i]);
        float3 e=exp(z-max(z.x,max(z.y,z.z)));
        v=(e[c]+0.5*e.z)/(e.x+e.y+e.z);
        break;
    }
    case 15: v=mem[input0+j]*mem[input1+i]; break;
    case 16: v=abs(luma(p+int2(1,0))-luma(p))+abs(luma(p+int2(0,1))-luma(p)); break;
    case 17: v=2/(1+exp(-mem[input0+j]))-1; break;
    case 18: {
        // FH_Contrail 在八分之一分辨率的网格上，将 A 帧追溯至上一对帧。
        float2 fa=float2(mem[input0+i],mem[input0+n+i]);
        float2 fb=float2(mem[input0+2*n+i],mem[input0+3*n+i]);
        float2 d=fb-fa, prior=d;
        if(previousPair>0.5) {
            float2 a=p+fa/8, q=a;
            [unroll] for(int k=0;k<3;k++)
                q=a-float2(readAt(input1,q,2),readAt(input1,q,3))/8;
            prior=float2(readAt(input1,q,2)-readAt(input1,q,0),readAt(input1,q,3)-readAt(input1,q,1));
        }
        float2 acc=d-prior;
        float den=dot(d,d);
        float bend=0;
        if (den>value) {
            bend=dot(acc,d)/max(den,0.001);
        }
        if (!param) {
            v=clamp(bend,-1000,1000);
        } else if (c<8) {
            float2 motion=acc;
            if (c<2) {
                motion=fa;
            } else if (c<4) {
                motion=fb;
            } else if (c<6) {
                motion=prior;
            }
            v=clamp(motion[c%2]*scale/16,-4,4);
        } else if (c==8) {
            v=clamp(bend,-20,20)/4;
        } else if (c==9) {
            v=float(den>value);
        } else if (c==10) {
            v=log(1+length(d)*scale);
        } else {
            v=log(1+length(prior)*scale);
        }
        break;
    }
    case 19: {
        float sum=0;
        [unroll] for(int k=0;k<9;k++) sum+=mem[indexAt(input0,p+int2(k%3,k/3)-1,0)];
        float phase=t;
        if (param==1) {
            phase=0.5;
        }
        v=clamp(phase+clamp((phase*phase-phase)*sum/18,-0.3,0.3),0.02,0.98);
        break;
    }
    case 20: {
        [loop] for(int dx=-param;dx<=param;dx++) {
            int j0=indexAt(input0,p+int2(dx,0),0);
            float3 z=float3(mem[j0],mem[j0+n],mem[j0+2*n]);
            float3 e=exp(z-max(z.x,max(z.y,z.z)));
            v+=(e.x-e.y)/(e.x+e.y+e.z);
        }
        v/=2*param+1;
        break;
    }
    case 21: {
        [loop] for(int dy=-param;dy<=param;dy++)v+=mem[indexAt(input0,p+int2(0,dy),0)];
        v=saturate(0.5+v/((2*param+1)*0.2));
        break;
    }
    }
    mem[dst+j]=v;
}

float mapAt(int base,float2 p,int c) {
    p=clamp(p,0,float2(iw-1,ih-1));
    int2 q=int2(p), r=min(q+1,int2(iw-1,ih-1));
    float2 f=frac(p);
    int k=base+c*iw*ih;
    return lerp(lerp(maps[k+q.y*iw+q.x],maps[k+q.y*iw+r.x],f.x),
                lerp(maps[k+r.y*iw+q.x],maps[k+r.y*iw+r.x],f.x),f.y);
}
// FluxScale 的 StaticHud 使用 FlyHigh 的四帧全分辨率检测。
// 持续帧数、观察到的移动次数和分块锁定状态单独存储，避免与模型内存混用。
#ifdef CHI_SPIRV
[[vk::binding(8)]]
#endif
RWStructuredBuffer<uint> hudState : register(u1);
StructuredBuffer<uint> ages : register(t5);
int2 pixel(int2 p) { return clamp(p,0,int2(width,height)-1); }
#ifndef OUTPUT_PIXEL
groupshared uint strong;
float maxChannel(float3 x) { return max(x.x,max(x.y,x.z)); }
bool changed(int2 p) {
    return maxChannel(abs(first[p].rgb-second[p].rgb)) >= 4.0/255;
}
bool hasDetail(int2 p) {
    float3 a=first[p].rgb, b=second[p].rgb;
    [unroll] for(int i=0;i<9;++i) {
        int2 q=pixel(p+int2(i%3,i/3)-1);
        if(maxChannel(max(abs(first[q].rgb-a),abs(second[q].rgb-b)))>=0.03)return true;
    }
    return false;
}
bool movingAround(int2 p) {
    // 保留单层循环。FXC /O3 可能将嵌套循环展开后的提前返回折叠为恒假，漏掉全部运动采样。
    uint moved=0;
    [loop] for(uint k=0;k<40 && moved==0;++k) {
        uint i=k%8;
        if(i>=4)++i;
        int radius=1;
        if (k>=8) {
            radius=2<<(k/8);
        }
        int2 delta=int2(i%3,i/3)-1;
        moved=uint(changed(pixel(p+delta*radius)));
    }
    return moved!=0;
}
[numthreads(8,8,1)]
void detectHud(uint3 tid:SV_DispatchThreadID,uint3 group:SV_GroupID,uint li:SV_GroupIndex) {
    if(li==0)strong=0;
    GroupMemoryBarrierWithGroupSync();
    int2 p=tid.xy;
    if(p.x<width && p.y<height){
        uint i=p.y*width+p.x, value=0;
        if(!changed(p) && hasDetail(p)) {
            uint last=hudState[i];
            uint age=min(255u,(last&255u)+1u);
            uint seen=min(2u,((last>>8)&3u)+uint(movingAround(p)));
            value=age|(seen<<8);
            if(seen==2)InterlockedAdd(strong,1);
        }
        hudState[i]=value;
    }
    GroupMemoryBarrierWithGroupSync();
    if(li==0){
        uint j=width*height+group.y*((width+7)/8)+group.x;
        int old=hudState[j];
        int change=-2;
        if (strong>=12) {
            change=1;
        }
        hudState[j]=clamp(old+change,0,7);
    }
}
groupshared uint nearLock;
[numthreads(8,8,1)]
void lockHud(uint3 tid:SV_DispatchThreadID,uint3 group:SV_GroupID,uint li:SV_GroupIndex) {
    if(li==0)nearLock=0;
    GroupMemoryBarrierWithGroupSync();
    int2 tile=int2(group.xy)+int2(li%7,li/7)-3;
    int2 size=(int2(width,height)+7)/8;
    if(li<49 && all(tile>=0) && all(tile<size)){
        if(hudState[width*height+tile.y*size.x+tile.x]>=4)InterlockedOr(nearLock,1);
    }
    GroupMemoryBarrierWithGroupSync();
    if(tid.x<uint(width) && tid.y<uint(height) && nearLock!=0) {
        uint i=tid.y*width+tid.x;
        if(hudState[i]&255u)hudState[i]|=1024u;
    }
}
#ifndef CHI_SPIRV
// 草案 FSFG。原有像素和分块锁之后依次放变化、细节、三位年龄及两位运动证据。
uint hudPlanes() {
    return width * height + ((uint(width) + 7u) >> 3) * ((uint(height) + 7u) >> 3);
}
groupshared uint changeRow[8], detailRow[8];
[numthreads(32, 8, 1)]
void fsfgChanges(uint3 tid : SV_DispatchThreadID, uint3 lid : SV_GroupThreadID) {
    uint y = lid.y;
    if (lid.x == 0) {
        changeRow[y] = 0;
        detailRow[y] = 0;
    }
    GroupMemoryBarrierWithGroupSync();
    if (tid.x < uint(width) && tid.y < uint(height)) {
        uint bit = 1u << lid.x;
        if (changed(tid.xy)) {
            InterlockedOr(changeRow[y], bit);
        } else if (hasDetail(tid.xy)) {
            InterlockedOr(detailRow[y], bit);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (lid.x == 0 && tid.y < uint(height)) {
        uint w = (uint(width) + 31u) >> 5;
        uint i = hudPlanes() + tid.y * w + tid.x / 32;
        hudState[i] = changeRow[y];
        hudState[i + w * height] = detailRow[y];
    }
}
// 在左右边界重复同一像素，最后一字不满 32 位时也必须延拓。
uint fsfgWord(int x, int y) {
    int n = (uint(width) + 31u) >> 5;
    uint i = hudPlanes() + clamp(y, 0, height - 1) * n;
    if (x < 0) {
        return 0u - (hudState[i] & 1u);
    }
    uint v = hudState[i + min(x, n - 1)];
    if (x < n - 1) {
        return v;
    }
    uint end = (width - 1) & 31;
    uint edge = 0u - ((v >> end) & 1u);
    if (x >= n) {
        return edge;
    }
    return v | (edge << end);
}
uint fsfgAround(int x, int y, uint r) {
    uint m = fsfgWord(x, y);
    uint a = fsfgWord(x - 1, y);
    uint b = fsfgWord(x + 1, y);
    if (r == 32) {
        return a | m | b;
    }
    return m | (m << r) | (a >> (32 - r)) | (m >> r) | (b << (32 - r));
}
groupshared uint standing[32];
[numthreads(8, 8, 1)]
void fsfgAges(uint3 tid : SV_DispatchThreadID, uint3 group : SV_GroupID, uint li : SV_GroupIndex) {
    if (li < 32) {
        standing[li] = 0;
    }
    GroupMemoryBarrierWithGroupSync();
    int x = tid.x, y = tid.y, w = (uint(width) + 31u) >> 5;
    if (x < w && y < height) {
        uint n = w * height;
        uint i = hudPlanes() + y * w + x;
        uint live = hudState[i + n];
        uint moved = 0;
        [loop]
        for (int j = 0; j < 5; ++j) {
            int r = 1;
            if (j > 0) {
                r = 2 << j;
            }
            moved |= fsfgAround(x, y, r) | fsfgAround(x, y - r, r) | fsfgAround(x, y + r, r);
        }
        // 三位并行加一，计到四次后饱和。变化或失去细节时清零。
        uint a = hudState[i + 2 * n], b = hudState[i + 3 * n], c = hudState[i + 4 * n];
        hudState[i + 2 * n] = ~a & ~c & live;
        hudState[i + 3 * n] = (a ^ b) & live;
        hudState[i + 4 * n] = (c | (a & b)) & live;
        uint one = hudState[i + 5 * n];
        uint two = (hudState[i + 6 * n] | (one & moved)) & live;
        hudState[i + 5 * n] = (one ^ moved) & ~two & live;
        hudState[i + 6 * n] = two;
        for (uint k = 0; k < 4; ++k) {
            InterlockedAdd(standing[(li % 8) * 4 + k], countbits((two >> (8 * k)) & 255u));
        }
    }
    GroupMemoryBarrierWithGroupSync();
    uint tx = group.x * 32 + li, tw = (uint(width) + 7u) >> 3;
    if (li < 32 && tx < tw) {
        uint j = width * height + group.y * tw + tx;
        int delta = -2;
        if (standing[li] >= 12) {
            delta = 1;
        }
        hudState[j] = clamp(int(hudState[j]) + delta, 0, 7);
    }
}
// 还原 protect 所需的格式，像素着色器不读取临时位平面。
[numthreads(8, 8, 1)]
void fsfgLock(uint3 tid : SV_DispatchThreadID, uint3 group : SV_GroupID, uint li : SV_GroupIndex) {
    if (li == 0) {
        nearLock = 0;
    }
    GroupMemoryBarrierWithGroupSync();
    int2 tile = int2(group.xy) + int2(li % 7, li / 7) - 3;
    int2 size = (uint2(width, height) + 7u) >> 3;
    if (li < 49 && all(tile >= 0) && all(tile < size)) {
        if (hudState[width * height + tile.y * size.x + tile.x] >= 4) {
            InterlockedOr(nearLock, 1);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (tid.x < uint(width) && tid.y < uint(height)) {
        uint w = (uint(width) + 31u) >> 5, n = w * height;
        uint i = hudPlanes() + tid.y * w + tid.x / 32, bit = tid.x % 32;
        uint v = 0;
        for (uint k = 0; k < 3; ++k) {
            v |= ((hudState[i + (k + 2) * n] >> bit) & 1u) << k;
        }
        if (v && nearLock) {
            v |= 1024u;
        }
        v |= ((hudState[i + 5 * n] >> bit) & 1u) << 8;
        v |= ((hudState[i + 6 * n] >> bit) & 1u) << 9;
        hudState[tid.y * width + tid.x] = v;
    }
}
#endif
#endif
// 绑定输出常量缓冲区后，op 存放渲染选项。
float protect(int2 p) {
    if(offset && protection[p]>0)return 1;
    if(op&1){
        uint v=ages[p.y*width+p.x];
        if((op&64) && (v&255u)>=4 && (v&768u))return 1;
        if((op&192) && (v&1024u))return 1;
        if(v&512u)return saturate((float(v&255u)-2)*0.5);
    }
    return 0;
}
// 形变后的采样范围可能跨过保护区边缘，即使中心点仍在保护区外。
bool touchesHud(float2 uv) {
    int2 p=int2(round(uv*float2(width,height)-0.5));
    [unroll] for(int i=0;i<9;i++)
        if(protect(pixel(p+int2(i%3,i/3)-1))>=1)return true;
    return false;
}

// Keys 三次插值（a = -0.75）。每个轴把中央正权重项合为一次双线性采样，按 render_tex 略去四角。
float3 cubicTaps(float f) {
    float left=-0.75*f*(1-f)*(1-f), right=-0.75*f*f*(1-f);
    return float3(left,1-left-right,right);
}
float3 sampleFrame(Texture2D<float4> frame,float2 uv) {
    if(!(op&8))return frame.SampleLevel(bilinear,uv,0).rgb;
    float2 size=float2(width,height), p=uv*size-0.5, f=frac(p);
    float3 x=cubicTaps(f.x), y=cubicTaps(f.y);
    float2 k=1-f;
    float2 mid=1+(1.25*k-2.25)*k*k;
    float2 origin=floor(p)+0.5;
    float2 center=origin+mid/float2(x.y,y.y);
    float3 row=frame.SampleLevel(bilinear,float2(origin.x-1,center.y)/size,0).rgb*x.x
              +frame.SampleLevel(bilinear,center/size,0).rgb*x.y
              +frame.SampleLevel(bilinear,float2(origin.x+2,center.y)/size,0).rgb*x.z;
    float3 col=frame.SampleLevel(bilinear,float2(center.x,origin.y-1)/size,0).rgb*y.x
              +frame.SampleLevel(bilinear,float2(center.x,origin.y+2)/size,0).rgb*y.z;
    return (row*y.y+col*x.y)/(y.y+x.y*(1-y.y));
}
// 仅在两张源图形变后存在差异时计算 FH_Pin 的 5×5 邻域统计量。
#if !defined(CHI_SPIRV) && !defined(OUTPUT_PIXEL)
// FSFG Lite 的 16x16 输出块共享带两像素边缘的一对输入。
groupshared float2 pinPatch[400];
groupshared uint pinActive;
[numthreads(16, 16, 1)]
void litePinStats(uint3 tid : SV_DispatchThreadID, uint3 group : SV_GroupID, uint li : SV_GroupIndex) {
    if (li == 0) {
        pinActive = 0;
    }
    for (uint i = li; i < 400; i += 256) {
        int2 p = pixel(int2(group.xy * 16) + int2(i % 20, i / 20) - 2);
        float3 a = first[p].rgb, b = second[p].rgb;
        pinPatch[i] = float2(dot(abs(a - b), 1.0 / 3), dot(a + b, 1.0 / 6));
    }
    GroupMemoryBarrierWithGroupSync();
    if (tid.x < uint(width) && tid.y < uint(height)) {
        uint x = li % 16, y = li / 16;
        float es = 0, f = 0;
        if (pinPatch[(y + 2) * 20 + x + 2].x < 0.1) {
            float sum = 0, sq = 0;
            [unroll]
            for (uint k = 0; k < 25; ++k) {
                float2 v = pinPatch[(y + k / 5) * 20 + x + k % 5];
                es += v.x;
                sum += v.y;
                sq += v.y * v.y;
            }
            es *= 0.04;
            float sd = sqrt(max(sq / 25 - sum * sum / 625, 0));
            f = saturate((0.02 - es) / 0.01) * saturate((sd - 0.02) / 0.02);
        }
        uint2 packed = uint2(round(saturate(float2(es * 16, f)) * 65535));
        hudState[tid.y * width + tid.x] = packed.x | (packed.y << 16);
        if (packed.y != 0) {
            InterlockedOr(pinActive, 1u << ((y / 2) * 4 + x / 4));
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (li == 0) {
        uint tw = (uint(width) + 15u) >> 4;
        hudState[width * height + group.y * tw + group.x] = pinActive;
    }
}
#endif
#ifdef FSFG_LITE_PIN
StructuredBuffer<uint> pinData : register(t6);
float pinWeight(int2 p, float error) {
    uint tw = (uint(width) + 15u) >> 4;
    uint block = width * height + (uint(p.y) >> 4) * tw + (uint(p.x) >> 4);
    uint bit = ((p.y & 15) >> 1) * 4 + ((p.x & 15) >> 2);
    [branch]
    if (error <= 0.01 || (pinData[block] & (1u << bit)) == 0) {
        return 0;
    }
    uint v = pinData[p.y * width + p.x];
    float es = float(v & 65535u) / (16 * 65535);
    return saturate((error - 3 * es - 0.01) / 0.01) * (float(v >> 16) / 65535);
}
#else
float pinWeight(int2 p,float error) {
    if(error<=0.01 || dot(abs(first[p].rgb-second[p].rgb),1.0/3)>=0.1)return 0;
    float es=0,s1=0,s2=0;
    [loop] for(uint i=0;i<25;++i) {
        int2 q=pixel(p+int2(i%5,i/5)-2);
        float3 a=first[q].rgb, b=second[q].rgb;
        es+=dot(abs(a-b),1.0/3);
        float g=dot(a+b,1.0/6);
        s1+=g;s2+=g*g;
    }
    es*=0.04;
    float sd=sqrt(max(s2/25-s1*s1/625,0));
    float factor=saturate((0.02-es)/0.01)*saturate((sd-0.02)/0.02);
    return saturate((error-3*es-0.01)/0.01)*factor;
}
#endif

float inside(float2 uv) {
    float2 edge=min(uv,1-uv)*float2(width,height);
    return saturate(min(edge.x,edge.y)+0.5);
}

// b1678e9 的 pack_maps：先在网格上求 A 的份额和原地类份额，每对帧只算一次。
// 普通与 Plus 各有入口和存储区，旧可见度图继续保留。
[numthreads(8,8,1)]
void packFg2Normal(uint3 id : SV_DispatchThreadID) {
    int x = id.x;
    int y = id.y;
    if (x >= width || y >= height) {
        return;
    }
    int n = width * height;
    int i = y * width + x;
    float3 v = float3(mem[input0 + i], mem[input0 + n + i], mem[input0 + 2 * n + i]);
    float m = max(v.x, max(v.y, v.z));
    float3 e = exp(v - m);
    float s = e.x + e.y + e.z;
    float v3 = mem[input0 + 3 * n + i];
    float m4 = max(m, v3);
    float e3 = exp(v3 - m4);
    float held = e3 / (s * exp(m - m4) + e3);
    if (held < 1.0 / 256.0) {
        held = 0;
    }
    mem[dst + i] = (e.x + 0.5 * e.z) / s;
    mem[dst + n + i] = held;
}

[numthreads(8,8,1)]
void packFg2Plus(uint3 id : SV_DispatchThreadID) {
    int x = id.x;
    int y = id.y;
    if (x >= width || y >= height) {
        return;
    }
    int n = width * height;
    int i = y * width + x;
    float3 v = float3(mem[input0 + i], mem[input0 + n + i], mem[input0 + 2 * n + i]);
    float m = max(v.x, max(v.y, v.z));
    float3 e = exp(v - m);
    float s = e.x + e.y + e.z;
    float v3 = mem[input0 + 3 * n + i];
    float m4 = max(m, v3);
    float e3 = exp(v3 - m4);
    float held = e3 / (s * exp(m - m4) + e3);
    if (held < 1.0 / 256.0) {
        held = 0;
    }
    mem[dst + i] = (e.x + 0.5 * e.z) / s;
    mem[dst + n + i] = held;
}

float4 generateFg2Normal(float4 pos : SV_POSITION, float2 uv : TEXCOORD) : SV_Target {
    float2 size = float2(sx, sy);
    float2 p = uv * size * 0.25 - 0.5;
    float2 edge = min(4, (float2(iw, ih) - 1) * 0.5);
    float2 q = clamp(p, edge, float2(iw, ih) - 1 - edge);
    float k = linearPhase * (t - 0.5);
    // 快速图只反查一步；精确图没有准入此入口，仍走旧入口的两步。
    if (k != 0) {
        float2 d = float2(mapAt(input0, q, 2) - mapAt(input0, q, 0),
                          mapAt(input0, q, 3) - mapAt(input0, q, 1));
        p -= 0.25 * k * d;
        q = clamp(p, edge, float2(iw, ih) - 1 - edge);
    }
    float2 a = uv + (1 + 2 * k) * float2(mapAt(input0, q, 0), mapAt(input0, q, 1)) / size;
    float2 b = uv + (1 - 2 * k) * float2(mapAt(input0, q, 2), mapAt(input0, q, 3)) / size;
    float share = mapAt(input1, q, 0);
    float inPlace = mapAt(input1, q, 1);
    float wa = share * (1 - 2 * k);
    float wb = (1 - share) * (1 + 2 * k);
    float n = max(wa + wb, 1e-6);
    wa /= n;
    wb /= n;
    float ka = inside(a);
    float kb = inside(b);
    if (wa * ka + wb * kb > 1e-4) {
        wa *= ka;
        wb *= kb;
    }
    wa /= max(wa + wb, 1e-6);
    float3 ca = sampleFrame(first, a);
    float3 cb = sampleFrame(second, b);
    float error = dot(abs(ca - cb), 1.0 / 3);
    if (op & 4) {
        float pick = saturate((error - 0.04) / 0.08);
        float sourceA = step(0.5, wa);
        if (op & 16) {
            float u = -2 * k;
            sourceA = lerp(mapAt(dst, q, 0), step(0, u), saturate((abs(u) - 0.2) / 0.3));
        }
        wa = lerp(wa, sourceA, pick);
    }
    int2 here = int2(pos.xy);
    float held = protect(here);
    if (held >= 1) {
        return float4(lerp(first[here].rgb, second[here].rgb, t), 1);
    }
    if (offset || (op & 1)) {
        bool sa = touchesHud(a);
        bool sb = touchesHud(b);
        if (sa && sb) {
            return float4(lerp(first[here].rgb, second[here].rgb, t), 1);
        }
        if (sa || sb) {
            wa = float(!sa);
        }
    }
    float3 rgb = lerp(cb, ca, wa);
    if (inPlace > 0) {
        rgb = lerp(rgb, lerp(first[here].rgb, second[here].rgb, t), inPlace);
    }
    if (op & 2) {
        float pin = pinWeight(here, error);
        if (pin > 0) {
            rgb = lerp(rgb, 0.5 * (first[here].rgb + second[here].rgb), pin);
        }
    }
    if (held > 0) {
        rgb = lerp(rgb, lerp(first[here].rgb, second[here].rgb, t), held);
    }
    return float4(saturate(rgb), 1);
}

float4 generateFg2Plus(float4 pos : SV_POSITION, float2 uv : TEXCOORD) : SV_Target {
    float2 size = float2(sx, sy);
    float2 p = uv * size * 0.25 - 0.5;
    float2 edge = min(4, (float2(iw, ih) - 1) * 0.5);
    float2 q = clamp(p, edge, float2(iw, ih) - 1 - edge);
    float k = linearPhase * (t - 0.5);
    if (k != 0) {
        float2 d = float2(mapAt(input0, q, 2) - mapAt(input0, q, 0),
                          mapAt(input0, q, 3) - mapAt(input0, q, 1));
        p -= 0.25 * k * d;
        q = clamp(p, edge, float2(iw, ih) - 1 - edge);
    }
    float2 a = uv + (1 + 2 * k) * float2(mapAt(input0, q, 0), mapAt(input0, q, 1)) / size;
    float2 b = uv + (1 - 2 * k) * float2(mapAt(input0, q, 2), mapAt(input0, q, 3)) / size;
    float share = mapAt(input1, q, 0);
    float inPlace = mapAt(input1, q, 1);
    float wa = share * (1 - 2 * k);
    float wb = (1 - share) * (1 + 2 * k);
    float n = max(wa + wb, 1e-6);
    wa /= n;
    wb /= n;
    float ka = inside(a);
    float kb = inside(b);
    if (wa * ka + wb * kb > 1e-4) {
        wa *= ka;
        wb *= kb;
    }
    wa /= max(wa + wb, 1e-6);
    float3 ca = sampleFrame(first, a);
    float3 cb = sampleFrame(second, b);
    float error = dot(abs(ca - cb), 1.0 / 3);
    if (op & 4) {
        float pick = saturate((error - 0.04) / 0.08);
        float sourceA = step(0.5, wa);
        if (op & 16) {
            float u = -2 * k;
            sourceA = lerp(mapAt(dst, q, 0), step(0, u), saturate((abs(u) - 0.2) / 0.3));
        }
        wa = lerp(wa, sourceA, pick);
    }
    int2 here = int2(pos.xy);
    float held = protect(here);
    if (held >= 1) {
        return float4(lerp(first[here].rgb, second[here].rgb, t), 1);
    }
    if (offset || (op & 1)) {
        bool sa = touchesHud(a);
        bool sb = touchesHud(b);
        if (sa && sb) {
            return float4(lerp(first[here].rgb, second[here].rgb, t), 1);
        }
        if (sa || sb) {
            wa = float(!sa);
        }
    }
    float3 rgb = lerp(cb, ca, wa);
    if (inPlace > 0) {
        rgb = lerp(rgb, lerp(first[here].rgb, second[here].rgb, t), inPlace);
    }
    if (op & 2) {
        float pin = pinWeight(here, error);
        if (pin > 0) {
            rgb = lerp(rgb, 0.5 * (first[here].rgb + second[here].rgb), pin);
        }
    }
    if (held > 0) {
        rgb = lerp(rgb, lerp(first[here].rgb, second[here].rgb, t), held);
    }
    return float4(saturate(rgb), 1);
}

[numthreads(8,8,1)]
void packFg2TwoNormal(uint3 id : SV_DispatchThreadID) {
    int x = id.x;
    int y = id.y;
    if (x >= width || y >= height) {
        return;
    }
    int n = width * height;
    int i = y * width + x;
    float3 v = float3(mem[input0 + i], mem[input0 + n + i], mem[input0 + 2 * n + i]);
    float m = max(v.x, max(v.y, v.z));
    float3 e = exp(v - m);
    float s = e.x + e.y + e.z;
    float v3 = mem[input0 + 3 * n + i];
    float m4 = max(m, v3);
    float e3 = exp(v3 - m4);
    float held = e3 / (s * exp(m - m4) + e3);
    if (held < 1.0 / 256.0) {
        held = 0;
    }
    mem[dst + i] = (e.x + 0.5 * e.z) / s;
    mem[dst + n + i] = held;
}

[numthreads(8,8,1)]
void packFg2TwoPlus(uint3 id : SV_DispatchThreadID) {
    int x = id.x;
    int y = id.y;
    if (x >= width || y >= height) {
        return;
    }
    int n = width * height;
    int i = y * width + x;
    float3 v = float3(mem[input0 + i], mem[input0 + n + i], mem[input0 + 2 * n + i]);
    float m = max(v.x, max(v.y, v.z));
    float3 e = exp(v - m);
    float s = e.x + e.y + e.z;
    float v3 = mem[input0 + 3 * n + i];
    float m4 = max(m, v3);
    float e3 = exp(v3 - m4);
    float held = e3 / (s * exp(m - m4) + e3);
    if (held < 1.0 / 256.0) {
        held = 0;
    }
    mem[dst + i] = (e.x + 0.5 * e.z) / s;
    mem[dst + n + i] = held;
}

// 只保留份额预计算，反查次数与 0.1.2 一样。softmax 与插值仍不交换，不能称为像素保真。
float4 generateFg2TwoNormal(float4 pos : SV_POSITION, float2 uv : TEXCOORD) : SV_Target {
    float2 size = float2(sx, sy);
    float2 p = uv * size * 0.25 - 0.5;
    float2 edge = min(4, (float2(iw, ih) - 1) * 0.5);
    float2 q = clamp(p, edge, float2(iw, ih) - 1 - edge);
    float k = linearPhase * (t - 0.5);
    if (k != 0) {
        float2 origin = p;
        [unroll] for (int j = 0; j < 2; ++j) {
            float2 d = float2(mapAt(input0, q, 2) - mapAt(input0, q, 0),
                              mapAt(input0, q, 3) - mapAt(input0, q, 1));
            p = origin - 0.25 * k * d;
            q = clamp(p, edge, float2(iw, ih) - 1 - edge);
        }
    }
    float2 a = uv + (1 + 2 * k) * float2(mapAt(input0, q, 0), mapAt(input0, q, 1)) / size;
    float2 b = uv + (1 - 2 * k) * float2(mapAt(input0, q, 2), mapAt(input0, q, 3)) / size;
    float share = mapAt(input1, q, 0);
    float inPlace = mapAt(input1, q, 1);
    float wa = share * (1 - 2 * k);
    float wb = (1 - share) * (1 + 2 * k);
    float n = max(wa + wb, 1e-6);
    wa /= n;
    wb /= n;
    float ka = inside(a);
    float kb = inside(b);
    if (wa * ka + wb * kb > 1e-4) {
        wa *= ka;
        wb *= kb;
    }
    wa /= max(wa + wb, 1e-6);
    float3 ca = sampleFrame(first, a);
    float3 cb = sampleFrame(second, b);
    float error = dot(abs(ca - cb), 1.0 / 3);
    if (op & 4) {
        float pick = saturate((error - 0.04) / 0.08);
        float sourceA = step(0.5, wa);
        if (op & 16) {
            float u = -2 * k;
            sourceA = lerp(mapAt(dst, q, 0), step(0, u), saturate((abs(u) - 0.2) / 0.3));
        }
        wa = lerp(wa, sourceA, pick);
    }
    int2 here = int2(pos.xy);
    float held = protect(here);
    if (held >= 1) {
        return float4(lerp(first[here].rgb, second[here].rgb, t), 1);
    }
    if (offset || (op & 1)) {
        bool sa = touchesHud(a);
        bool sb = touchesHud(b);
        if (sa && sb) {
            return float4(lerp(first[here].rgb, second[here].rgb, t), 1);
        }
        if (sa || sb) {
            wa = float(!sa);
        }
    }
    float3 rgb = lerp(cb, ca, wa);
    if (inPlace > 0) {
        rgb = lerp(rgb, lerp(first[here].rgb, second[here].rgb, t), inPlace);
    }
    if (op & 2) {
        float pin = pinWeight(here, error);
        if (pin > 0) {
            rgb = lerp(rgb, 0.5 * (first[here].rgb + second[here].rgb), pin);
        }
    }
    if (held > 0) {
        rgb = lerp(rgb, lerp(first[here].rgb, second[here].rgb, t), held);
    }
    return float4(saturate(rgb), 1);
}

float4 generateFg2TwoPlus(float4 pos : SV_POSITION, float2 uv : TEXCOORD) : SV_Target {
    float2 size = float2(sx, sy);
    float2 p = uv * size * 0.25 - 0.5;
    float2 edge = min(4, (float2(iw, ih) - 1) * 0.5);
    float2 q = clamp(p, edge, float2(iw, ih) - 1 - edge);
    float k = linearPhase * (t - 0.5);
    if (k != 0) {
        float2 origin = p;
        [unroll] for (int j = 0; j < 2; ++j) {
            float2 d = float2(mapAt(input0, q, 2) - mapAt(input0, q, 0),
                              mapAt(input0, q, 3) - mapAt(input0, q, 1));
            p = origin - 0.25 * k * d;
            q = clamp(p, edge, float2(iw, ih) - 1 - edge);
        }
    }
    float2 a = uv + (1 + 2 * k) * float2(mapAt(input0, q, 0), mapAt(input0, q, 1)) / size;
    float2 b = uv + (1 - 2 * k) * float2(mapAt(input0, q, 2), mapAt(input0, q, 3)) / size;
    float share = mapAt(input1, q, 0);
    float inPlace = mapAt(input1, q, 1);
    float wa = share * (1 - 2 * k);
    float wb = (1 - share) * (1 + 2 * k);
    float n = max(wa + wb, 1e-6);
    wa /= n;
    wb /= n;
    float ka = inside(a);
    float kb = inside(b);
    if (wa * ka + wb * kb > 1e-4) {
        wa *= ka;
        wb *= kb;
    }
    wa /= max(wa + wb, 1e-6);
    float3 ca = sampleFrame(first, a);
    float3 cb = sampleFrame(second, b);
    float error = dot(abs(ca - cb), 1.0 / 3);
    if (op & 4) {
        float pick = saturate((error - 0.04) / 0.08);
        float sourceA = step(0.5, wa);
        if (op & 16) {
            float u = -2 * k;
            sourceA = lerp(mapAt(dst, q, 0), step(0, u), saturate((abs(u) - 0.2) / 0.3));
        }
        wa = lerp(wa, sourceA, pick);
    }
    int2 here = int2(pos.xy);
    float held = protect(here);
    if (held >= 1) {
        return float4(lerp(first[here].rgb, second[here].rgb, t), 1);
    }
    if (offset || (op & 1)) {
        bool sa = touchesHud(a);
        bool sb = touchesHud(b);
        if (sa && sb) {
            return float4(lerp(first[here].rgb, second[here].rgb, t), 1);
        }
        if (sa || sb) {
            wa = float(!sa);
        }
    }
    float3 rgb = lerp(cb, ca, wa);
    if (inPlace > 0) {
        rgb = lerp(rgb, lerp(first[here].rgb, second[here].rgb, t), inPlace);
    }
    if (op & 2) {
        float pin = pinWeight(here, error);
        if (pin > 0) {
            rgb = lerp(rgb, 0.5 * (first[here].rgb + second[here].rgb), pin);
        }
    }
    if (held > 0) {
        rgb = lerp(rgb, lerp(first[here].rgb, second[here].rgb, t), held);
    }
    return float4(saturate(rgb), 1);
}

float4 generate(float4 pos : SV_POSITION,float2 uv : TEXCOORD) : SV_Target {
    float2 internal=float2(sx,sy);
    float mapScale=0.25;
    if (op&256) {
        mapScale=0.5;
    }
    float2 p=uv*internal*mapScale-0.5;
    float2 edge=min(4,(float2(iw,ih)-1)*0.5);
    float2 q=clamp(p,edge,float2(iw,ih)-1-edge);
    float k=linearPhase*(t-0.5);
    // 在共用的中间时刻光流图中定位当前相位的采样点。
    if(k!=0) {
        float2 origin=p;
        [unroll] for(int j=0;j<2;j++) {
            float2 d=float2(mapAt(input0,q,2)-mapAt(input0,q,0),mapAt(input0,q,3)-mapAt(input0,q,1));
            p=origin-mapScale*k*d;
            q=clamp(p,edge,float2(iw,ih)-1-edge);
        }
    }
    float2 a=uv+(1+2*k)*float2(mapAt(input0,q,0),mapAt(input0,q,1))/internal;
    float2 b=uv+(1-2*k)*float2(mapAt(input0,q,2),mapAt(input0,q,3))/internal;
    float4 w;
    float visibility=mapAt(input1,q,0);
    [branch] if (channels==1) {
        // exp(-10000) 在 FP32 下为零，两个剩余概率共用一次指数计算。
        float e=exp(-abs(visibility));
        w=float4(1,e,0,0)/(1+e);
        if (visibility<0) {
            w.xy=w.yx;
        }
    } else {
        float4 z=float4(visibility,mapAt(input1,q,1),mapAt(input1,q,2),-1e20);
        if (channels==4) {
            z.w=mapAt(input1,q,3);
        }
        w=exp(z-max(max(z.x,z.y),max(z.z,z.w)));
        w/=dot(w,float4(1,1,1,1));
    }
    float3 ca=sampleFrame(first,a), cb=sampleFrame(second,b);
    float wa=(w.x+0.5*w.z)*(1-2*k), wb=(w.y+0.5*w.z)*(1+2*k);
    float ka=inside(a), kb=inside(b), gain=1-2*abs(k);
    if(wa*ka+wb*kb>1e-4) {
        wa*=ka;
        wb*=kb;
        gain*=min(ka,kb);
    }
    wa/=max(1e-6,wa+wb);
    float3 residual=0;
    if(param>=0)residual=gain*float3(mapAt(param,p,2),mapAt(param,p,1),mapAt(param,p,0));
    float error=dot(abs(ca-cb),1.0/3);
    if(op&4) {
        float pick=saturate((error-0.04)/0.08);
        float sourceA=step(0.5,wa);
        if(op&16) {
            float u=-2*k;
            sourceA=lerp(mapAt(dst,q,0),step(0,u),saturate((abs(u)-0.2)/0.3));
        }
        wa=lerp(wa,sourceA,pick);
        residual*=1-pick;
    }
    int2 here=int2(pos.xy);
    float3 raw=lerp(first[here].rgb,second[here].rgb,t);
    float held=protect(here);
    if(held>=1)return float4(raw,1);
    if(offset || (op&1)){
        bool sa=touchesHud(a);
        bool sb=touchesHud(b);
        if(sa && sb)return float4(raw,1);
        if (sa || sb) {
            residual=0;
            wa=float(!sa);
        }
    }
    float3 rgb=lerp(lerp(cb,ca,wa)+residual,raw,w.w);
    if(op&2)rgb=lerp(rgb,0.5*(first[here].rgb+second[here].rgb),pinWeight(here,error));
    rgb=lerp(rgb,raw,held);
    if (!(op&32)) {
        rgb=saturate(rgb);
    }
    return float4(rgb,1);
}
#ifdef CHI_SPIRV
[[vk::binding(9)]] RWStructuredBuffer<uint> composed;
[numthreads(8,8,1)]
void compose(uint3 id : SV_DispatchThreadID) {
    if (id.x>=width || id.y>=height) return;
    float2 pos=float2(id.xy)+0.5;
    uint3 rgb=uint3(round(saturate(generate(float4(pos,0,1),pos/float2(width,height)).rgb)*255));
    composed[id.y*width+id.x]=0xff000000u|(rgb.r<<16)|(rgb.g<<8)|rgb.b;
}
#endif
