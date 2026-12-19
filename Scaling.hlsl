// HLSL port of FluxScale spatial filters (scale, fsr and nis). See NOTICE.txt.
Texture2D<float4> source : register(t0);
SamplerState sampler0 : register(s0);
cbuffer Options : register(b0) { float2 size; float strength; float reserved; };
cbuffer Phases : register(b1) { float4 coeff[256]; };
struct Vertex { float4 pos : SV_POSITION; float2 uv : TEXCOORD; };

Vertex screen(uint id : SV_VertexID) {
    Vertex v;
    v.uv = 2 * float2(id == 1, id == 2);
    v.pos = float4(2*v.uv.x - 1, 1 - 2*v.uv.y, 0, 1);
    return v;
}
float3 sampleAt(float2 uv) { return source.SampleLevel(sampler0, uv, 0).rgb; }
float4 copyFrame(Vertex v) : SV_Target { return float4(sampleAt(v.uv), 1); }

// Blend toward the triangle pair with the smoother shared diagonal.
float3 reconstruct(float2 uv, float3 base) {
    float2 p = uv*size - 0.5, f = frac(p), origin = floor(p) + 0.5;
    float3 a = sampleAt(origin/size), b = sampleAt((origin+float2(1,0))/size);
    float3 c = sampleAt((origin+float2(0,1))/size), d = sampleAt((origin+1)/size);
    float ad = length(a-d), bc = length(b-c);
    float3 first = a*(1-max(f.x,f.y)) + d*min(f.x,f.y) + b*max(f.x-f.y,0) + c*max(f.y-f.x,0);
    float3 second = a*max(1-f.x-f.y,0) + d*max(f.x+f.y-1,0) + b*min(f.x,1-f.y) + c*min(f.y,1-f.x);
    if (ad < bc) {
        second = first;
    }
    return lerp(base, second, 0.7*abs(ad-bc)/(ad+bc+0.08));
}

float4 enhance(Vertex v) : SV_Target {
    float2 x = float2(1/size.x,0), y = float2(0,1/size.y);
    float3 c = sampleAt(v.uv);
    if (abs(ddx(v.uv.x)) < x.x) {
        c = reconstruct(v.uv,c);
    }
    float3 l = sampleAt(v.uv-x), r = sampleAt(v.uv+x);
    float3 u = sampleAt(v.uv-y), d = sampleAt(v.uv+y);
    float3 lo = min(c,min(min(l,r),min(u,d))), hi = max(c,max(max(l,r),max(u,d)));
    float3 gain = strength/(1+2*(hi-lo));
    return float4(clamp(c+gain*(c-0.25*(l+r+u+d)),lo,hi),1);
}

float4 cubic(float t) {
    float a = t*t, b = a*t;
    return 0.5*float4(-t+2*a-b, 2-5*a+3*b, t+4*a-3*b, b-a);
}
float4 bicubic(Vertex v) : SV_Target {
    float2 p = v.uv*size-0.5;
    float4 wx = cubic(frac(p.x)), wy = cubic(frac(p.y));
    float3 sum = 0, lo = 1, hi = 0;
    [unroll] for (int y=0; y<4; ++y)
        [unroll] for (int x=0; x<4; ++x) {
            float3 c = sampleAt((floor(p)+float2(x,y)-0.5)/size);
            sum += wx[x]*wy[y]*c;
            if (x>0 && x<3 && y>0 && y<3) {
                lo=min(lo,c);
                hi=max(hi,c);
            }
        }
    return float4(clamp(sum,lo,hi),1);
}
// 关闭性能优化时保留兼容采样次序，避免与 Plus 的合并采样混用。
float4 lanczos(Vertex v) : SV_Target {
    float2 p = v.uv*size-0.5;
    float3 total = 0;
    float norm = 0;
    [unroll] for (int y=-1; y<=2; ++y)
        [unroll] for (int x=-1; x<=2; ++x) {
            float2 q = floor(p)+float2(x,y);
            float2 a = max(abs(q-p)*3.14159265,0.0001);
            float2 k = 2*sin(a)*sin(a*0.5)/(a*a);
            total += sampleAt((q+0.5)/size)*k.x*k.y;
            norm += k.x*k.y;
        }
    return float4(reserved>0?total/norm:saturate(total/norm),1);
}

// 4×4 Lanczos-2 核是两个归一化向量的外积。
// 相邻采样点的 sin(pi*x) 变号，sin(pi*x/2) 的相位相差四分之一周期。
float4 lanczosWeights(float f) {
    // 以最近的像素中心为原点，避免端点附近发生相消。
    float t = min(f, 1-f);
    float s, c;
    sincos(t*1.57079632679, s, c);
    float4 x = float4(1+t, t, 1-t, 2-t);
    // 归一化时约去公因子 2*sin(pi*t)/pi^2。
    float4 w = float4(-c, s, c, -s) / max(x*x, 1e-12);
    if (t < 1e-6) {
        w = float4(0,1,0,0);
    } else {
        w /= dot(w, float4(1,1,1,1));
    }
    if (f > 0.5) {
        return w.wzyx;
    }
    return w;
}
float4 lanczosPlus(Vertex v) : SV_Target {
    float2 p = v.uv*size-0.5;
    float4 wx = lanczosWeights(frac(p.x)), wy = lanczosWeights(frac(p.y));
    int2 origin = int2(floor(p))-1, last = int2(size)-1;
    float3 total = 0;
    [unroll] for (int y=0; y<4; ++y) {
        float3 row = 0;
        [unroll] for (int x=0; x<4; ++x) {
            int2 q = clamp(origin + int2(x,y), 0, last);
            row += source.Load(int3(q,0)).rgb * wx[x];
        }
        total += row*wy[y];
    }
    return float4(reserved>0?total:saturate(total),1);
}

// AMD FSR 1, EASU followed by RCAS in a separate draw.
float4 easuFilter(Vertex v, bool plus) {
    float2 pos = v.uv*size-0.5, f = frac(pos);
    float3 rgb[16];
    float y[16];
    // glslang 不接受 FXC 的数组整体强转，展开后两端都能消去重复写入。
    [unroll] for (int p=0; p<16; ++p) {
        rgb[p] = 0;
        y[p] = 0;
    }
    float3 lo = 1, hi = 0;
    [unroll] for (int n=0; n<4; ++n) {
        int index = 5+n%2+4*(n/2);
        rgb[index] = sampleAt((floor(pos)+float2(index%4,index/4)-0.5)/size);
        lo = min(lo,rgb[index]);
        hi = max(hi,rgb[index]);
        y[index] = dot(rgb[index],float3(0.5,1,0.5));
    }
    // 中心四点决定最终钳位范围。上下界相同时，外围八点无法改变结果。
    float3 result = lo;
    [branch] if (!plus || any(lo != hi)) {
    [unroll] for (int i=0; i<16; ++i) {
            bool outerColumn = i%4==0 || i%4==3;
            bool outerRow = i/4==0 || i/4==3;
            if (outerColumn == outerRow) {
                continue;
            }
        rgb[i] = sampleAt((floor(pos)+float2(i%4,i/4)-0.5)/size);
        y[i] = dot(rgb[i],float3(0.5,1,0.5));
    }
    float2 dir = 0;
    float len = 0;

    [unroll] for (int k=0; k<4; ++k) {
        int i = 5+k%2+4*(k/2);
        float2 w = 1-abs(f-float2(k%2,k/2));
        float2 a = float2(y[i-1],y[i-4]), b = float2(y[i+1],y[i+4]);
        float2 r = saturate(abs(b-a)/max(0.000001,max(abs(b-y[i]),abs(a-y[i]))));
        dir += (b-a)*w.x*w.y;
        len += dot(r,r)*w.x*w.y;
    }
        if (dot(dir,dir)<1.0/32768) {
            dir = float2(1,0);
        } else {
            dir = normalize(dir);
        }
    len *= len*0.25;
    float stretch = 1/max(abs(dir.x),abs(dir.y));
    float2 scale = float2(1+(stretch-1)*len,1-0.5*len);
    float lob = 0.5-0.29*len;
    float4 sum = 0;
    [unroll] for (int j=0; j<16; ++j) {
            if (j==0 || j==3 || j==12 || j==15) {
                continue;
            }
        float2 off = float2(j%4,j/4)-1-f;
        float2 q = float2(dot(off,dir),dot(off,float2(-dir.y,dir.x)))*scale;
        float d = min(dot(q,q),1/lob), a = lob*d-1, b = 0.4*d-1;
        sum += float4(rgb[j],1)*((1.5625*b*b-0.5625)*a*a);
    }
        result = clamp(sum.rgb/sum.w,lo,hi);
    }
    return float4(result,1);
}
float4 easu(Vertex v) : SV_Target {
    return easuFilter(v, false);
}
float4 easuPlus(Vertex v) : SV_Target {
    return easuFilter(v, true);
}
float4 rcas(Vertex v) : SV_Target {
    float2 x = float2(1/size.x,0), y = float2(0,1/size.y);
    float3 c = sampleAt(v.uv), a = sampleAt(v.uv-x), b = sampleAt(v.uv+x);
    float3 d = sampleAt(v.uv-y), e = sampleAt(v.uv+y);
    float3 lo = min(min(a,b),min(d,e)), hi = max(max(a,b),max(d,e));
    float3 bound = max(-min(lo,c)/max(4*hi,1e-6),(max(hi,c)-1)/max(4*(1-lo),1e-6));
    float lobe = clamp(max(bound.x,max(bound.y,bound.z)),-0.1875,0)*saturate(strength/1.5);
    return float4((c+lobe*(a+b+d+e))/(1+4*lobe),1);
}

// NIS SDR, six-tap luminance reconstruction.
float tap(int k,int i) { return coeff[k*2+i/4][i%4]; }
typedef float Patch[6][6];
float4 edge(Patch p,int i,int j) {
    float a=p[i-1][j-1], b=p[i-1][j], c=p[i-1][j+1], d=p[i][j-1], e=p[i][j+1];
    float g=p[i+1][j-1], h=p[i+1][j], k=p[i+1][j+1];
    // Group the two sides before subtracting to preserve ties across symmetric edges.
    precise float4 grad=abs(float4(a+b+c,a+d+g,d+a+b,d+g+h)-float4(g+h+k,c+e+k,h+k+e,b+c+e));
    float2 hi=max(grad.xz,grad.yw), lo=min(grad.xz,grad.yw);
    bool axis=hi.x>max(max(lo.x*2.201171875,lo.y),0.0625);
    bool diag=hi.y>max(max(lo.y*2.201171875,lo.x),0.0625);
    float2 weights=float2(1,1);
    if (axis && diag) {
        weights=hi/max(hi.x+hi.y,1e-6);
    }
    return weights.xxyy*float4(axis && grad.x>=grad.y,axis && grad.y>grad.x,
                               diag && grad.z>=grad.w,diag && grad.w>grad.z);
}
int phase(float t) { return clamp(int(t*64),0,63); }
float contrast(float a,float b,float c) { return max(max(a,b),c)-min(min(a,b),c); }
float poly(float p[6],float f) {
    int k=phase(f);
    float y=0, usm=0;
    [unroll] for (int i=0;i<6;++i) { y+=p[i]*tap(k,i); usm+=p[i]*tap(64+k,i); }
    float2 ends=float2(p[3],p[5]);
    if (k<=32) {
        ends=float2(p[0],p[2]);
    }
    float a=contrast(p[1],p[2],ends.x), b=contrast(p[3],p[4],ends.y);
    float lti=1-saturate((max(a,b)/(min(a,b)+1.0/255)-2)/8);
    float t=strength/1.5-0.5, m=t, n=t*1.75;
    if (t>=0) {
        m=t*1.25;
        n=m;
    }
    float dark=1-saturate((y-0.45)/0.45);
    float gain=lerp(max(0,0.4+m*1.2),1.6+n*1.8,dark);
    float limit=max(0,y)*lerp(max(0.1,0.14+m*0.32),0.5+m*0.6,dark);
    return y+clamp(usm*gain,-limit,limit)*lti;
}
float diagonal(Patch p,float2 f,bool reverse) {
    int sy=1, row=0;
    float fy=f.y;
    if (reverse) {
        sy=-1;
        row=5;
        fy=1-f.y;
    }
    float t=(f.x-fy)*0.5;
    int signX=-1;
    if (t>=0) {
        signX=1;
    }
    float temp[7];
    [unroll] for (int i=1;i<=4;++i) {
        temp[2*i-2]=lerp(p[row+i*sy][i],p[row+(i-signX)*sy][i+signX],abs(t));
        if (i<4) {
            temp[2*i-1]=lerp(p[row+(i+1)*sy][i],p[row+i*sy][i+1],0.5+t);
        }
    }
    float u=f.x+fy, taps[6];
    [unroll] for (int j=0;j<6;++j) {
        taps[j]=temp[j+int(u>=1)];
    }
    return poly(taps,frac(u));
}
float4 nis(Vertex v) : SV_Target {
    float2 pos=v.uv*size-0.5, f=frac(pos);
    float3 luma=float3(0.2126,0.7152,0.0722);
    Patch p;
    float base=0;
    [unroll] for (int i=0;i<6;++i)
        [unroll] for (int j=0;j<6;++j) {
            float y=dot(sampleAt((floor(pos)+float2(j,i)-1.5)/size),luma);
            p[i][j]=y;
            base+=y*tap(phase(f.x),j)*tap(phase(f.y),i);
        }
    float4 w=lerp(lerp(edge(p,2,2),edge(p,2,3),f.x),lerp(edge(p,3,2),edge(p,3,3),f.x),f.y);
    float result=base*(1-dot(w,float4(1,1,1,1))), taps[6];
    if (w.x>0) {
        [unroll] for (int a=0;a<6;++a) taps[a]=lerp(p[a][2],p[a][3],f.x);
        result+=w.x*poly(taps,f.y);
    }
    if (w.y>0) {
        [unroll] for (int b=0;b<6;++b) taps[b]=lerp(p[2][b],p[3][b],f.y);
        result+=w.y*poly(taps,f.x);
    }
    if (w.z>0) {
        result+=w.z*diagonal(p,f,false);
    }
    if (w.w>0) {
        result+=w.w*diagonal(p,f,true);
    }
    float3 rgb=sampleAt(v.uv);
    rgb+=result-dot(rgb,luma);
    return float4(reserved>0?rgb:saturate(rgb),1);
}

float4 packHDR(Vertex v) : SV_Target {
    float3 c = sampleAt(v.uv);
    return float4(saturate((sign(c)*log2(1+abs(c)*4)+1)/10),1);
}
float4 unpackHDR(Vertex v) : SV_Target {
    float3 c = sampleAt(v.uv)*10-1;
    float3 result=0;
    [unroll] for (int i=0;i<3;++i) {
        if (c[i]>-1) {
            result[i]=sign(c[i])*(exp2(abs(c[i]))-1)/4;
        }
    }
    return float4(result,1);
}
float4 overlay(Vertex v) : SV_Target {
    return source.SampleLevel(sampler0,v.uv,0);
}
