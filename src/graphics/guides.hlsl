Texture2D<float> deviceDepth : register(t0);
RWTexture2D<float> depth : register(u0);
cbuffer Params : register(b0) { uint reverseZ; }

[numthreads(8,8,1)]
void Depth(uint3 p : SV_DispatchThreadID) {
    float z = deviceDepth[p.xy];
    depth[p.xy] = reverseZ ? 1.0 - z : z;
}
