// Adapted from user-supplied 3DMigoto 44aa427c5f4281a7-ps_replace.txt.
// Heat PS 55409C98, four-register b0 variant only.
#ifndef INTENSITY
#define INTENSITY 250
#endif
#ifndef LENGTH
#define LENGTH 100
#endif
#ifndef SAMPLES
#define SAMPLES 32
#endif
Texture2D<float4> depthTexture : register(t0);
Texture2D<float4> mainTexture : register(t1);
Texture2D<float4> velocityTexture : register(t2);
Texture2D<float4> velocityTileTexture : register(t3);
Texture2D<float4> t4 : register(t4);
cbuffer cb0 : register(b0) {
 uint maxSamples; uint unk1; int blurVisualizationMode; float unk3;
 float unk4; float unk5; int unk6; int unk7;
 float2 velocityPixelSize; float2 velocityTilePixelSize;
 float unk9; float unk10; float2 screenPixelSize;
};
float4 main(float4 screenPos : SV_Position0) : SV_Target0 {
 const float velScale = 0.1 * (INTENSITY / 100.0);
 const float maxVel = 10.0 / (LENGTH / 100.0);
 const float maxDepth = 5.0, minDepthCheck = 0.15;
 const float2 invPixelSize = 1.0 / screenPixelSize;
 float2 texCoords = invPixelSize * screenPos.xy;
 float3 blurColor = mainTexture.Load(int3(screenPos.xy,0)).xyz;
 float2 screenSpaceVel = velocityTexture.Load(int3(screenPos.xy,0)).xy * float2(-velScale,velScale);
 float velLengthMax = length(screenSpaceVel) * maxVel;
 if (velLengthMax > 1.0) screenSpaceVel /= velLengthMax;
 float depthThresh = min(maxDepth,depthTexture.Load(int3(screenPos.xy,0)).x-minDepthCheck);
 float sampleCount = max(1.0,length(screenSpaceVel / invPixelSize));
 sampleCount = sampleCount > 1.0 ? ceil(sampleCount * 0.25)*4.0 : 1.0;
 sampleCount = min(float(SAMPLES),sampleCount);
 if (sampleCount <= 1.0) return float4(blurColor,1.0);
 screenSpaceVel /= sampleCount;
 uint2 pos = uint2(screenPos.xy) + uint(unk6);
 pos = mad(pos.xx,uint2(0xf4559d5,0x2e48eddb),pos.yy);
 pos *= 1025u; pos ^= pos >> 6u; pos *= 9u; pos &= 127u;
 float2 uvNoise = -((float2(pos)/127.0-0.5)*0.75);
 texCoords += screenSpaceVel * uvNoise;
 float val=1.0, i=1.0;
 uint width,height; mainTexture.GetDimensions(width,height);
 uint dw,dh; depthTexture.GetDimensions(dw,dh);
 int2 limit=int2(min(width,dw),min(height,dh));
 [loop] while (true) {
  if (i >= sampleCount) break;
  [unroll] for(int k=0;k<4;k++) {
   texCoords += screenSpaceVel;
   int2 texPos=int2(texCoords*screenPixelSize);
   if(all(texPos>=0)&&all(texPos<limit)){
    float3 col=mainTexture.Load(int3(texPos,0)).xyz;
    float depth=depthTexture.Load(int3(texPos,0)).x;
    float weight=depthThresh<depth?1.0:0.0;
    blurColor+=col*weight;val+=weight;
   }
   i++;
  }
 }
 return float4(blurColor/val,1.0);
}
