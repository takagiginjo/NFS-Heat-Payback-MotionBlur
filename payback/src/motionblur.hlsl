// Experimental reconstruction of captured Heat PS 55409C98 (SM5).
// Preserve the native tile selection, symmetric paired taps and depth/velocity
// weighting. This is a reconstruction, not byte-identical stock code.
cbuffer LiveControls : register(b13) {
 float4 controls; // intensity, length, samples, rejection
 float4 renderer; // x: Remake mode, y: silhouette protection, z: bright-trail protection
};
#define INTENSITY controls.x
#define LENGTH controls.y
#define SAMPLES controls.z
#define REJECTION controls.w
#define SILHOUETTE renderer.y
#define BRIGHT_TRAILS renderer.z
#define HEADLIGHT_TRAILS renderer.w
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
 float keep=1.0-max(depthEdge*0.75,motionEdge*0.85);
 return lerp(1.0,max(0.005,keep*keep),saturate(REJECTION/100.0));
}
// Experimental sample protection, not a semantic vehicle or reflection mask.
// Target background spill into slower foreground pixels and isolated bright
// taps with differing motion; keep same-surface moving wheel samples eligible.
float ProtectionWeight(float2 p,float centerDepth,float2 centerVelocity,float3 center,float3 tapColor){
 if(SILHOUETTE<=0.0&&BRIGHT_TRAILS<=0.0)return 1.0;
 uint dw,dh,vw,vh;Depth.GetDimensions(dw,dh);Velocity.GetDimensions(vw,vh);
 int2 q=int2(p.x*horizontalScale,p.y);
 if(any(q<0)||any(q>=int2(min(dw,vw),min(dh,vh))))return 1.0;
 float d=Depth.Load(int3(q,0)).x;
 float2 v=Velocity.Load(int3(q,0)).xy*localVelocityScale*screenSize*float2(0.25,-0.25);
 float centerSpeed=length(centerVelocity),tapSpeed=length(v);
 float depthEdge=smoothstep(0.025,0.15,abs(d-centerDepth)/max(0.1,max(abs(d),abs(centerDepth))));
 float motionEdge=smoothstep(0.25,0.8,length(v-centerVelocity)/max(2.0,max(centerSpeed,tapSpeed)));
 float slowCenter=smoothstep(0.1,0.65,(tapSpeed-centerSpeed)/max(2.0,tapSpeed));
 float silhouette=depthEdge*motionEdge*slowCenter;
 float c=max(0.0,dot(center,float3(0.2126,0.7152,0.0722)));
 float t=max(0.0,dot(tapColor,float3(0.2126,0.7152,0.0722)));
 float contrast=smoothstep(0.35,0.8,max(0.0,t-c)/max(0.05,max(t,c)));
 // Only reject brighter, motion-disagreeing samples; do not darken entire
 // reflection surfaces or suppress all blur around the player vehicle.
 float bright=contrast*motionEdge;
 return max(0.01,(1.0-saturate(SILHOUETTE/100.0)*silhouette)*(1.0-saturate(BRIGHT_TRAILS/100.0)*bright));
}
// Port of Shader-References/FF7-Remake-DX11/blur.hlsl
// Source blob ce2e16463111f89def9232f49b80b4b7439f67e5.
// Heat has different bindings and depth encoding. Use local native velocity,
// not UE's UNORM decoder, and manual bilinear loads (no new sampler binding).
float3 RemakeColor(float2 p, int2 hi) {
 float2 q=p-0.5;
 int2 b=int2(floor(q)); float2 f=frac(q);
 float3 c00=Color.Load(int3(clamp(b,int2(0,0),hi),0)).rgb;
 float3 c10=Color.Load(int3(clamp(b+int2(1,0),int2(0,0),hi),0)).rgb;
 float3 c01=Color.Load(int3(clamp(b+int2(0,1),int2(0,0),hi),0)).rgb;
 float3 c11=Color.Load(int3(clamp(b+int2(1,1),int2(0,0),hi),0)).rgb;
 return lerp(lerp(c00,c10,f.x),lerp(c01,c11,f.x),f.y);
}
float RemakeNoise(float2 p,float frame) {
 return frac(52.9829189*frac(dot(floor(p)+frame*5.588238,float2(0.06711056,0.00583715))));
}
// Projected lights do not own their motion vectors: the road moves beneath
// the beam. Reject incoming bright outliers independently of motion mismatch.
float HeadlightWeight(float3 center,float3 tap) {
 float c=max(0.0,dot(center,float3(0.2126,0.7152,0.0722)));
 float t=max(0.0,dot(tap,float3(0.2126,0.7152,0.0722)));
 float contrast=max(0.0,t-c)/max(0.025,c);
 float bright=smoothstep(0.35,2.0,contrast)*smoothstep(0.025,0.15,t-c);
 return lerp(1.0,0.01,saturate(HEADLIGHT_TRAILS/100.0)*bright);
}
float4 RemakeBlur(float2 p,float3 center) {
 uint cw,ch,dw,dh,vw,vh;
 Color.GetDimensions(cw,ch);Depth.GetDimensions(dw,dh);Velocity.GetDimensions(vw,vh);
 if(min(min(cw,ch),min(min(dw,dh),min(vw,vh)))==0)return float4(center,1);
 int2 hi=int2(cw,ch)-1;
 int2 local=clamp(int2(p.x*horizontalScale,p.y),int2(0,0),int2(vw,vh)-1);
 float2 raw=Velocity.Load(int3(local,0)).xy;
 float2 v=raw*localVelocityScale*screenSize*float2(0.25,-0.25);
#if ALTERNATE
 float2 invSize=1.0/max(float2(vw,vh),1.0);
 float2 radial=radialParameters.xy-float2(local)*invSize;
 radial.y*=invSize.x*float(vh);
 float radius=length(radial);
 float radialAmount=saturate((radius-radialParameters.w)*radialParameters.z);
 v=(raw*localVelocityScale*float2(0.5,-0.5)+radial*(radialAmount/max(radius,1e-8)))*screenSize*0.5;
#endif
 // Match Heat's radius units: total centered shutter span = twice radius.
 float2 delta=v*(2.0*INTENSITY/100.0);
 float cap=4.0*float(tileSize)*(LENGTH/100.0);
 float len=length(delta);
 if(!all(isfinite(delta))||!isfinite(len)||len<1.0)return float4(center,1);
 delta*=min(1.0,cap/max(len,1e-6));
 if(length(delta)<1.0)return float4(center,1);
 int n=clamp(int(SAMPLES),4,64);
 float jitter=RemakeNoise(p,float(noiseSeed&1023u))-0.5;
 int2 dp=clamp(int2(p.x*horizontalScale,p.y),int2(0,0),int2(dw,dh)-1);
 float d0=Depth.Load(int3(dp,0)).x;
 float3 sum=0;float weight=0;float nominal=0;
 float rejection=saturate(REJECTION/100.0);
 float2 rawCenter=raw*localVelocityScale*screenSize*float2(0.25,-0.25);
 [loop] for(int i=0;i<n;i++){
  float t=(float(i)+0.5+jitter)/float(n)-0.5;
  float2 tap=clamp(p+delta*t,float2(0.5,0.5),float2(cw,ch)-0.5);
  float shutter=lerp(1.0,0.55+0.45*cos(3.14159265*t),rejection);
  nominal+=shutter;
  float w=shutter;
  float boundary=0.0;
  [branch] if(REJECTION>0.0){
   int2 q=clamp(int2(tap.x*horizontalScale,tap.y),int2(0,0),int2(dw,dh)-1);
   float d=Depth.Load(int3(q,0)).x;
   // Heat depth units are not UE centimetres. Use symmetric relative depth
   // separation until foreground direction/linearization is verified.
   float edge=smoothstep(0.08,0.4,abs(d-d0)/max(0.1,max(abs(d),abs(d0))));
   int2 vq=clamp(int2(tap.x*horizontalScale,tap.y),int2(0,0),int2(vw,vh)-1);
   float2 neighbor=Velocity.Load(int3(vq,0)).xy*localVelocityScale*screenSize*float2(0.25,-0.25);
   float mvEdge=smoothstep(0.30,0.95,length(neighbor-rawCenter)/max(2.0,max(length(neighbor),length(rawCenter))));
   boundary=max(edge*0.75,mvEdge*0.85);
   float keep=1.0-boundary;
   w*=lerp(1.0,max(0.005,keep*keep),rejection);
  }
  float3 linearColor=RemakeColor(tap,hi);
  float3 pointColor=Color.Load(int3(clamp(int2(tap),int2(0,0),hi),0)).rgb;
  [branch] if(SILHOUETTE>0.0||BRIGHT_TRAILS>0.0)w*=ProtectionWeight(tap,d0,rawCenter,center,pointColor);
  float3 sampleColor=lerp(linearColor,pointColor,rejection*smoothstep(0.15,0.65,boundary));
  [branch] if(HEADLIGHT_TRAILS>0.0) w*=HeadlightWeight(center,sampleColor);
  sum+=sampleColor*w;weight+=w;
 }
 float3 filtered=weight>1e-5?sum/weight:center;
 float protection=max(rejection,saturate(max(HEADLIGHT_TRAILS,max(SILHOUETTE,BRIGHT_TRAILS))/100.0));
 float coverage=lerp(1.0,saturate(weight/max(2.0,nominal*0.30)),protection);
 return float4(lerp(center,filtered,coverage),1);
}
float4 main(float4 position:SV_Position0):SV_Target0 {
 float2 p=position.xy;
 float3 center=Color.Load(int3(int2(p),0)).rgb;
 if(INTENSITY==0 || tileSize==0 || any(screenSize<=0.0)) return float4(center,1);
 [branch] if(renderer.x>0.5 && mode==0) return RemakeBlur(p,center);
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
  if(va){float3 col=Color.Load(int3(int2(a),0)).rgb;[branch] if(SILHOUETTE>0.0||BRIGHT_TRAILS>0.0)wa*=ProtectionWeight(a,centerDepth,rawCenterVelocity,center,col);sum+=col*wa;totalWeight+=wa;totalValid+=1.0;nativeSum+=col*oldWa;nativeWeight+=oldWa;}
  if(vb){float3 col=Color.Load(int3(int2(b),0)).rgb;[branch] if(SILHOUETTE>0.0||BRIGHT_TRAILS>0.0)wb*=ProtectionWeight(b,centerDepth,rawCenterVelocity,center,col);sum+=col*wb;totalWeight+=wb;totalValid+=1.0;nativeSum+=col*oldWb;nativeWeight+=oldWb;}
 }
 float inv=1.0/max(totalValid,0.00001);
 float3 result=center*(1.0-totalWeight*inv)+sum*inv;
 [branch] if((REJECTION>0.0||SILHOUETTE>0.0||BRIGHT_TRAILS>0.0) && nativeWeight>1e-5) {
  float3 filtered=totalWeight>1e-5?sum/max(totalWeight,1e-5):nativeSum/nativeWeight;
  float blurCoverage=saturate(nativeWeight*inv)*lerp(1.0,saturate(totalWeight/max(1e-5,nativeWeight*0.30)),saturate(max(REJECTION,max(SILHOUETTE,BRIGHT_TRAILS))/100.0));
  result=lerp(center,filtered,blurCoverage);
 }
 if(mode==3) result*=flat?float3(0.239294,1,0.239294):float3(1,0.239294,0);
 return float4(result,1);
}
