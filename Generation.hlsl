// Native D3D11 implementation of FlyHigh model graph operations.
// Based on getflyhigh's model specification and engine. See NOTICE.txt.
Texture2D<float4> first : register(t0);
Texture2D<float4> second : register(t1);
SamplerState bilinear : register(s0);
StructuredBuffer<float4> weights : register(t2);
float scalarWeight(uint i) { return weights[i>>2][i&3]; }
RWStructuredBuffer<float> mem : register(u0);
StructuredBuffer<float> maps : register(t3);
Texture2D<float> protection : register(t4);

cbuffer Step : register(b0) {
    int op, dst, width, height;
    int input0, input1, iw, ih;
    int channels, stride, kernel, bias;
    int slope, param, offset, count;
    float scale, value, sx, sy;
};
cbuffer Time : register(b1) { float t, previousPair, linearPhase, padding; };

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

// Each tap supplies all three input planes. Keep the original 8x8 filter,
// including its truncated support at the edges of the padded image.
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
            sum+=weight*frame.SampleLevel(bilinear,uv,0).bgr;
            total+=weight;
        }
    }
    return sum/total;
}
[numthreads(8,8,1)]
void inputPlanes(uint3 id : SV_DispatchThreadID) {
    if (id.x>=uint(width) || id.y>=uint(height)) return;
    float3 color;
    [branch] if (param==0) color=downsample(first,id.xy);
    else color=downsample(second,id.xy);
    int i=dst+id.y*width+id.x, n=width*height;
    mem[i]=color.x;
    mem[i+n]=color.y;
    mem[i+2*n]=color.z;
}

// Four adjacent pixels share weights. Four output planes share each input row.
float pixelAt(int row, int x) {
    return x>=0 && x<iw ? mem[row+x] : 0;
}
[numthreads(8,8,1)]
void convolution(uint3 id : SV_DispatchThreadID) {
    int x=id.x*4,y=id.y,c=id.z*4;
    if (x>=width || y>=height) return;
    int2 p=int2(x,y)*stride-1;
    float4 sum[4];
    [unroll] for (int outPlane=0;outPlane<4;++outPlane) sum[outPlane]=scalarWeight(bias+min(c+outPlane,count-1));
    int start=kernel+id.z*channels*9;
    // Concatenations may include a zero-initialized hidden state. Skip its
    // exact zero terms while keeping the original weight and input strides.
    [loop] for (int ci=0;ci<channels-param;++ci) {
        int i=ci<offset ? ci : ci+param;
        [unroll] for (int j=0;j<3;++j) {
            int sy0=p.y+j;
            if (sy0<0 || sy0>=ih) continue;
            int row=input0+(i*ih+sy0)*iw;
            float4 a,b,d;
            if (stride==1) {
                a=float4(pixelAt(row,p.x),pixelAt(row,p.x+1),pixelAt(row,p.x+2),pixelAt(row,p.x+3));
                b=float4(a.yzw,pixelAt(row,p.x+4));
                d=float4(b.yzw,pixelAt(row,p.x+5));
            } else {
                a=float4(pixelAt(row,p.x),pixelAt(row,p.x+2),pixelAt(row,p.x+4),pixelAt(row,p.x+6));
                b=float4(pixelAt(row,p.x+1),pixelAt(row,p.x+3),pixelAt(row,p.x+5),pixelAt(row,p.x+7));
                d=float4(a.yzw,pixelAt(row,p.x+8));
            }
            int tap=start+i*9+j*3;
            float4 ka=weights[tap],kb=weights[tap+1],kd=weights[tap+2];
            [unroll] for (int k=0;k<4;++k) {
                sum[k]+=a*ka[k];
                sum[k]+=b*kb[k];
                sum[k]+=d*kd[k];
            }
        }
    }
    [unroll] for (int plane=0;plane<4;++plane) {
        if (c+plane>=count) break;
        float4 v=sum[plane];
        if (slope>=0) v=v<0 ? v*scalarWeight(slope+c+plane) : v;
        int base=dst+((c+plane)*height+y)*width+x;
        [unroll] for (int l=0;l<4;++l) if (x+l<width) mem[base+l]=v[l];
    }
}

// A stride-one 2x2 output shares its 4x4 input footprint and nine weight
// vectors across four pixels, preserving the tap order of each FP32 sum.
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

#ifndef OUTPUT_PIXEL
// FlyHigh 0ced994, gmatch.wgsl. Each group shares 32 keys between 16 queries.
// A stride of 17 float4s avoids bank conflicts when lanes read different rows.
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
    uint pos=group.x*16+row, a=dir==0?input0:input1, b=dir==0?input1:input0;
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
        // Keep the dot products independent, then merge in key order.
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
    // Reuse the key tile for the 16 partial softmax results per query.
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
    case 9: v=mem[input0+j]*2*(param==0?t:1-t); break;
    case 10: v=param==0?value:t; break;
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
        // FH_Contrail follows A back through the previous pair on the 1/8 grid.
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
        float bend=den>value ? dot(acc,d)/max(den,0.001) : 0;
        if (!param) v=clamp(bend,-1000,1000);
        else if (c<8) {
            float2 motion=c<2 ? fa : c<4 ? fb : c<6 ? prior : acc;
            v=clamp(motion[c%2]*scale/16,-4,4);
        } else if (c==8) v=clamp(bend,-20,20)/4;
        else if (c==9) v=den>value ? 1 : 0;
        else v=log(1+length(c==10?d:prior)*scale);
        break;
    }
    case 19: {
        float sum=0;
        [unroll] for(int k=0;k<9;k++) sum+=mem[indexAt(input0,p+int2(k%3,k/3)-1,0)];
        v=clamp(t+clamp((t*t-t)*sum/18,-0.3,0.3),0.02,0.98);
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
// FluxScale StaticHud uses FlyHigh's four-frame full-resolution detector.
// Store age, number of witnessed movements and tile lock separately from model memory.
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
    // Use a single loop. FXC /O3 can fold an early return inside nested
    // loop/unroll into a constant false, dropping every motion sample.
    uint moved=0;
    [loop] for(uint k=0;k<40 && moved==0;++k) {
        uint i=k%8;
        if(i>=4)++i;
        int radius=k<8?1:(2<<(k/8));
        int2 delta=int2(i%3,i/3)-1;
        moved=changed(pixel(p+delta*radius))?1u:0u;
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
            uint seen=min(2u,((last>>8)&3u)+(movingAround(p)?1u:0u));
            value=age|(seen<<8);
            if(seen==2)InterlockedAdd(strong,1);
        }
        hudState[i]=value;
    }
    GroupMemoryBarrierWithGroupSync();
    if(li==0){
        uint j=width*height+group.y*((width+7)/8)+group.x;
        int old=hudState[j];
        hudState[j]=clamp(old+(strong>=12?1:-2),0,7);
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
#endif
// 'op' contains render options when the output constant buffer is bound.
float protect(int2 p) {
    if(offset && protection[p]>0)return 1;
    if(op&1){
        uint v=ages[p.y*width+p.x];
        if(v&1024u)return 1;
        if(v&512u)return saturate((float(v&255u)-2)*0.5);
    }
    return 0;
}
// A warped sample can straddle a protected edge even if its centre misses it.
bool touchesHud(float2 uv) {
    int2 p=int2(round(uv*float2(width,height)-0.5));
    [unroll] for(int i=0;i<9;i++)
        if(protect(pixel(p+int2(i%3,i/3)-1))>=1)return true;
    return false;
}

// Keys cubic (a = -0.75). Fold the positive central taps into one
// bilinear fetch per axis, omitting the four corners as in render_tex.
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
// Evaluate the 5x5 FH_Pin statistics only when the warped sources disagree.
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

float inside(float2 uv) {
    float2 edge=min(uv,1-uv)*float2(width,height);
    return saturate(min(edge.x,edge.y)+0.5);
}
float4 generate(float4 pos : SV_POSITION,float2 uv : TEXCOORD) : SV_Target {
    float2 internal=float2(sx,sy);
    float2 p=uv*internal*0.25-0.5;
    float2 edge=min(4,(float2(iw,ih)-1)*0.5);
    float2 q=clamp(p,edge,float2(iw,ih)-1-edge);
    float k=linearPhase*(t-0.5);
    // Locate this phase's sample in the shared half-time maps.
    if(k!=0) {
        float2 origin=p;
        [unroll] for(int j=0;j<2;j++) {
            float2 d=float2(mapAt(input0,q,2)-mapAt(input0,q,0),mapAt(input0,q,3)-mapAt(input0,q,1));
            p=origin-0.25*k*d;
            q=clamp(p,edge,float2(iw,ih)-1-edge);
        }
    }
    float2 a=uv+(1+2*k)*float2(mapAt(input0,q,0),mapAt(input0,q,1))/internal;
    float2 b=uv+(1-2*k)*float2(mapAt(input0,q,2),mapAt(input0,q,3))/internal;
    float4 z=float4(mapAt(input1,q,0),mapAt(input1,q,1),mapAt(input1,q,2),-1e20);
    if (channels==4) z.w=mapAt(input1,q,3);
    float4 w=exp(z-max(max(z.x,z.y),max(z.z,z.w)));
    w/=dot(w,float4(1,1,1,1));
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
        if(sa || sb){residual=0;wa=sa?0:1;}
    }
    float3 rgb=lerp(lerp(cb,ca,wa)+residual,raw,w.w);
    if(op&2)rgb=lerp(rgb,0.5*(first[here].rgb+second[here].rgb),pinWeight(here,error));
    return float4(saturate(lerp(rgb,raw,held)),1);
}
