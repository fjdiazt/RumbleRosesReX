// Ping-pong unprocessed luminance and depth. One uint keeps the native D24 precision.
Texture2D<float4> inputColor : register(t0);
Texture2D<float> inputDepth : register(t1);
RWTexture2D<uint> fullNow : register(u0);
RWTexture2D<uint> halfNow : register(u1);
RWTexture2D<uint> quarterNow : register(u2);
RWTexture2D<uint> fullPrev : register(u3);
RWTexture2D<uint> halfPrev : register(u4);
RWTexture2D<uint> quarterPrev : register(u5);
RWTexture2D<uint> tiles : register(u6);
RWTexture2D<float2> motion : register(u7);
RWByteAddressBuffer stats : register(u8);

uint packSample(float luma,float z) {
    return (uint(round(saturate(z)*16777215.0)) << 8) | uint(round(saturate(luma)*255.0));
}
float2 unpackSample(uint v) { return float2((v & 255)/255.0,(v>>8)/16777215.0); }

[numthreads(8,8,1)]
void Pyramid(uint3 thread : SV_DispatchThreadID) {
    int2 origin=thread.xy*4;
    float sum=0, nearZ=1;
    [unroll] for (int q=0;q<4;q++) {
        int2 h=origin+2*int2(q&1,q>>1);
        float localSum=0,localZ=1;
        [unroll] for(int i=0;i<4;i++) {
            int2 p=h+int2(i&1,i>>1);
            float y=dot(inputColor[p].rgb,float3(.2126,.7152,.0722));
            float z=inputDepth[p];
            fullNow[p]=packSample(y,z);
            localSum+=y;
            localZ=min(z,localZ);
        }
        halfNow[h/2]=packSample(localSum*.25,localZ);
        sum+=localSum;
        nearZ=min(nearZ,localZ);
    }
    quarterNow[thread.xy]=packSample(sum/16,nearZ);
    if (!any(thread.xy)) stats.Store4(0,0);
}

float2 readSample(int level,int2 p,bool prev) {
    p=clamp(p,0,(int2(2560,1440)>>level)-1);
    uint v;
    if(level==2) v=prev ? quarterPrev[p] : quarterNow[p];
    else if(level==1) v=prev ? halfPrev[p] : halfNow[p];
    else v=prev ? fullPrev[p] : fullNow[p];
    return unpackSample(v);
}

float disparity(float a,float b) {
    return abs(a-b)/max(.0003,1-min(a,b));
}
int2 search(int2 p,int level,int2 prediction,int radius,out float cost,inout bool ambiguous) {
    float2 pattern[16];
    float low=1,high=0;
    int step=level==0 ? 2 : 1;
    [unroll] for(int j=0;j<16;j++) {
        int2 offset=(int2(j&3,j>>2)-2)*step;
        if(level==0) offset+=int2((j>>2)&1,j&1);
        pattern[j]=readSample(level,p+offset,false);
        low=min(low,pattern[j].x);
        high=max(high,pattern[j].x);
    }
    float best=1e9,second=1e9;
    int2 result=0;
    [loop] for(int y=-radius;y<=radius;y++) [loop] for(int x=-radius;x<=radius;x++) {
        int2 delta=prediction+int2(x,y);
        float c=0;
        [unroll] for(int i=0;i<16;i++) {
            int2 offset=(int2(i&3,i>>2)-2)*step;
            if(level==0) offset+=int2((i>>2)&1,i&1);
            float2 old=readSample(level,p+offset+delta,true);
            c+=abs(pattern[i].x-old.x)+.25*min(1,disparity(pattern[i].y,old.y));
        }
        second=min(second,max(best,c));
        if(c<best || (c==best && dot(delta,delta)<dot(result,result))) { best=c; result=delta; }
    }
    if(high-low>.008 && second-best<1e-5) ambiguous=true;
    cost=best/16;
    return result;
}

[numthreads(8,4,1)]
void Match(uint3 thread : SV_DispatchThreadID) {
    int2 center=thread.xy*8+4;
    float cost;
    bool ambiguous=false;
    int2 v=search(center/4,2,0,4,cost,ambiguous);
    v=search(center/2,1,v*2,1,cost,ambiguous);
    v=search(center,0,v*2,1,cost,ambiguous);
    float2 a=readSample(0,center,false), b=readSample(0,center+v,true);
    bool inside=all(center+v>=0) && all(center+v<int2(2560,1440));
    bool good=!ambiguous && inside && cost<.10 && disparity(a.y,b.y)<.20 && abs(a.x-b.x)<.24;
    // Flat tiles have no reliable nonzero displacement.
    float contrast=abs(a.x-readSample(0,center-int2(4,0),false).x)
                  +abs(a.x-readSample(0,center-int2(0,4),false).x);
    if(contrast<.008 && any(v)) good=false;
    tiles[thread.xy]=good ? uint(v.x+32) | (uint(v.y+32)<<8) : 0;
    if(good) stats.InterlockedAdd(0,1);
    if(a.y<1) stats.InterlockedAdd(4,1);
    if(cost>.12) stats.InterlockedAdd(8,1);
    if(good && any(v)) stats.InterlockedAdd(12,1);
}

[numthreads(8,8,1)]
void Expand(uint3 thread : SV_DispatchThreadID) {
    int2 p=thread.xy;
    float2 a=readSample(0,p,false);
    int2 tile=p/8;
    int2 step=int2((p.x&7)<4 ? -1 : 1,(p.y&7)<4 ? -1 : 1);
    float best=.25;
    float2 result=0;
    [unroll] for(int i=0;i<4;i++) {
        int2 t=clamp(tile+int2(i&1,i>>1)*step,0,int2(319,179));
        uint packed=tiles[t];
        int2 v=int2(packed&255,(packed>>8)&255)-32;
        if (!packed || any(p+v<0) || any(p+v>=int2(2560,1440))) continue;
        float2 b=readSample(0,p+v,true);
        float z=disparity(a.y,b.y);
        float score=abs(a.x-b.x)+z+disparity(a.y,readSample(0,t*8+4,false).y)*.3+(i!=0 ? .02 : 0);
        if(z<.20 && score<best) { result=v; best=score; }
    }
    motion[p]=result;
}
