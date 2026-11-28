// Experimental reconstruction of captured Heat PS 55409C98 (SM5).
// Preserve the native tile selection, symmetric paired taps and depth/velocity
// weighting. This is a reconstruction, not byte-identical stock code.
cbuffer LiveControls : register(b13) {
 float4 controls; // intensity, length, samples, rejection
};
#define INTENSITY controls.x
#define LENGTH controls.y
#define SAMPLES controls.z
#define REJECTION controls.w
#ifndef ALTERNATE
#define ALTERNATE 0
#endif
Texture2D<float4> Depth : register(t0);
Texture2D<float4> Color : register(t1);
Texture2D<float4> Velocity : register(t2);
Texture2D<float4> Tiles : register(t3);
Texture2D<float4> VelocityDepth : register(t4);
cbuffer Native : register(b0) {
 uint maxSamples, tileSize, mode; float localVelocityScale;
 float tapDensity, flatThreshold; uint noiseSeed; int depthShift;
 float2 velocitySize, tileDimensions;
 float unknown, horizontalScale; float2 screenSize;
#if ALTERNATE
 float4 radialParameters; // CB0[4], native alternate variant
#endif
};
float3 Palette(float v) {
 float3 q=max(0.0,(0.733333-abs(v-float3(1.0,0.5,0.0)))*1.363636);
 return q*q*(3.0-2.0*q);
}
float2 TileNoise(float2 pixel) {
 if(mode!=0) return 0.0;
 uint2 p=uint2(pixel)+noiseSeed;
 p=p.xx*uint2(0x0f4559d5,0x2e48eddb)+p.yy;
 p*=1025u;p^=p>>6u;p*=9u;p&=127u;
 return -(float2(p)/127.0-0.5)*0.75;
}
bool Inside(float2 p) { return all(p>=0.0)&&all(p<screenSize); }
float NativeWeight(float2 vd,float centerDepth,float centerLen,float distancePixels,float scale,float cap) {
 float d=vd.y-centerDepth;
 float2 depthWeight=saturate(float2(d,-d)+0.5);
 float neighborLen=min(max(vd.x,0.0)*scale,cap);
 return dot(depthWeight,saturate(float2(centerLen,neighborLen)-max(distancePixels-1.0,0.0)));
}
// Reject only where depth AND motion disagree; preserve the native blur
// contribution by redistributing accepted sample weights.
float RejectTap(float2 p, float centerDepth, float2 centerVelocity, float cap, float scale) {
 uint dw,dh,vw,vh;
 Depth.GetDimensions(dw,dh); Velocity.GetDimensions(vw,vh);
 int2 q=int2(p.x*horizontalScale,p.y);
 if(any(q<0)||any(q>=int2(min(dw,vw),min(dh,vh)))) return 1.0;
 float d=Depth.Load(int3(q,0)).x;
 float2 v=Velocity.Load(int3(q,0)).xy*localVelocityScale*screenSize*float2(0.25,-0.25);
 float depthDelta=abs(d-centerDepth)/max(0.1,max(abs(d),abs(centerDepth)));
 float depthEdge=smoothstep(0.08,0.4,depthDelta);
 float motionDelta=length(v-centerVelocity)/max(2.0,max(length(v),length(centerVelocity)));
 float motionEdge=smoothstep(0.35,0.9,motionDelta);
 return 1.0-0.9*saturate(REJECTION/100.0)*depthEdge*motionEdge;
}
float4 main(float4 position:SV_Position0):SV_Target0 {
 float2 p=position.xy;
 float3 center=Color.Load(int3(int2(p),0)).rgb;
 if(INTENSITY==0 || tileSize==0 || any(screenSize<=0.0)) return float4(center,1);
 float2 tileCoord=p/float(tileSize)+TileNoise(p);
 tileCoord.x*=horizontalScale;
 float4 tile=Tiles.Load(int3(int2(clamp(tileCoord,0.0,max(tileDimensions-1.0,0.0))),0));
 if(mode==1) return float4(Palette(saturate(tile.z*100.0)),1);
 // The original local velocity path clamps magnitude to twice the tile size.
 // Use the same scale as a tunable radius ceiling; never extend beyond the
 // requested length cap even at high intensity.
 float cap=2.0*float(tileSize)*(LENGTH/100.0);
 float requested=INTENSITY/100.0;
 float originalSpan=max(tile.w,length(tile.xy));
 float scale=min(requested,cap/max(originalSpan,1e-6));
 tile.xy*=scale;tile.w*=scale;
 if(tile.w<=1.0) return float4(center*(mode==3?float3(0,0.239294,1):float3(1,1,1)),1);
 uint count=min(uint(SAMPLES),max(2u,2u*uint(max(0.0,tile.w*tapDensity))));
 count=max(2u,count&~1u);
 if(mode==2) return float4(Palette(float(count)/max(1.0,float(SAMPLES))),1);
 float2 parity=float2(uint2(p+float2(1,0))&1u);
 float jitter=(parity.x*0.5-0.25)*(parity.y*2.0-1.0);
 float reciprocal=1.0/(float(count)+1.0);
 float2 step=tile.xy*(2.0*reciprocal);
 float2 origin=p+tile.xy*((jitter+1.0)*2.0*reciprocal-1.0);
 bool flat=tile.z<flatThreshold*0.0025;
 int2 local=int2(p.x*horizontalScale,p.y);
 float centerDepth=Depth.Load(int3(local,0)).x;
 float2 v=Velocity.Load(int3(local,0)).xy*localVelocityScale*screenSize*float2(0.25,-0.25);
 #if ALTERNATE
 uint vw,vh; Velocity.GetDimensions(vw,vh);
 float2 invSize=1.0/max(float2(vw,vh),1.0);
 float2 radial=radialParameters.xy-float2(local)*invSize;
 radial.y*=invSize.x*float(vh);
 float radius=length(radial);
 float radialAmount=saturate((radius-radialParameters.w)*radialParameters.z);
 float2 nativeVel=Velocity.Load(int3(local,0)).xy*localVelocityScale*float2(0.5,-0.5);
 nativeVel+=radial*(radialAmount/max(radius,1e-8));
 v=nativeVel*screenSize*0.5;
#endif
 float centerLen=min(cap,length(v)*scale);
 float2 rawCenterVelocity=Velocity.Load(int3(local,0)).xy*localVelocityScale*screenSize*float2(0.25,-0.25);
 float pixelStep=tile.w*reciprocal*2.0;
 uint halfCount=count/2;
 float3 sum=0;
 float totalValid=0,totalWeight=0,nativeWeight=0;
 float3 nativeSum=0;
 [loop] for(uint j=0;j<halfCount;++j) {
  float hi=float(halfCount+j),lo=float(halfCount-j-1);
  float2 a=origin+hi*step,b=origin+lo*step;
  bool va=Inside(a),vb=Inside(b);
  float wa=1.0,wb=1.0;
  if(!flat) {
   int2 ia=int2(a.x*horizontalScale,a.y)>>depthShift;
   int2 ib=int2(b.x*horizontalScale,b.y)>>depthShift;
   float2 da=VelocityDepth.Load(int3(ia,0)).xy;
   float2 db=VelocityDepth.Load(int3(ib,0)).xy;
   wa=NativeWeight(da,centerDepth,centerLen,abs(lo-(float(halfCount)-0.5))*pixelStep,scale,cap);
   wb=NativeWeight(db,centerDepth,centerLen,abs(hi-(float(halfCount)-0.5))*pixelStep,scale,cap);
   // Preserve the stock pair-selection rule, before viewport rejection.
   bool lowerVelocity=da.x<db.x, nearerB=db.y<da.y;
   float first=lowerVelocity&&nearerB?wb:wa;
   float second=lowerVelocity||nearerB?wb:wa;
   wa=first;wb=second;
  }
  float oldWa=wa,oldWb=wb;
  [branch] if(REJECTION>0.0) {
   if(va) wa*=RejectTap(a,centerDepth,rawCenterVelocity,cap,scale);
   if(vb) wb*=RejectTap(b,centerDepth,rawCenterVelocity,cap,scale);
  }
  if(va){float3 col=Color.Load(int3(int2(a),0)).rgb;sum+=col*wa;totalWeight+=wa;totalValid+=1.0;nativeSum+=col*oldWa;nativeWeight+=oldWa;}
  if(vb){float3 col=Color.Load(int3(int2(b),0)).rgb;sum+=col*wb;totalWeight+=wb;totalValid+=1.0;nativeSum+=col*oldWb;nativeWeight+=oldWb;}
 }
 float inv=1.0/max(totalValid,0.00001);
 float3 result=center*(1.0-totalWeight*inv)+sum*inv;
 [branch] if(REJECTION>0.0 && nativeWeight>1e-5) {
  float3 filtered=totalWeight>1e-5?sum/max(totalWeight,1e-5):nativeSum/nativeWeight;
  float blurCoverage=saturate(nativeWeight*inv);
  result=lerp(center,filtered,blurCoverage);
 }
 if(mode==3) result*=flat?float3(0.239294,1,0.239294):float3(1,0.239294,0);
 return float4(result,1);
}
