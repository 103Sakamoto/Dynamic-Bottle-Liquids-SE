// Skyrim lighting constants; simulation uses unscaled mesh coordinates.
#ifdef DBL_VERTEX
cbuffer NativeFog:register(b0){float4 FogParam:packoffset(c1);float4 FogNearColor:packoffset(c2);float4 FogFarColor:packoffset(c3);};
cbuffer NativeGeometry : register(b2) { row_major float3x4 World; };
cbuffer NativeFrame : register(b12) { row_major float3x3 ViewRotation : packoffset(c0); row_major float4x4 ViewProj : packoffset(c8); };
cbuffer NativeUV : register(b1) { float4 TexcoordOffset : packoffset(c2); };
#else
#include "RefractionCamera.hlsli"
cbuffer SceneMaterial : register(b1) { float4 EnvironmentData : packoffset(c2); };
cbuffer SceneLighting : register(b2) {
    float3 LightDirection : packoffset(c0);
    float3 LightColor : packoffset(c1);
    float4 MaterialData : packoffset(c3);
    float4 NativeShadowChannel : packoffset(c2);
    row_major float3x4 Ambient : packoffset(c11);
    float4 LightPositions[7] : packoffset(c15);
    float4 LightColors[7] : packoffset(c22);
    float2 LightCounts : packoffset(c29);
};
TextureCube<float4> Environment : register(t4);
SamplerState EnvironmentSampler : register(s4);
Texture2D<float4> NativeLiquidGlow : register(t3);
Texture2D<float4> SurfaceBase : register(t0);
Texture2D<float4> SurfaceNormal : register(t1);
Texture2D<float4> InventoryGlassBase : register(t10);
SamplerState BaseSampler : register(s0);
SamplerState NormalSampler : register(s1);
// Test53: reflection-only controls. Evolution weights are supplied per bottle.
Texture2D<float4> RippleSlopes : register(t13);
SamplerState RippleSampler : register(s13);
Texture2D<float> SceneDepth : register(t14);
Texture2D<float4> SceneColor : register(t15);
SamplerState SceneSampler : register(s15);
cbuffer FittingGeometry:register(b8){row_major float3x4 DonorWorld;};
cbuffer FittingLighting:register(b7){float4 DonorChannel:packoffset(c2);float4 DonorPosition:packoffset(c15);float4 DonorColor:packoffset(c22);float2 DonorCounts:packoffset(c29);};
Texture2D<float4> SunShadowMask : register(t38);
#endif
cbuffer Bottle : register(b10) {
    float4 Eye, Plane, Wave, Detail, LiquidColor, GlassColor;
    float4 Rings[16];
    float4 Bounds; // bottom, top, maximum radius, ring count
    float4 Refraction; // mode (5 for inventory), target width/height, glass pixel offset
    float4 Viewport; // origin and extent in target pixels
    float4 BubbleInfo; // active motion bubbles, maximum 64
    float4 Bubbles[64]; // local center and radius
    float4 WetInfo;
    float4 WetFilm[64];
    float4 CavityPlanes[16]; // xy support coefficients, [0].z bound scale, [0].w count
    float4 SurfaceBubbles[64];
    float4 SurfacePop[16];
    float4 TunedModes[3];
    float4 TunedInfo;
    float4 RippleWeights; // cos/sin pairs at 3 Hz and 4.11 Hz, simulation time
    float4 EffectWeights[5];
    float4 Appearance; // shell or native front-glass opacity, liquid-only proxy, liquid alpha override, disable liquid refraction
    float4 ViscousSurface; // meniscus deltas, liquid muddiness
    float4 AuthoredSpec; // native specular RGB times strength, exponent
    float4 LiquidMaterial; // glass flags (skip wear=1, neutral=2, clear preview=4, separate glass texture=8), texture strength, height, liquid texture flags
    float4 LiquidTextureRect; // original diffuse atlas region: minUV, maxUV
    float4 LiquidAnimation; // live native liquid UV offset.xy and scale.zw
    float4 LiquidEffects; // emission, extra glass refraction scale, reserved, point-light scattering reduction
    float4 LiquidIndependentAnimation; // per-geometry scroll; native UV above still restores stationary glass
    float4 LiquidTexturePlane; // smoothed bulk normal.xyz, fixed upright pivot height.w
    float4 FittingPosition; // verify fitting pose, same-bottle reflection source
    float4 FittingColor;
    float4 FittingRows[3];
    float4 EmissionColor;
    float4 TraceSettings; // sample cap, transmission mip, refraction mip, normal strength delta
    float4 VisualLight; // deltas for sunlight, point, backlight and thickness
    float4 VisualSurface; // glass highlight, liquid visibility, glass visibility, opacity override flag
    float4 RusticMapping; // original donor bottom, top, mapping enabled, reserved
};
#ifndef DBL_VERTEX
#include "CommunityLighting.hlsli"
#include "CommunityShadows.hlsli"
#include "GlassSceneColor.hlsli"
#include "SceneViewport.hlsli"
bool quadAnyPositive(float x){
    float h=x+abs(ddx_coarse(x));
    return (h+abs(ddy_coarse(h)))>0;
}
float pow5(float x){float x2=x*x;return (x2*x2)*x;}
float pow24(float x){float x2=x*x;float x4=x2*x2;float x8=x4*x4;return x8*x8*x8;}
float pow48(float x){float x24=pow24(x);return x24*x24;}
#ifdef DBL_FORWARD
cbuffer ForwardDownsampleBounds : register(b13) { int4 DownsampledTexels; };
#endif
#endif
float effectWeight(int i){return EffectWeights[i/4][i%4];}
#ifndef DBL_VERTEX
float3 safeNormalize(float3 v,float3 fallback=float3(0,0,1)){
    float len2=dot(v,v);
    return len2>1e-12?v*rsqrt(len2):fallback;
}
// A liquid-attached volume pattern, independent of the shell UVs. Inverse of
// the shortest rotation from bottle Z to the simulated surface normal.
float3 liquidTexturePosition(float3 q) {
    bool bulk=(((uint)round(LiquidMaterial.w)&16)!=0);
    float3 n=safeNormalize(bulk?LiquidTexturePlane.xyz:Plane.xyz);
    float3 x,y;
    if(n.z>-.9999){float a=1/(1+n.z);x=float3(1-n.x*n.x*a,-n.x*n.y*a,-n.x);y=float3(-n.x*n.y*a,1-n.y*n.y*a,-n.y);}
    else{x=float3(-1,0,0);y=float3(0,1,0);}
    q-=bulk?float3(0,0,LiquidTexturePlane.w):n*Plane.w;
    return float3(dot(q,x),dot(q,y),dot(q,n)+LiquidMaterial.z);
}
// Stable sampling for the bulk mapping. Sidewalls use their fixed shell point;
// the top uses the flat bulk plane, never the waved ray entry or wet thickness.
float3 liquidTextureSamplePoint(float3 shell,float3 eye,float3 dir,float3 legacy){
    if(((uint)round(LiquidMaterial.w)&16)==0)return legacy;
    float3 n=safeNormalize(LiquidTexturePlane.xyz),pivot=float3(0,0,LiquidTexturePlane.w);
    float direction=dot(dir,n);
    if(dot(shell-pivot,n)>0&&direction<-.001){
        float t=dot(pivot-eye,n)/direction;
        if(t>0)return eye+dir*t;
    }
    return shell;
}
float radius(float z);
float2 liquidChartUV(float2 chart,float4 anim,uint flags,bool rustic,float2 inset) {
    if(rustic)return frac(lerp(LiquidTextureRect.xy,LiquidTextureRect.zw,chart)*anim.zw+anim.xy);
    if((flags&1)!=0)chart=frac(chart*anim.zw+anim.xy);
    return lerp(LiquidTextureRect.xy+inset,LiquidTextureRect.zw-inset,chart);
}
float3 texturedLiquidColor(float3 q,float lod,float surfaceDepth,out float3 emissionPattern,float axialView=0) {
    bool rustic=RusticMapping.z>0;
    uint flags=(uint)round(LiquidMaterial.w);
    bool bulk=(flags&16)!=0;
    float low=rustic?RusticMapping.x:Bounds.x;
    float high=rustic?RusticMapping.y:Bounds.y;
    float span=max(.001,high-low);
    float texStrength=LiquidMaterial.y*effectWeight(12);
    float strength=smoothstep(0,.12*span,surfaceDepth);
    if(strength<=0||(texStrength<=0&&EmissionColor.w<=1.5)){
        emissionPattern=LiquidColor.rgb;
        return LiquidColor.rgb;
    }
    float3 local=liquidTexturePosition(q);
    float sectionRadius=radius(clamp(q.z,Bounds.x,Bounds.y));
    float radial=length(local.xy)/max(.001,sectionRadius);
    float planarWeight=max(smoothstep(.30,.78,axialView),1-smoothstep(.12,.55,radial));
    float4 anim=(flags&8)!=0?LiquidIndependentAnimation:LiquidAnimation;
    float2 inset=0;
    if(!rustic){
        uint w,h;SurfaceBase.GetDimensions(w,h);
        float2 size=max(float2(w,h),1);
        float2 region=LiquidTextureRect.zw-LiquidTextureRect.xy;
        lod=clamp(lod+log2(max(1,max(region.x*w,region.y*h))/512),0,
                  max(0,log2(max(1,min(region.x*w,region.y*h)/4))));
        inset=min(exp2(lod)/size,region*.25);
    }
    // Smoothly converge distant/coarse-mip bottles to the single planar chart so
    // distant shelves skip cylindrical atan2 + dual SampleLevel fetches with zero hue shift.
    planarWeight=lerp(planarWeight,1.0,smoothstep(3.25,4.75,lod));
    // Blend the sampled textures so angular wrap never interpolates across
    // atlas tiles. Skip the other projection at either end of the blend.
    float2 cylindricalUV=0,planarUV=0;
    float3 cylindrical=0,planar=0;
    [branch]if(planarWeight<.999){
        float height=local.z+(bulk?LiquidTexturePlane.w:Plane.w)-LiquidMaterial.z;
        float2 chart=float2(.5+atan2(local.y,local.x)/6.2831853,1-saturate((height-low)/span));
        cylindricalUV=liquidChartUV(chart,anim,flags,rustic,inset);
        if(texStrength>0)cylindrical=SurfaceBase.SampleLevel(BaseSampler,cylindricalUV,lod).rgb;
    }
    [branch]if(planarWeight>.001){
        float3 center=float3(0,0,(Bounds.x+Bounds.y)*.5);
        float halfHeight=(Bounds.y-Bounds.x)*.5;
        float extent=max(.001,length(float2(Bounds.z,halfHeight)));
        float2 chart=saturate(.5+(local.xy-liquidTexturePosition(center).xy)*float2(.5,-.5)/extent);
        planarUV=liquidChartUV(chart,anim,flags,rustic,inset);
        if(texStrength>0)planar=SurfaceBase.SampleLevel(BaseSampler,planarUV,lod).rgb;
    }
    float3 tint=LiquidColor.rgb;
    if(texStrength>0){
        float3 pattern=lerp(cylindrical,planar,planarWeight);
        const float3 luminance=float3(.2126,.7152,.0722);
        float3 hue=LiquidColor.rgb/max(max(LiquidColor.r,LiquidColor.g),max(LiquidColor.b,.0001));
        if(rustic)pattern=hue*dot(pattern,luminance);
        else if((flags&2)!=0)pattern*=LiquidColor.rgb;
        tint=lerp(LiquidColor.rgb,pattern,texStrength*strength);
    }
    emissionPattern=tint;
    if(EmissionColor.w>1.5){
        const float3 luminance=float3(.2126,.7152,.0722);
        float3 hue=LiquidColor.rgb/max(max(LiquidColor.r,LiquidColor.g),max(LiquidColor.b,.0001));
        float3 cylinderGlow=0,planeGlow=0;
        [branch]if(planarWeight<.999)cylinderGlow=NativeLiquidGlow.SampleLevel(BaseSampler,cylindricalUV,lod).rgb;
        [branch]if(planarWeight>.001)planeGlow=NativeLiquidGlow.SampleLevel(BaseSampler,planarUV,lod).rgb;
        float3 glow=lerp(cylinderGlow,planeGlow,planarWeight);
        if(rustic)glow=hue*dot(glow,luminance);
        emissionPattern=lerp(LiquidColor.rgb,glow,strength);
    }
    return tint;
}
#endif
struct Vertex { float4 position : POSITION; float4 normal : NORMAL; float2 uv:TEXCOORD0; float4 tangent:TANGENT; };
#ifndef DBL_VERTEX
static float RefractionDepthSign=1;
float orderedSceneDepth(float z){return z*RefractionDepthSign;}
#endif
struct Pixel { float4 fog:COLOR1; float4 position : SV_POSITION; float3 local : TEXCOORD0; nointerpolation float3 localEye : TEXCOORD1; float3 world : TEXCOORD2; nointerpolation float3x3 basis : TEXCOORD3; float3 normal : TEXCOORD6; float2 uv:TEXCOORD7; float3 tangent:TEXCOORD8; float3 bitangent:TEXCOORD9; nointerpolation float3x3 viewBasis:TEXCOORD10; nointerpolation float4 clipOrigin:TEXCOORD13; nointerpolation float4 clipX:TEXCOORD14; nointerpolation float4 clipY:TEXCOORD15; nointerpolation float4 clipZ:TEXCOORD16; float4 sceneFog:COLOR2; nointerpolation float fogFade:TEXCOORD17; };
#ifdef DBL_VERTEX
Pixel VSMain(Vertex v) {
    Pixel o; o.local=v.position.xyz; o.normal=v.normal.xyz*2-1;
    o.uv=v.uv*TexcoordOffset.zw+TexcoordOffset.xy; o.tangent=float3(v.position.w,v.normal.w*2-1,v.tangent.w*2-1);o.bitangent=v.tangent.xyz*2-1;
    o.position=mul(ViewProj,float4(mul(World,float4(v.position.xyz,1)),1));
    // Both captured Skyrim paths upload camera-relative World matrices. Invert
    // that draw's uniform-scale rotation/translation, never the player camera.
    float3x3 basis=(float3x3)World;
    o.basis=basis; o.world=mul(World,float4(v.position.xyz,1));
    o.viewBasis=mul(ViewRotation,basis);
    o.clipOrigin=mul(ViewProj,float4(World[0].w,World[1].w,World[2].w,1));
    o.clipX=mul(ViewProj,float4(World[0].x,World[1].x,World[2].x,0));
    o.clipY=mul(ViewProj,float4(World[0].y,World[1].y,World[2].y,0));
    o.clipZ=mul(ViewProj,float4(World[0].z,World[1].z,World[2].z,0));
    float3 translation=float3(World[0].w,World[1].w,World[2].w);
    o.localEye=-mul(translation,basis)/max(dot(basis[0],basis[0]),1e-8);
    o.fog=0;
    o.sceneFog=0;
    o.fogFade=FogNearColor.w;
    if(FogParam.y>0 && FogParam.w>0){
        float power=max(FogParam.z,.0001);
        float cap=saturate(FogParam.w);
        float f=min(cap,pow(saturate(length(o.world)*FogParam.y-FogParam.x),power));
        o.fog=float4(lerp(FogNearColor.rgb,FogFarColor.rgb,f),f);
        // Match the forward fog metric in standard clip space. A reverse-Z
        // perspective has a positive clip Z intercept relative to clip W.
        float4 z=ViewProj[2],w=ViewProj[3];
        bool reverseDepth=z.w*dot(w.xyz,w.xyz)>w.w*dot(z.xyz,w.xyz);
        float3 fogClip=float3(o.position.xy,reverseDepth?o.position.w-o.position.z:o.position.z);
        float sceneF=min(cap,pow(saturate(length(fogClip)*FogParam.y-FogParam.x),power));
        o.sceneFog=float4(lerp(FogNearColor.rgb,FogFarColor.rgb,sceneF),sceneF);
    }
    return o;
}
#else
// Only called after the visible surface hit has been solved, never in tracing.
float3 rippleReflectionNormal(float3 hit,float3 normal,float coverage){
    float3 up=safeNormalize(Plane.xyz);
    float3 tangent=safeNormalize(cross(abs(up.z)<.95?float3(0,0,1):float3(0,1,0),up),float3(1,0,0));
    float3 bitangent=cross(up,tangent);
    float2 uv=float2(dot(hit,tangent),dot(hit,bitangent))/72.0;
    float2 dx=ddx(uv),dy=ddy(uv);
    float footprint=max(length(dx),length(dy));
    float energy=saturate((abs(Wave.x)+abs(Detail.x)+abs(Wave.w))/max(Bounds.z*.15,.001));
    float strength=energy*(1-smoothstep(.025,.12,footprint));
    [branch]if(coverage<=0||strength<=.00001)return normal;
    float lod=max(0,log2(max(footprint*128,1)));
    // Fixed surface coordinates: only the mixture changes, never the UVs.
    float4 first=RippleSlopes.SampleLevel(RippleSampler,uv,lod);
    float4 second=RippleSlopes.SampleLevel(RippleSampler,float2(-uv.y,uv.x)*1.73+.37,lod+.791);
    float2 a=first.rg*RippleWeights.x+first.ba*RippleWeights.y;
    float2 b=second.rg*RippleWeights.z+second.ba*RippleWeights.w;
    float2 slope=a*.65+float2(b.y,-b.x)*.35;
    return safeNormalize(normal+strength*(tangent*slope.x+bitangent*slope.y),normal);
}
float radius(float z) {
    // Fallout LiquidCore: at most four comparisons for 2..16 sorted rings.
    int last=(int)Bounds.w-1;
    if(z<Rings[0].x || z>Rings[last].x)return 0;

    int lo=1,hi=last;
    [unroll]for(int search=0;search<4;++search){
        if(lo<hi){int mid=(lo+hi)>>1;if(z>Rings[mid].x)lo=mid+1;else hi=mid;}
    }
    return lerp(Rings[lo-1].y,Rings[lo].y,saturate((z-Rings[lo-1].x)/max(Rings[lo].x-Rings[lo-1].x,.0001)));
}
float2 sectionGradient(float2 p){
    if(CavityPlanes[0].w<3){
        if(CavityPlanes[0].w>1.5){
            float2 q=float2(dot(p,CavityPlanes[0].xy),dot(p,CavityPlanes[1].xy));
            float invLen=rsqrt(max(dot(q,q),1e-24));
            return (q.x*CavityPlanes[0].xy+q.y*CavityPlanes[1].xy)*invLen;
        }
        return normalize(p+float2(1e-12,0));
    }
    float best=-1e30;float2 result=float2(1,0);
    [branch]if(CavityPlanes[1].w>.5 && CavityPlanes[0].w==16){
        [unroll]for(int j=0;j<8;++j){
            float d=dot(p,CavityPlanes[j].xy);
            float ad=abs(d);
            if(ad>best){best=ad;result=d>=0?CavityPlanes[j].xy:-CavityPlanes[j].xy;}
        }
        return result;
    }
    [loop]for(int i=0;i<(int)CavityPlanes[0].w;++i){
        float d=dot(p,CavityPlanes[i].xy);
        if(d>best){best=d;result=CavityPlanes[i].xy;}
    }
    return result;
}
float crossSection(float2 p){
    [branch]if(CavityPlanes[0].w<3){
        [branch]if(CavityPlanes[0].w>1.5)
            return length(float2(dot(p,CavityPlanes[0].xy),dot(p,CavityPlanes[1].xy)));
        return length(p);
    }
    float support=-1e30;
    // Centrally symmetric polygons satisfy max(dot(p,n), dot(p,-n)) == abs(dot(p,n)),
    // halving the dot products without changing the geometry.
    [branch]if(CavityPlanes[1].w>.5){
        [branch]if(CavityPlanes[0].w==16){
            [unroll]for(int j=0;j<8;++j)support=max(support,abs(dot(p,CavityPlanes[j].xy)));
            return support;
        }
        const int halfCount=(int)CavityPlanes[0].w>>1;
        [loop]for(int i=0;i<halfCount;++i)support=max(support,abs(dot(p,CavityPlanes[i].xy)));
        return support;
    }
    // The current polygon profile has 16 support planes. Preserve their order
    // and dot products while removing dynamic loop/index overhead.
    [branch]if(CavityPlanes[0].w==16){
        [unroll]for(int j=0;j<16;++j)support=max(support,dot(p,CavityPlanes[j].xy));
        return support;
    }
    [loop]for(int i=0;i<(int)CavityPlanes[0].w;++i)support=max(support,dot(p,CavityPlanes[i].xy));
    return support;
}
// Optical shading only. Keep crossSection(), intersections and volume geometry
// faceted, but interpolate shared vertex gradients across each polygon side.
// This is the same distinction as smooth shading on a low-poly glass shell.
float2 opticalSectionGradient(float2 p){
    int count=(int)CavityPlanes[0].w;
    if(count<3)return sectionGradient(p);
    float best=-1e30;int face=0;
    [branch]if(CavityPlanes[1].w>.5 && count==16){
        [unroll]for(int j=0;j<8;++j){
            float d=dot(p,CavityPlanes[j].xy);
            float ad=abs(d);
            if(ad>best){best=ad;face=d>=0?j:j+8;}
        }
    }else{
        [loop]for(int i=0;i<count;++i){
            float d=dot(p,CavityPlanes[i].xy);
            if(d>best){best=d;face=i;}
        }
    }
    float2 current=CavityPlanes[face].xy;
    float2 before=CavityPlanes[face==0?count-1:face-1].xy;
    float2 after=CavityPlanes[face+1==count?0:face+1].xy;
    float detA=before.x*current.y-before.y*current.x;
    float detB=current.x*after.y-current.y*after.x;
    if(abs(detA)<1e-6||abs(detB)<1e-6||best<=1e-8)return current;
    float2 a=float2(current.y-before.y,before.x-current.x)/detA;
    float2 b=float2(after.y-current.y,current.x-after.x)/detB;
    float2 edge=b-a;
    float t=saturate(dot(p/best-a,edge)/max(dot(edge,edge),1e-8));
    return lerp((before+current)*.5,(current+after)*.5,t);
}
float fieldWithRadius(float3 p,float cavity,float localRadius,bool radiusKnown) {
    float displacement;
    // Zero-wave liquid still needs the original meniscus, including refraction.
    // Skip only mathematically zero wave terms; keep the same tracing lattice.
    [branch]if(Wave.x*Detail.y==0 && Detail.x*Detail.z==0 && Wave.w==0){displacement=0;}
    else [branch]if(TunedInfo.x>0){
        float u=sin(dot(p,TunedModes[0].xyz)+TunedModes[0].w),v=sin(dot(p,TunedModes[1].xyz)+TunedModes[1].w);
        float a=Wave.x*Detail.y,b=Detail.x*Detail.z;
        displacement=a*u+b*v
            +Wave.w*sin(dot(p,TunedModes[2].xyz)+TunedModes[2].w);
    }else{
    float u=sin(dot(p.xy,float2(.8,.6))*Wave.y+Wave.z*3);
    float v=sin(dot(p,float3(-.48,.64,.6))*Wave.y*1.73-Wave.z*5.1);
    float a=Wave.x*Detail.y, b=Detail.x*Detail.z;
    displacement=a*u+b*v+.35*(abs(a)+abs(b))*u*v;
    [branch] if(Wave.w>0)displacement+=Wave.w*sin(dot(p,float3(.36,-.48,.8))*Wave.y*2.35+Wave.z*4.2+1.1);
    }
    float wall=-cavity;
    float rimHeight=.06,rimWidth=.35;
    [branch]if(ViscousSurface.x>0 || ViscousSurface.y>0){
        if(!radiusKnown)localRadius=radius(clamp(p.z,Bounds.x,Bounds.y));
        rimHeight+=min(.06*ViscousSurface.x,localRadius*.03);
        rimWidth+=min(.35*ViscousSurface.y,localRadius*.15);
    }
    rimWidth=max(rimWidth*(1+ViscousSurface.w),1e-4);
    float m=saturate(1-wall/rimWidth);
    float meniscus=rimHeight*(m*m*m);
    return dot(p,Plane.xyz)-Plane.w-displacement-meniscus;
}
float fieldFromCavity(float3 p,float cavity) {
    return fieldWithRadius(p,cavity,0,false);
}
float cavityField(float3 q);
float field(float3 p){return fieldFromCavity(p,cavityField(p));}
// Fallout wall-contact history, bilinearly interpolated with angular wrap.
float wetSample(int row,int angle){int wrapped=angle&15;return WetFilm[row*4+(wrapped>>2)][wrapped&3];}
float wetCoverage(float3 p){
    if(WetInfo.x<=0 || p.z<Bounds.x || p.z>Bounds.y)return 0;
    float radialMask=smoothstep(.7,.95,crossSection(p.xy)/max(radius(p.z),.001));
    [branch]if(radialMask<=0)return 0;
    float above=field(p);if(above<=0)return 0;
    float row=clamp((p.z-WetInfo.y)*WetInfo.z,0,15);
    float angle=(atan2(p.y,p.x)/6.283185307+1)*16;
    int r=(int)floor(row),a=(int)floor(angle);float2 f=frac(float2(angle,row));
    float wet=lerp(lerp(wetSample(r,a),wetSample(r,a+1),f.x),
        lerp(wetSample(min(r+1,15),a),wetSample(min(r+1,15),a+1),f.x),f.y);
    return saturate(wet)*radialMask*smoothstep(0,.12,above);
}
float segmentWet(float a,float b) {
    if(a<=0&&b<=0)return 1;
    if(a>0&&b>0)return 0;
    float crossing=saturate(a/(a-b));
    return a<=0?crossing:1-crossing;
}
float cavityField(float3 q) {
    float z=clamp(q.z,Bounds.x,Bounds.y);
    return max(crossSection(q.xy)-radius(z),max(Bounds.x-q.z,q.z-Bounds.y));
}
// Preserve Test79's six-point stencil. Away from the wall the meniscus is
// identically zero at all six samples, so cavity tracing can be shared.
float3 surfaceShadingNormal(float3 p){
    const float e=.025;
    bool interior=false;
    [branch]if(TunedInfo.z>0)interior=cavityField(p)<-.35*(1+ViscousSurface.y)*max(0,1+ViscousSurface.w)-e*TunedInfo.z-.0001;
    [branch]if(interior && Wave.x*Detail.y==0 && Detail.x*Detail.z==0 && Wave.w==0)
        return safeNormalize(Plane.xyz);
    float3 x=float3(e,0,0),y=float3(0,e,0),z=float3(0,0,e);
    float xp=-1e6,xm=-1e6,yp=-1e6,ym=-1e6,zp=-1e6,zm=-1e6;
    [branch]if(!interior){
        xp=cavityField(p+x);xm=cavityField(p-x);yp=cavityField(p+y);
        ym=cavityField(p-y);zp=cavityField(p+z);zm=cavityField(p-z);
    }
    return safeNormalize(float3(fieldFromCavity(p+x,xp)-fieldFromCavity(p-x,xm),
        fieldFromCavity(p+y,yp)-fieldFromCavity(p-y,ym),
        fieldFromCavity(p+z,zp)-fieldFromCavity(p-z,zm)),safeNormalize(Plane.xyz));
}
// Ported from Fallout DBL shaders/BottleLens.hlsli.
// Analytic liquid-cylinder lens. Two Snell interfaces, no marching or textures.
// Radius is the local profile radius; shoulders, caps and rectangular bottles
// remain approximations. Background distance is estimated at four radii.
bool liquidLensRay(float3 origin,float3 incident,float radius,float ior,out float3 exitPoint,out float3 outgoing) {
    exitPoint=origin;outgoing=incident;
    float a=dot(incident.xy,incident.xy);
    if(a<.04 || radius<=.001 || ior<=1.0001)return false;
    float t=-dot(origin.xy,incident.xy)/a;
    float3 closest=origin+incident*t;
    float h2=(radius*radius-dot(closest.xy,closest.xy))/a;
    if(h2<=0)return false;
    float3 entry=closest-incident*sqrt(h2);
    float3 inside=refract(incident,float3(entry.xy/radius,0),1/ior);
    float b=dot(inside.xy,inside.xy);
    if(b<1e-6)return false;
    float travel=-2*dot(entry.xy,inside.xy)/b;
    exitPoint=entry+inside*travel;
    outgoing=refract(inside,-float3(exitPoint.xy/radius,0),ior);
    if(dot(outgoing,outgoing)<.5)return false;
    return true;
}

bool liquidLensTarget(float3 origin,float3 incident,float radius,float ior,out float3 target) {
    float3 exitPoint,outgoing;
    bool valid=liquidLensRay(origin,incident,radius,ior,exitPoint,outgoing);
    target=valid?exitPoint+outgoing*(4*radius):origin;
    return valid;
}

// Reuse the profile segment along a ray and its seven-step refinements.
// The radius itself is recalculated at every point with the original formula.
// Crossing a segment forces the original binary lookup; equality selects the
// preceding segment, matching radius(). The cache is local to this ray.
float cachedRadius(float z,inout int segment){

    int last=(int)Bounds.w-1;
    if(z<Rings[0].x || z>Rings[last].x)return 0;
    [branch]if(segment<1 || z<=Rings[segment-1].x || z>Rings[segment].x){
        int lo=1,hi=last;
        [unroll]for(int search=0;search<4;++search){
            if(lo<hi){int mid=(lo+hi)>>1;if(z>Rings[mid].x)lo=mid+1;else hi=mid;}
        }
        segment=lo;
    }
    return lerp(Rings[segment-1].y,Rings[segment].y,saturate((z-Rings[segment-1].x)/max(Rings[segment].x-Rings[segment-1].x,.0001)));
}
// Reuse ring endpoints as well as their index along the colour integration ray.
// Same interpolation arithmetic and sample positions as the uncached evaluator.
float colorRadius(float z,inout int segment,inout float4 endpoints){

    int last=(int)Bounds.w-1;
    if(z<Rings[0].x || z>Rings[last].x)return 0;
    [branch]if(segment<1 || z<=endpoints.x || z>endpoints.z){
        int lo=1,hi=last;
        [unroll]for(int search=0;search<4;++search){
            if(lo<hi){int mid=(lo+hi)>>1;if(z>Rings[mid].x)lo=mid+1;else hi=mid;}
        }
        segment=lo;endpoints=float4(Rings[lo-1].xy,Rings[lo].xy);
    }
    return lerp(endpoints.y,endpoints.w,saturate((z-endpoints.x)/max(endpoints.z-endpoints.x,.0001)));
}
// Lens callers need only inside/outside, never the numeric distance.
float liquidBoundaryWithCavityRadius(float3 q,float cavity,float localRadius,bool radiusKnown){
    [branch] if(cavity>=0)return cavity;
    float plane=dot(q,Plane.xyz)-Plane.w;
    const bool hasWaves=!(Wave.x*Detail.y==0 && Detail.x*Detail.z==0 && Wave.w==0);
    const float maxRimWidth=max((.35+.35*max(ViscousSurface.y,0))*(1+ViscousSurface.w),1e-4);
    if(!hasWaves && -cavity>=maxRimWidth)return max(cavity,plane);
    float bound=(hasWaves?(1.35*(abs(Wave.x*Detail.y)+abs(Detail.x*Detail.z))+abs(Wave.w)):0)+.06*(1+ViscousSurface.x)+.001;
    [branch] if(plane < -bound)return cavity;
    [branch] if(plane > bound)return plane;
    return max(cavity,fieldWithRadius(q,cavity,localRadius,radiusKnown));
}
float liquidBoundaryWithCavity(float3 q,float cavity){
    return liquidBoundaryWithCavityRadius(q,cavity,0,false);
}
float liquidBoundary(float3 q){return liquidBoundaryWithCavity(q,cavityField(q));}
float cachedLiquidBoundary(float3 q,inout int segment,inout float4 endpoints){
    float localRadius=colorRadius(clamp(q.z,Bounds.x,Bounds.y),segment,endpoints);
    float cavity=max(crossSection(q.xy)-localRadius,max(Bounds.x-q.z,q.z-Bounds.y));
    return liquidBoundaryWithCavityRadius(q,cavity,localRadius,true);
}
// Fallout's 48..96 sample screen-size budget, adapted to Skyrim's native
// camera-relative draw. A conservative projected bounding sphere handles FOV,
// object scale and resolution without a CPU readback or per-pixel derivatives.
int colorTraceSteps(Pixel p,float sphere){
    if(BubbleInfo.z<=0 || Viewport.z<=0 || Viewport.w<=0)return 96;
    float4 center=p.clipOrigin+p.clipZ*((Bounds.x+Bounds.y)*.5);
    float wRadius=sphere*length(float3(p.clipX.w,p.clipY.w,p.clipZ.w));
    float nearW=abs(center.w)-wRadius;
    if(nearW<=.0001)return 96;
    float2 centerNdc=abs(center.xy/center.w);
    float2 extent=sphere*float2(length(float3(p.clipX.x,p.clipY.x,p.clipZ.x)),
        length(float3(p.clipX.y,p.clipY.y,p.clipZ.y)))+centerNdc*wRadius;
    const float resNorm=min(1.0,1080.0/max(Viewport.w,1.0));
    float projected=resNorm*max(Viewport.z*extent.x,Viewport.w*extent.y)/nearW;
    // Same small/full thresholds as Fallout, but gradual integer steps instead
    // of 48/72/96 tier jumps. No opacity, wave amplitude or lens fade.
    if(projected<48)return (int)round(lerp(24,48,smoothstep(12,48,projected)));
    return (int)round(lerp(48,96,smoothstep(48,128,projected)));
}
void traceRange(float3 origin,float3 direction,float nearT,float farT,int steps,out int first,out int last){
    first=0;last=steps;
    float stepSize=(farT-nearT)/steps;
    if(stepSize<=1e-8)return;
    float radius=Bounds.z*max(1,CavityPlanes[0].z);
    float3 low=float3(-radius,-radius,Bounds.x),high=float3(radius,radius,Bounds.y);
    float enter=nearT,leave=farT;
    [unroll]for(int axis=0;axis<3;++axis){
        if(abs(direction[axis])<1e-8){if(origin[axis]<low[axis]||origin[axis]>high[axis]){last=0;return;}}
        else{float a=(low[axis]-origin[axis])/direction[axis],b=(high[axis]-origin[axis])/direction[axis];enter=max(enter,min(a,b));leave=min(leave,max(a,b));}
    }
    // The full cavity also fits inside this vertical cylinder. Tighten the
    // conservative interval, retaining the original lattice and padded ends.
    float radial=dot(direction.xy,direction.xy);
    if(radial>1e-8){
        float projected=-dot(origin.xy,direction.xy)/radial;
        float2 closest=origin.xy+direction.xy*projected;
        float marginRadius=radius+.001;
        float halfSquared=(marginRadius*marginRadius-dot(closest,closest))/radial;
        if(halfSquared<0){last=0;return;}
        float halfSpan=sqrt(halfSquared);
        enter=max(enter,projected-halfSpan);leave=min(leave,projected+halfSpan);
    }
    // Bound all THREE Skyrim waves, their coupling and the meniscus. Keep the
    // old lattice and a full padding segment for interpolated boundary coverage.
    float a=abs(Wave.x*Detail.y),b=abs(Detail.x*Detail.z);
    float height=Plane.w+1.35*(a+b)+max(Wave.w,0)+.06*(1+ViscousSurface.x)+.0001;
    float slope=dot(direction,Plane.xyz),start=dot(origin,Plane.xyz);
    if(abs(slope)>1e-8){float crossing=(height-start)/slope;if(slope>0)leave=min(leave,crossing);else enter=max(enter,crossing);}
    else if(start>height){last=0;return;}
    if(leave<enter){last=0;return;}
    first=clamp((int)floor((enter-nearT)/stepSize)-1,0,steps);
    last=clamp((int)ceil((leave-nearT)/stepSize)+1,first,steps);
}
float profileSlope(int i){
    return (Rings[i+1].y-Rings[i].y)/max(Rings[i+1].x-Rings[i].x,.0001);
}
float3 opticalRingNormal(int i){
    int last=(int)Bounds.w-1;
    float left=profileSlope(max(i-1,0));
    float right=profileSlope(min(i,last-1));
    // Average unit segment normals, as a smoothly shaded surface of revolution.
    return normalize(normalize(float3(1,0,-left))+normalize(float3(1,0,-right)));
}
float3 liquidBoundaryNormal(float3 q){
    float e=.015;
    // Keep intersection/volume geometry exact, but do not refract with the
    // piecewise-conical face normals: they split the image into height bands.
    float cavity=cavityField(q);
    [branch]if(fieldFromCavity(q,cavity)>=cavity){
        float3 grad=0;
        [loop]for(int axis=0;axis<3;++axis){
            float3 axisDir=float3(axis==0?1:0,axis==1?1:0,axis==2?1:0);
            float3 stepVec=axisDir*e;
            grad+=axisDir*(field(q+stepVec)-field(q-stepVec));
        }
        return grad*rsqrt(max(dot(grad,grad),1e-12));
    }
    float wall=crossSection(q.xy)-radius(clamp(q.z,Bounds.x,Bounds.y));
    if(max(Bounds.x-q.z,q.z-Bounds.y)>wall)
        return float3(0,0,q.z<(Bounds.x+Bounds.y)*.5?-1:1);
    [loop]for(int i=1;i<(int)Bounds.w;++i){
        if(q.z>=Rings[i-1].x && q.z<=Rings[i].x){
            float t=saturate((q.z-Rings[i-1].x)/max(Rings[i].x-Rings[i-1].x,.0001));
            float3 n=normalize(lerp(opticalRingNormal(i-1),opticalRingNormal(i),t));
            return normalize(float3(opticalSectionGradient(q.xy)*n.x,n.z));
        }
    }
    return float3(0,0,q.z<Bounds.x?-1:1);
}
// Trace only the refracted interior segment. Entry comes from the existing
// volume integration; exit respects the profile AND current liquid surface.
bool traceLiquidLens(float3 entry,float3 incident,int bounceLimit,out float3 exitPoint,out float3 outgoing,out bool reflected,float3 surfaceBump=0){
    exitPoint=entry;outgoing=incident;reflected=false;
    float3 n=liquidBoundaryNormal(entry);
    float3 bent=safeNormalize(incident-surfaceBump,incident);
    if(dot(n,bent)<-.01)incident=bent;
    if(dot(n,incident)>=0)return false;
    float3 inside=refract(incident,n,1/1.333);
    if(dot(inside,inside)<.5)return false;
    float maximum=2*length(float2(Bounds.z*max(1,CavityPlanes[0].z),(Bounds.y-Bounds.x)*.5));
    float stepSize=maximum/24;
    [loop]for(int bounce=0;bounce<=bounceLimit;++bounce){
        float lower=.005;
        int segment=0;float4 endpoints=0;
        if(cachedLiquidBoundary(entry+inside*lower,segment,endpoints)>0)return false;
        bool hit=false;
        const float3 insideStep=inside*stepSize;
        float3 probe=entry;
        [loop]for(int i=1;i<=24;++i){
            probe+=insideStep;
            float upper=i*stepSize;
            if(cachedLiquidBoundary(probe,segment,endpoints)>=0){
                [loop]for(int j=0;j<7;++j){float mid=(lower+upper)*.5;
                    if(cachedLiquidBoundary(entry+inside*mid,segment,endpoints)<0)lower=mid;else upper=mid;}
                // Keep exitPoint strictly inside (< 0) so a subsequent TIR bounce never starts outside.
                exitPoint=entry+inside*lower;
                n=liquidBoundaryNormal(exitPoint);
                outgoing=refract(inside,-n,1.333);
                if(dot(outgoing,outgoing)>.5)return true;
                // Total internal reflection is a continuing optical path, not
                // permission to replace the liquid image with glass-only bend.
                reflected=true;inside=normalize(reflect(inside,n));outgoing=inside;
                entry=exitPoint;hit=true;break;
            }
            lower=upper;
        }
        if(!hit)return false;
    }
    return false;
}
bool profileLiquidLensRay(float3 entry,float3 incident,out float3 exitPoint,out float3 outgoing){
    bool reflected;return traceLiquidLens(entry,incident,0,exitPoint,outgoing,reflected);
}
float3 liquidBackgroundTarget(float3 exitPoint,float3 outgoing,float3 forward){
    // Project onto one camera-facing background plane instead of walking a
    // fixed distance on every ray (a curved target that adds a dome-like warp).
    // Depth remains estimated; this does not reconstruct off-screen scenery.
    float3 center=float3(0,0,(Bounds.x+Bounds.y)*.5);
    float distance=4*Bounds.z+dot(center-exitPoint,forward);
    return exitPoint+outgoing*(max(0,distance)/max(dot(outgoing,forward),.15));
}
// Probe adjacent rays across submerged profile rings, away from the cap and
// free-surface boundaries. A visible refracted-direction step is a failure.
float3 shadingNormal(Pixel p) {
    // Preserve the mesh author's smoothing across height rings and triangles.
    // Derivative normals are face normals and visibly band this low-poly shell.
    return safeNormalize(p.normal);
}
// Probe the actual entry refraction across every angular side boundary.
// Use the authored outward orientation, independent of projection handedness.
// Native Skyrim views and offline LH views have opposite screen winding.
void selectFrontShell(Pixel p){
    float3 face=cross(ddx(p.local),ddy(p.local));
    if(dot(face,p.normal)<0)face=-face;
    clip(dot(face,p.localEye-p.local));
}
Texture2D<float4> DownsampledScene : register(t12);
static float UseDownsampledScene=0;
float3 sampleRefractionScene(float2 pixel,float2 size,float depth){
#ifdef DBL_FORWARD
    const bool validMipRegion=DownsampledTexels.z>=DownsampledTexels.x &&
        DownsampledTexels.w>=DownsampledTexels.y &&
        (DownsampledTexels.z>0 || DownsampledTexels.w>0) &&
        all(pixel>=float2(DownsampledTexels.xy)+.5) &&
        all(pixel<=float2(DownsampledTexels.zw)+.499);
#else
    const bool validMipRegion=true;
#endif
    if(UseDownsampledScene>.5 && validMipRegion){
        uint w,h,levels;DownsampledScene.GetDimensions(0,w,h,levels);
        uint mip=min((uint)max(0,round(UseDownsampledScene)-1),max(1,levels)-1);
        DownsampledScene.GetDimensions(mip,w,h,levels);
        if(w>0&&h>0){
            float2 uv=pixel/size;int2 corner=int2(floor(uv*float2(w,h)-.5));bool safe=true;
            [unroll]for(int y=0;y<2;y++)[unroll]for(int x=0;x<2;x++)
                safe=safe&&(DownsampledScene.Load(int3(clamp(corner+int2(x,y),int2(0,0),int2(w-1,h-1)),mip)).a>=orderedSceneDepth(depth)-1e-6);
            if(safe)return DownsampledScene.SampleLevel(SceneSampler,uv,mip).rgb;
        }
    }
    return SceneColor.SampleLevel(SceneSampler,pixel/size,0).rgb;
}

#if defined(DBL_FORWARD)
// Same L/T resolve as the late compositor, at the verified pre-HDR boundary.
// Replace destination colour: never add an unbent destination image.
#define OpticalOutput float4
static float2 ForwardPixel;
void rejectForwardForeground(float2 pixel,float depth){
    if(orderedSceneDepth(SceneDepth.Load(int3(int2(pixel),0)))<orderedSceneDepth(depth)-1e-6)discard;
}
float4 opticalResult(float3 light,float3 transmission,float2 target,float depth){
    float2 pixel=ForwardPixel; // supplied below through the pixel entry point
    float2 size=Refraction.yz;
    int4 bounds=SceneTexelBounds(Viewport);
    if(DownsampledTexels.z>=DownsampledTexels.x && DownsampledTexels.w>=DownsampledTexels.y &&
       (DownsampledTexels.z>0 || DownsampledTexels.w>0))
        bounds=int4(max(bounds.xy,DownsampledTexels.xy),min(bounds.zw,DownsampledTexels.zw));
    float2 upperBound=max(bounds.xy+.5,bounds.zw+.499);
    float2 shifted=clamp(target,bounds.xy+.5,upperBound);bool valid=true;
    // Only the sampled footprint contributes color. Intermediate screen pixels
    // are not points on the refracted 3D ray (e.g. a bottle cork or strap).
    {
        int2 corner=int2(floor(shifted-.5));
        [unroll]for(int y=0;y<2;y++)[unroll]for(int x=0;x<2;x++){
            int2 tap=clamp(corner+int2(x,y),bounds.xy,bounds.zw);
            if(orderedSceneDepth(SceneDepth.Load(int3(tap,0)))<orderedSceneDepth(depth)-1e-6)valid=false;
        }
    }
    float3 scene=valid?sampleRefractionScene(shifted,size,depth):SceneColor.Load(int3(int2(pixel),0)).rgb;
    // Match the existing half-float optical targets, including quantization.
    light=f16tof32(f32tof16(light));transmission=f16tof32(f32tof16(transmission));
    return float4(light+transmission*scene,1);
}
#elif defined(DBL_OPTICAL)
struct OpticalOutput { float4 light:SV_TARGET0;float4 transmission:SV_TARGET1;float4 distortion:SV_TARGET2; };
OpticalOutput opticalResult(float3 light,float3 transmission,float2 target,float depth){
    OpticalOutput o;o.light=float4(light,1);o.transmission=float4(transmission,1);o.distortion=float4(target,depth,1+UseDownsampledScene);
    return o;
}
#endif
#ifdef DBL_FORWARD
OpticalOutput PSMain(Pixel p):SV_TARGET {
    ForwardPixel=p.position.xy;
#elif defined(DBL_OPTICAL)
OpticalOutput PSMain(Pixel p) {
#else
// Opaque native-glass route writes the solved liquid entry, never the dry proxy.
#ifdef DBL_NATIVE_GLASS
static float NativeLiquidDepth;
#define PSMain PSNativeLiquidColor
#endif
float4 PSMain(Pixel p) : SV_TARGET {
#endif
    RefractionDepthSign=(Refraction.x==2||Refraction.x==4)?-1:1;
    if(Refraction.x>=3&&Refraction.x<5)RefractionDepthSign=ProjectionDepthSign(RefractionDepthSign);
    selectFrontShell(p);
#ifdef DBL_FORWARD
    // Reject foreground before tracing the bottle. Refraction still tests the shifted taps.
    rejectForwardForeground(p.position.xy,p.position.z);
#endif
    // The cloned UV controller is evaluated by Skyrim on this visible material.
    // Undo its transform for glass detail; only the liquid sampler consumes it.
    // Patches using this mode preserve identity static UVs on the source glass.
    if((((uint)round(LiquidMaterial.w)&1)!=0))p.uv=(p.uv-LiquidAnimation.xy)/max(abs(LiquidAnimation.zw),.000001);
    float detailLOD=effectWeight(1);
    bool staticLOD=TunedInfo.w>.5;
    float3 dir=safeNormalize(p.local-p.localEye,float3(0,0,-1));
    float3 center=float3(0,0,(Bounds.x+Bounds.y)*.5);
    float sphere=sqrt(pow(Bounds.z*max(1,CavityPlanes[0].z),2)+pow((Bounds.y-Bounds.x)*.5,2));
    float3 oc=p.localEye-center; float b=dot(oc,dir), c=dot(oc,oc)-sphere*sphere;
    float discriminant=b*b-c; float lengthWet=0; float wetEntry=1e30; float wetEntryStep=0; float entrySurfaceDepth=0; float surface=0; float3 surfaceHit=0;
    if(discriminant>0&&effectWeight(19)>0) {
        float nearT=max(0,-b-sqrt(discriminant)); float farT=-b+sqrt(discriminant);
        // Start and end the trace on the axial caps. A sidewall and the floor
        // can otherwise cross between two samples that both appear dry.
        if(abs(dir.z)>1e-8){
            float2 caps=(Bounds.xy-p.localEye.z)/dir.z;
            nearT=max(nearT,min(caps.x,caps.y));
            farT=max(nearT,min(farT,max(caps.x,caps.y)));
        }
        int steps=staticLOD?12:colorTraceSteps(p,sphere),first,last;
        uint cap=TraceSettings.x>0?(uint)clamp(TraceSettings.x,12,192):48u;
        steps=staticLOD?6:max(1,(int)(((uint)steps*cap+48u)/96u));
#ifdef DBL_LIQUID_ONLY
        const bool coarseOpaque=!staticLOD && Appearance.z>=.999 && steps>8;
        if(coarseOpaque)steps=max(8,(steps+1)>>1);
#endif
        float span=max(0,farT-nearT);
        float stepSize=span/steps;
        traceRange(p.localEye,dir,nearT,farT,steps,first,last);
        [branch] if(first<last){
            const bool hasWaves=!(Wave.x*Detail.y==0 && Detail.x*Detail.z==0 && Wave.w==0);
            const float maxRimWidth=max((.35+.35*max(ViscousSurface.y,0))*(1+ViscousSurface.w),1e-4);
            const float maxDisp=(hasWaves?(1.35*(abs(Wave.x*Detail.y)+abs(Detail.x*Detail.z))+abs(Wave.w)):0)+.06*(1+ViscousSurface.x)+.001;
            const float3 dirStep=dir*stepSize;
            const float planeStep=dot(dirStep,Plane.xyz);
            const float safeSkipBound=maxDisp+abs(planeStep);
            float3 previous=p.localEye+dir*(nearT+first*stepSize);
            float planeDist=dot(previous,Plane.xyz)-Plane.w;
            int colorSegment=0;float4 colorEndpoints=0;
            float previousRadius=colorRadius(clamp(previous.z,Bounds.x,Bounds.y),colorSegment,colorEndpoints);
            float previousWall=crossSection(previous.xy)-previousRadius;
            float previousCavity=max(previousWall,max(Bounds.x-previous.z,previous.z-Bounds.y));
            float previousSurface=(staticLOD || (!hasWaves && -previousCavity>=maxRimWidth))
                ? planeDist : fieldWithRadius(previous,previousCavity,previousRadius,true);
            float3 q=previous;
            [loop] for(int i=first;i<last;i++) {
                q+=dirStep;
                planeDist+=planeStep;
                float localRadius=colorRadius(clamp(q.z,Bounds.x,Bounds.y),colorSegment,colorEndpoints);
                float wall=crossSection(q.xy)-localRadius;
                float cavity=max(wall,max(Bounds.x-q.z,q.z-Bounds.y));
                float f;
                if(staticLOD || (!hasWaves && -cavity>=maxRimWidth) ||
                   (planeDist>safeSkipBound && previousSurface>0) ||
                   (planeDist<-safeSkipBound && previousSurface<=0 && wetEntry<1e29))
                    f=planeDist;
                else
                    f=fieldWithRadius(q,cavity,localRadius,true);
                // Wall entry and free-surface exit can both occur within one step.
                // Intersect their linear intervals before computing occupied length.
                float enter=0,leave=1;
                float2 ends=float2(wall,f),starts=float2(previousWall,previousSurface);
                float2 delta=ends-starts;
                [unroll]for(int boundary=0;boundary<2;++boundary){
                    if(starts[boundary]>0 && ends[boundary]>0)leave=0;
                    else if(starts[boundary]>0)enter=max(enter,-starts[boundary]/delta[boundary]);
                    else if(ends[boundary]>0)leave=min(leave,-starts[boundary]/delta[boundary]);
                }
                float wetPart=max(0,leave-enter);
                if(wetPart>0 && wetEntry==1e30){
                    wetEntry=nearT+(i+enter)*stepSize;wetEntryStep=stepSize;
                    entrySurfaceDepth=max(0,-lerp(previousSurface,f,enter));
                }
                lengthWet+=wetPart*stepSize;
                if(surface==0&&previousSurface>0&&f<=0) {
                    float3 hit;
#ifdef DBL_LIQUID_ONLY
                    [branch] if(coarseOpaque){
                        float3 loP=previous,hiP=q;
                        float loF=previousSurface,hiF=f;
                        [loop] for(int r=0;r<2;++r){
                            float3 midP=(loP+hiP)*.5;
                            float midF=field(midP);
                            if(midF>0){loP=midP;loF=midF;}else{hiP=midP;hiF=midF;}
                        }
                        hit=lerp(loP,hiP,saturate(loF/max(loF-hiF,1e-6)));
                    }else{
                        hit=lerp(previous,q,saturate(previousSurface/(previousSurface-f)));
                    }
                    const float coverageStep=coarseOpaque?stepSize*.5:stepSize;
#else
                    float fraction=saturate(previousSurface/(previousSurface-f));
                    hit=lerp(previous,q,fraction);
                    const float coverageStep=stepSize;
#endif
                    float coverage=saturate(-cavityField(hit)/max(coverageStep,.001));
                    if(coverage>0){surface=coverage;surfaceHit=hit;}
                }
                previous=q;previousSurface=f;previousWall=wall;
            }
#ifdef DBL_LIQUID_ONLY
            // Recover thin neck chords or grazing cylinder silhouettes shorter than one coarse step.
            [branch] if(coarseOpaque && lengthWet<=0){
                float radial2=dot(dir.xy,dir.xy);
                if(radial2>1e-8){
                    float tMin=nearT+first*stepSize,tMax=nearT+last*stepSize;
                    float tMid=clamp(-dot(p.localEye.xy,dir.xy)/radial2,tMin,tMax);
                    float3 midQ=p.localEye+dir*tMid;
                    float midR=colorRadius(clamp(midQ.z,Bounds.x,Bounds.y),colorSegment,colorEndpoints);
                    float midWall=crossSection(midQ.xy)-midR;
                    if(midWall<0){
                        float midCav=max(midWall,max(Bounds.x-midQ.z,midQ.z-Bounds.y));
                        float midF=(!hasWaves && -midCav>=maxRimWidth)
                            ? (dot(midQ,Plane.xyz)-Plane.w)
                            : fieldWithRadius(midQ,midCav,midR,true);
                        if(midF<=0){
                            float halfChord=min(stepSize*.5,-midWall*rsqrt(radial2));
                            wetEntry=max(tMin,tMid-halfChord);
                            wetEntryStep=stepSize;
                            entrySurfaceDepth=max(0,-midF);
                            lengthWet=max(0,min(tMax,tMid+halfChord)-wetEntry);
                            if(surface==0 && midF>-stepSize*.5){
                                float coverage=saturate(-midCav/max(stepSize*.5,.001));
                                if(coverage>0){surface=coverage;surfaceHit=midQ;}
                            }
                        }
                    }
                }
            }
#endif
        }
    }
#ifdef DBL_NATIVE_GLASS
    clip(lengthWet-0.00001);
    float3 nativeEntry=p.localEye+dir*wetEntry;
    float4 nativeClip=p.clipOrigin+p.clipX*nativeEntry.x+p.clipY*nativeEntry.y+p.clipZ*nativeEntry.z;
    NativeLiquidDepth=saturate(nativeClip.z/max(nativeClip.w,1e-6));
#elif !defined(DBL_OPTICAL) && !defined(DBL_FORWARD)
    [branch] if(Appearance.y>.5 && Refraction.x<=0 && lengthWet<=0 && surface<=0 && BubbleInfo.y<=0)discard;
#endif
#ifdef DBL_LIQUID_ONLY
    const bool liquidOnlyDirect=true;
#else
    const bool liquidOnlyDirect=Appearance.y>.5 && Refraction.x<=0;
#endif
    float3 normal=shadingNormal(p);
    uint textureFlags=(uint)Eye.w;
    uint glassFlags=(uint)LiquidMaterial.x;
    const bool neutralGlass=(glassFlags&2u)!=0;
    const bool clearPreview=(glassFlags&4u)!=0;
    const float3 luminance=float3(.2126,.7152,.0722);
#ifndef DBL_NATIVE_GLASS
    const float glassMipBias=glassSurfaceMipBias(textureFlags);
    const bool linearClearGlass=(neutralGlass||(glassFlags&16u)!=0)&&Appearance.y<=.5&&usesPreExposedScene(textureFlags);
    // The neutral DBL shell uses a legacy sRGB gray of .40. Its diffuse
    // reflectance in the linear scene is .132868, before room lighting.
    float3 glassPigment=GlassColor.rgb;
    if(linearClearGlass)glassPigment=neutralGlass?.13286832.xxx:decodeLegacySRGB(GlassColor.rgb);
#else
    const float3 glassPigment=GlassColor.rgb;
#endif
    float gloss=1;float wear=0;float3 wearColor=glassPigment;
    [branch] if(!liquidOnlyDirect&&(textureFlags&1)&&effectWeight(12)>0&&(glassFlags&1u)==0){
#ifdef DBL_NATIVE_GLASS
        float4 base=SurfaceBase.Sample(BaseSampler,p.uv);
#else
        float4 base=(glassFlags&8u)!=0?InventoryGlassBase.SampleBias(BaseSampler,p.uv,glassMipBias):
                                      SurfaceBase.SampleBias(BaseSampler,p.uv,glassMipBias);
#endif
        // Use the original coverage and luminance of the wear. The neutral
        // material only removes the color that was baked into the glass.
        wear=saturate(base.a)*.55*effectWeight(12);
        wearColor=max(0,base.rgb);
#ifndef DBL_NATIVE_GLASS
        // Decode the wear texture once. Keep the texture alpha and the original
        // lighting, so dirt and scratches remain visible in direct light.
        if(linearClearGlass&&(textureFlags&8192u)==0)wearColor=decodeLegacySRGB(wearColor);
#endif
        if(neutralGlass)wearColor=dot(wearColor,luminance).xxx;
    }
#ifdef DBL_NATIVE_GLASS
    const bool sampleSurfaceNormal=!liquidOnlyDirect;
#else
    const bool sampleSurfaceNormal=!liquidOnlyDirect||(textureFlags&4096u)!=0;
#endif
    [branch] if(sampleSurfaceNormal&&(textureFlags&2)&&effectWeight(12)>0){
#ifdef DBL_NATIVE_GLASS
        float4 mapped=(textureFlags&64)?SurfaceNormal.Sample(BaseSampler,p.uv):SurfaceNormal.Sample(NormalSampler,p.uv);
#else
        float4 mapped=(textureFlags&64)?SurfaceNormal.SampleBias(BaseSampler,p.uv,glassMipBias):SurfaceNormal.SampleBias(NormalSampler,p.uv,glassMipBias);
#endif
        float3 rawTangent=mapped.xyz*2-1;
        float rawLen2=dot(rawTangent,rawTangent);
        float3 tangentNormal=rawLen2>1e-2?rawTangent*rsqrt(rawLen2):float3(0,0,1);
        float3 rawDetail=p.tangent*tangentNormal.x+p.bitangent*tangentNormal.y+p.normal*tangentNormal.z;
        float detailLen2=dot(rawDetail,rawDetail);
        float3 detailNormal=detailLen2>1e-8?rawDetail*rsqrt(detailLen2):normal;
        float3 blendedNormal=lerp(normal,detailNormal,effectWeight(12));
        normal=blendedNormal*rsqrt(max(dot(blendedNormal,blendedNormal),1e-8));gloss=saturate(mapped.w);
    }
    float3 view=-dir;
    if(dot(normal,view)<0)normal=-normal;
    float fresnel=(.04+.96*pow5(1-saturate(dot(normal,view))))*effectWeight(18);
    float liquidAlpha=1-exp(-lengthWet*LiquidColor.w*.45*effectWeight(14));
    if((Appearance.z>0 || VisualSurface.w>0) && lengthWet>0 && effectWeight(14)>0)liquidAlpha=Appearance.z;
    // A soft view-relative highlight is an appearance approximation, not sampled
    // scene lighting or environment reflection. Keep it subtle in dark scenes.
    float3 tangent=safeNormalize(cross(abs(view.z)<.95?float3(0,0,1):float3(0,1,0),view),float3(1,0,0));
    float3 light=safeNormalize(view+tangent*.65+float3(0,0,.5),view);
    float highlight=pow(saturate(dot(normal,safeNormalize(light+view,normal))),AuthoredSpec.w)*.28*gloss;
    float glassAlpha=saturate(Appearance.x+.35*fresnel+highlight);
    float thickness=lengthWet/max(Bounds.z*2,.001)*effectWeight(16)*(1+VisualLight.w);
    // Wavelength-dependent attenuation: shallow paths stay brighter while
    // longer paths become darker and more saturated without contour thresholds.
    // Extinction still controls transmission separately. Retain a lit scattering
    // contribution in thick liquid instead of driving its local radiance to black.
    float3 emissionPattern=RusticMapping.z>0 ? LiquidColor.rgb : 1;
    float3 liquidTint=LiquidColor.rgb;
    [branch] if((LiquidMaterial.y*effectWeight(12)>0||EmissionColor.w>1.5)&&(textureFlags&1)){
        // Derivatives execute uniformly for this draw, before the occupancy test.
        float textureLod=max(0,log2(max(length(ddx(p.local)),length(ddy(p.local)))*512/max(Bounds.z*2,.001)));
        if(lengthWet>0){
            bool bulk=((uint)round(LiquidMaterial.w)&16)!=0;
            float3 textureAxis=safeNormalize(bulk?LiquidTexturePlane.xyz:Plane.xyz);
            float axialView=abs(dot(dir,textureAxis));
            float3 samplePoint=surface>0?surfaceHit:p.localEye+dir*(wetEntry+min(lengthWet*.15,Bounds.z*.15));
            samplePoint=liquidTextureSamplePoint(p.local,p.localEye,dir,samplePoint);
            liquidTint=texturedLiquidColor(samplePoint,textureLod,surface>0?0:entrySurfaceDepth,emissionPattern,axialView);
        }
    }
    float3 liquid=liquidTint*1.3*(.30+.70*exp(-thickness*float3(1.0,2.3,1.8)));
    // Camera-origin bubble intersections work regardless of which shell triangle
    // generated the pixel; absorption starts at the ray's liquid entry.
    // Fallout's analytic bubble rims: no ray-march sampling bands. This only
    // adds particle radiance; Test21 extinction and optical transmission stay intact.
    [branch] if(lengthWet>0 && BubbleInfo.x>0){
        const int motionCount=min((int)BubbleInfo.x,64);
        const float bubbleAbsorb=LiquidColor.w*.65+ViscousSurface.z/max(Bounds.z*.6,.001);
        [loop] for(int k=0;k<motionCount;++k){
            float3 offset=Bubbles[k].xyz-p.localEye;
            float along=dot(offset,dir),r=Bubbles[k].w;
            float distance2=max(0,dot(offset,offset)-along*along);
            [branch] if(along>0 && r>0 && distance2<r*r){
                [branch] if(field(Bubbles[k].xyz)<0){
                    float radial=distance2/(r*r);
                    float rim=smoothstep(.1,1,radial);
                    float edge=1-smoothstep(.85,1,radial);
                    float visibility=exp(-bubbleAbsorb*min(max(0,along-wetEntry),lengthWet));
                    liquid+=float3(.65,.77,.8)*(.14+.9*rim)*edge*visibility;
                }
            }
        }
    }
    float3 planeUpBase=safeNormalize(Plane.xyz);
    float3 surfaceNormal=planeUpBase;
    if(surface>0&&!staticLOD&&effectWeight(8)>0){
        surfaceNormal=surfaceShadingNormal(surfaceHit);
    }
    surfaceNormal=safeNormalize(lerp(planeUpBase,surfaceNormal,effectWeight(8)),planeUpBase);
    // Restrict the extra reflection to the actual liquid/glass contact region.
    // Use the existing meniscus width; filter subpixel rims without widening
    // them into a solid outline. No radiance is added without an incident light.
    const bool quadHasSurface=quadAnyPositive(surface);
    float3 surfaceGradPoint=surface>0?surfaceHit:p.local;
    float meniscusRim=0;
#ifndef DBL_NO_MENISCUS
    [branch] if(quadHasSurface && effectWeight(10)>0){
        float contactGap=max(0,-cavityField(surfaceGradPoint));
        float footprint=max(fwidth(contactGap),.001);
        float rimWidth=.35*(1+ViscousSurface.y)*(1+ViscousSurface.w);
        meniscusRim=effectWeight(10)*surface*(1-smoothstep(0,rimWidth+footprint,contactGap))*rimWidth/(rimWidth+footprint)*(1+ViscousSurface.x);
    }
#endif
    float foamSignal=0;
#ifndef DBL_NO_SURFACE_FOAM
    float facing=dot(surfaceNormal,-dir);
    [branch] if(facing>.05 && BubbleInfo.y>0){
        const uint foamCount=min((uint)BubbleInfo.y,64u);
        const float3 planeUp=planeUpBase;
        const float invDirDotNormal=-rcp(facing);
        const float3 foamTangent=safeNormalize(cross(surfaceNormal,abs(surfaceNormal.z)<.9?float3(0,0,1):float3(0,1,0)),float3(1,0,0));
        const float3 foamBitangent=cross(surfaceNormal,foamTangent);
        [loop]for(uint i=0;i<foamCount;++i){
            float r=SurfaceBubbles[i].w;
            float3 cap=SurfaceBubbles[i].xyz+planeUp*(r*.65);
            float t=dot(cap-p.localEye,surfaceNormal)*invDirDotNormal;
            float3 q=p.localEye+dir*t;
            float3 delta=q-cap;
            float dist2=dot(delta,delta);
            float r2=r*r;
            [branch] if(r>.001 && t>0 && dist2>(.35*.35)*r2 && dist2<r2){
                [branch] if(cavityField(q)<.02){
                    float disk=sqrt(dist2)/r;
                    float rim=smoothstep(.35,.75,disk)*(1-smoothstep(.82,1,disk));
                    float burst=SurfacePop[i>>2][i&3];
                    // Tear the membrane into retreating arcs at fixed cell radius.
                    float angle=atan2(dot(delta,foamBitangent),dot(delta,foamTangent));
                    float arc=.5+.5*sin(angle*3+i*2.399963);
                    float membrane=burst>0?smoothstep(burst-.05,burst+.05,arc)*(1-burst):1;
                    foamSignal+=rim*membrane;
                }
            }
        }
        foamSignal*=smoothstep(.05,.2,facing);
    }
#endif
    foamSignal=saturate(foamSignal);
    float3 reflectionNormal=surfaceNormal;
    [branch] if(quadHasSurface && effectWeight(7)>0)
        reflectionNormal=safeNormalize(lerp(surfaceNormal,rippleReflectionNormal(surfaceGradPoint,surfaceNormal,surface),effectWeight(7)),surfaceNormal);
    float liquidFresnel=.02+.98*pow5(1-saturate(dot(reflectionNormal,view)));
    float3 surfaceLight=surface>0?surface*(liquidTint*.16+.14*pow48(saturate(dot(reflectionNormal,safeNormalize(light+view,reflectionNormal))))):0;
    surfaceLight*=effectWeight(9);
    surfaceLight+=foamSignal*float3(.28,.31,.30);
    float3 glass=glassPigment*(.3+.55*fresnel);
    float3 glassHighlight=highlight*float3(.9,.95,1)*effectWeight(11);
    float3 reflectedLight=0;
    float3 wearLighting=1;
    float3 glassIllumination=1;
    float wet=liquidOnlyDirect?0:wetCoverage(p.local);
    if(GlassColor.w>=1&&effectWeight(13)>0) {
        // Default Skyrim lighting uses model space. Environment maps and CS
        // use world space. Evaluate each set of lights in its supplied space.
        bool useCS=csLighting();
        bool modelLighting=!useCS&&(textureFlags&8)!=0;
        float3 worldNormal=safeNormalize(mul(p.basis,normal),float3(0,0,1));
        float3 worldView=safeNormalize(-p.world,float3(0,0,1));
        float3 n=modelLighting?normal:worldNormal;
        float3 v=modelLighting?view:worldView;
        float3 lightingPosition=modelLighting?p.local:p.world;
        const bool needSurface=surface>0||foamSignal>0;
        const bool needWet=wet>0;
        const bool needVolume=lengthWet>0;
        const bool needGlassSpec=!liquidOnlyDirect;
        const bool needGlassDiff=!liquidOnlyDirect||(surface>0&&(textureFlags&4096u)!=0);
        float3 l=LightDirection/max(length(LightDirection),.0001);
        float3 directionalColor=useCS?csDirectional(max(0,LightColor)):max(0,LightColor);
        float3 ambientNormal=max(0,mul(Ambient,float4(n,1)));
        float3 ambientVolume=max(0,float3(Ambient[0].w,Ambient[1].w,Ambient[2].w));
        float3 ambientLighting=useCS?csAmbient(ambientNormal):ambientNormal;
        float3 illumination=ambientLighting+(needGlassDiff?directionalColor*saturate(dot(n,l)):0);
        float3 dirHalf=safeNormalize(l+v,n);
        float nDotDirH=(needGlassSpec||needWet)?saturate(dot(n,dirHalf)):0;
        float3 specular=(needGlassSpec&&nDotDirH>0)?directionalColor*pow(nDotDirH,AuthoredSpec.w)*gloss*AuthoredSpec.rgb:0;
        float3 wetSpecular=(needWet&&nDotDirH>0)?directionalColor*pow24(nDotDirH):0;
        float3 sn=float3(0,0,1),worldReflectionNormal=float3(0,0,1),rn=float3(0,0,1),hitPosition=lightingPosition;
        // Broad forward scattering when the light is behind the bottle. This is
        // scene-lit (no emissive floor) and does not change liquid coverage.
        float backlightStrength=.325*(1+VisualLight.z);
        float dirBack=saturate(dot(-v,l));float dirBack2=dirBack*dirBack;
        float backlight=dirBack2*dirBack2;
        float4 sunShadowSample=1;
        [branch] if((textureFlags&(16u|32u))!=0)sunShadowSample=SunShadowMask.Load(int3(int2(p.position.xy),0));
        float3 liquidSun=directionalColor;
        if((textureFlags&16u)!=0)liquidSun*=sunShadowSample.r;
        float3 volumeLight=(useCS?csAmbient(ambientVolume):ambientVolume)+liquidSun*(1+VisualLight.x)*(.45+backlightStrength*backlight);
        float pointLightScattering=1-LiquidEffects.w;
        float3 topLight=0,topSpecular=0,rippleSpecular=0;
        [branch] if(needSurface){
            sn=modelLighting?surfaceNormal:safeNormalize(mul(p.basis,surfaceNormal),float3(0,0,1));
            worldReflectionNormal=safeNormalize(mul(p.basis,reflectionNormal),sn);
            rn=modelLighting?reflectionNormal:worldReflectionNormal;
            hitPosition=modelLighting?surfaceHit:p.world+mul(p.basis,surfaceHit-p.local);
            float3 ambientTop=max(0,mul(Ambient,float4(sn,1)));
            topLight=(useCS?csAmbient(ambientTop):ambientTop)+liquidSun*(1+VisualLight.x)*saturate(dot(sn,l));
            float snDotH=saturate(dot(sn,dirHalf));
            float rnDotH=saturate(dot(rn,dirHalf));
            if(snDotH>0)topSpecular=liquidSun*pow48(snDotH);
            if(rnDotH>0)rippleSpecular=liquidSun*pow48(rnDotH);
        }
        uint2 cluster=0;
        uint csTableCount=0;
        if(useCS){
            // Community Shaders builds the clusters in camera space.
            const float viewDepth=csPreExposed() ? dot(p.viewBasis[2],p.local-p.localEye) : rcp(max(p.position.w,1e-6));
            cluster=csCluster(p.position.xy,viewDepth);
            csTableCount=csLightTableCount();
        }
        const uint csStrict=useCS?csStrictCount():0u;
        uint lightCount=useCS?(cluster.y+csStrict):(uint)clamp((int)LightCounts.x,0,7);
        bool reflectionSource=FittingPosition.y>.5;
        bool fromDraw=FittingColor.w!=0 && DonorPosition.w>0 &&
            (reflectionSource ? DonorCounts.x>=1 && DonorCounts.y>=1 : DonorCounts.x==1);
        if(fromDraw && FittingPosition.x>0 && !useCS && lightCount==0){
            float3 offset=float3(FittingRows[0].w,FittingRows[1].w,FittingRows[2].w);
            float3 origin=p.world+mul(p.basis,offset-p.local);
            float3x3 expected=mul(p.basis,float3x3(FittingRows[0].xyz,FittingRows[1].xyz,FittingRows[2].xyz));
            float3x3 diff=abs(expected-(float3x3)DonorWorld);
            fromDraw=all(abs(origin-float3(DonorWorld[0].w,DonorWorld[1].w,DonorWorld[2].w))<.05)
                && all(max(diff[0],max(diff[1],diff[2]))<.002);
        }
        bool addDonor=!useCS && fromDraw && (reflectionSource||lightCount==0);
        float4 donorPosition=DonorPosition;
        if(addDonor){
            if(FittingColor.w>0){
                float4 pos=float4(donorPosition.xyz,1);
                donorPosition=float4(dot(FittingRows[0],pos),dot(FittingRows[1],pos),dot(FittingRows[2],pos),donorPosition.w*FittingColor.w);
                if(!modelLighting){
                    donorPosition.xyz=p.world+mul(p.basis,donorPosition.xyz-p.local);
                    donorPosition.w*=length(mul(p.basis,float3(1,0,0)));
                }
            }else if(modelLighting){
                float scale=max(length(mul(p.basis,float3(1,0,0))),.0001);
                donorPosition.xyz=p.local+mul(donorPosition.xyz-p.world,p.basis)/(scale*scale);
                donorPosition.w/=scale;
            }
            [loop] for(uint j=0;j<lightCount;j++){
                if(distance(LightPositions[j].xyz,donorPosition.xyz)<.01 &&
                   abs(LightPositions[j].w-donorPosition.w)<.01)addDonor=false;
            }
        }
        uint nativeCount=lightCount;
        lightCount+=addDonor?1u:0u;
        const float3 shadowWorldPos=Eye.xyz+mul(p.basis,p.local);
        const bool csIsLinear=useCS && csLinear();
        const float csPointMult=useCS ? csFeatureFloat(CSLightMultipliers.x) : 1.0;
        const bool csAcesCg=useCS && !csPreExposed() && csFeatureWord(CSLinearLayout.w)!=0;
        const uint csShadowMask=csOpen()?2u:18u;
        [loop] for(uint i=0;i<lightCount;i++) {
            CSLight csLight=(CSLight)0;
            float3 lightPos=0;
            float maxR=0,maxR2=0,dist2=0,topDist2=0;
            float3 delta=0,topDelta=0;
            bool bodyInRange=false,topInRange=false;
            float3 incidentColor=0;
            bool fromDonor=addDonor&&i==nativeCount;
            if(useCS){
                [branch] if(i<cluster.y){
                    const uint id=CSList[cluster.x+i];
                    if(id>=csTableCount)continue;
                    csClusterLightSphere(id,lightPos,maxR);
                    maxR2=maxR>0?(maxR*maxR):0;
                    delta=lightPos-lightingPosition;
                    dist2=dot(delta,delta);
                    bodyInRange=(dist2<maxR2);
                    if(!bodyInRange && !needSurface)continue;
                    if(needSurface){
                        topDelta=lightPos-hitPosition;
                        topDist2=dot(topDelta,topDelta);
                        topInRange=(topDist2<maxR2);
                    }
                    if(!bodyInRange && !topInRange)continue;
                    if(!csFinishClusterLight(id,lightPos,maxR,csLight))continue;
                }else{
                    if(!csStrictLightAt(i-cluster.y,csLight))continue;
                    lightPos=csLight.positionWS.xyz;
                    maxR=max(csLight.radius,.0001);
                    maxR2=maxR*maxR;
                    const uint lFlags=csLight.flags;
                    delta=lightPos-lightingPosition;
                    dist2=dot(delta,delta);
                    const bool unbounded=csPreExposed() && (lFlags&32u)!=0;
                    bodyInRange=unbounded || (dist2<maxR2);
                    [branch] if(needSurface){
                        topDelta=lightPos-hitPosition;
                        topDist2=dot(topDelta,topDelta);
                        topInRange=unbounded || (topDist2<maxR2);
                    }
                    if(!bodyInRange && !topInRange)continue;
                }
                incidentColor=max(0,csLightColorCached(csLight,csPointMult,csIsLinear,csAcesCg));
            }else{
                float4 lightPosition=fromDonor?donorPosition:LightPositions[i];
                incidentColor=max(0,fromDonor?DonorColor.rgb:LightColors[i].rgb);
                lightPos=lightPosition.xyz;
                maxR=max(lightPosition.w,.0001);
                maxR2=maxR*maxR;
                delta=lightPos-lightingPosition;
                dist2=dot(delta,delta);
                bodyInRange=(dist2<maxR2);
                [branch] if(needSurface){
                    topDelta=lightPos-hitPosition;
                    topDist2=dot(topDelta,topDelta);
                    topInRange=(topDist2<maxR2);
                }
                if(!bodyInRange && !topInRange)continue;
                if(!fromDonor && (textureFlags&32u)!=0 && i<4u && i<(uint)LightCounts.y){
                    // The screen mask has no valid receiver for the borrowed light.
                    uint channel=(uint)clamp(NativeShadowChannel[i],0,3);
                    incidentColor*=sunShadowSample[channel];
                }
            }
            if(all(incidentColor<=1e-6))continue;
            float3 lSpec=0;
            float lDiff=0,lWetSpec=0,lVol=0,lTopDiff=0,lRipSpec=0,lTopSpec=0;
            if(bodyInRange){
                float invDist=rsqrt(max(dist2,1e-8));
                float distance=dist2*invDist;
                float attenuation=useCS?csAttenuationCached(distance,dist2,csLight,csIsLinear):saturate(1.0-dist2/maxR2);
                if(attenuation>=1e-5){
                    float3 direction=delta*invDist;
                    if(needGlassDiff)lDiff=attenuation*saturate(dot(n,direction));
                    if(needGlassSpec||needWet){
                        float3 halfVec=safeNormalize(direction+v,n);
                        float nDotH=saturate(dot(n,halfVec));
                        if(nDotH>0){
                            if(needGlassSpec)lSpec=(attenuation*pow(nDotH,AuthoredSpec.w)*gloss)*AuthoredSpec.rgb;
                            if(needWet)lWetSpec=attenuation*pow24(nDotH);
                        }
                    }
                    if(needVolume){
                        float back=saturate(dot(-v,direction));float back2=back*back;
                        lVol=attenuation*(.45+backlightStrength*(back2*back2))*pointLightScattering*(1+VisualLight.y);
                    }
                }
            }
            [branch] if(topInRange){
                float topInvDist=rsqrt(max(topDist2,1e-8));
                float topDistance=topDist2*topInvDist;
                float topAtten=useCS?csAttenuationCached(topDistance,topDist2,csLight,csIsLinear):saturate(1.0-topDist2/maxR2);
                if(topAtten>=1e-5){
                    float3 topDirection=topDelta*topInvDist;
                    lTopDiff=topAtten*saturate(dot(sn,topDirection));
                    float3 topHalf=safeNormalize(topDirection+v,sn);
                    float rnDotH=saturate(dot(rn,topHalf));
                    float snDotH=saturate(dot(sn,topHalf));
                    if(rnDotH>0)lRipSpec=topAtten*pow48(rnDotH);
                    if(snDotH>0)lTopSpec=topAtten*pow48(snDotH);
                }
            }
            float maxWeight=max(max(max(lDiff,max(lSpec.x,max(lSpec.y,lSpec.z))),max(lWetSpec,lVol)),
                                max(lTopDiff,max(lRipSpec,lTopSpec)));
            if(maxWeight<=1e-6)continue;
            [branch] if(useCS && (csLight.flags&csShadowMask)!=0){
                float sh=csShadow(csLight,shadowWorldPos);
                if(sh<=1e-5)continue;
                incidentColor*=sh;
            }
            illumination+=incidentColor*lDiff;
            specular+=incidentColor*lSpec;
            wetSpecular+=incidentColor*lWetSpec;
            volumeLight+=incidentColor*lVol;
            topLight+=incidentColor*lTopDiff;
            rippleSpecular+=incidentColor*lRipSpec;
            topSpecular+=incidentColor*lTopSpec;
        }
        if(useCS && csPreExposed() && csIsLinear){
            // Linear CS normalizes legacy direct surface lighting by 1/pi.
            // Ambient and liquid transmission already have their own lighting weights.
            const float inversePi=.3183098862;
            illumination=lerp(ambientLighting,illumination,inversePi);
            specular*=inversePi;
            wetSpecular*=inversePi;
        }
        volumeLight=lerp(float3(1,1,1),volumeLight,effectWeight(13));
        illumination=lerp(float3(1,1,1),illumination,effectWeight(13));
        topLight=lerp(float3(1,1,1),topLight,effectWeight(13));
        glassIllumination=illumination;
#if !defined(DBL_OPTICAL) && !defined(DBL_NATIVE_GLASS)
        if(usesInventoryDisplayColor(textureFlags)){
            // A split UI layer cannot tint the world image behind the item.
            // Use neutral preview light for the liquid's own color.
            volumeLight=1;
            topLight=1;
        }
#endif
        specular*=effectWeight(13)*effectWeight(11);rippleSpecular*=effectWeight(13);topSpecular*=effectWeight(13);
        liquid*=volumeLight;
        surfaceLight=surface*(liquidTint*.2*topLight+rippleSpecular*.22)*effectWeight(9);
        surfaceLight+=meniscusRim*topSpecular*.16;
        surfaceLight+=foamSignal*(float3(.28,.31,.30)*topLight+topSpecular*.15);
        float grazingOpacity=.35*fresnel;
        // The legacy opacity lift adds a pale band when glass is blended in
        // linear MAIN. Keep the authored opacity and the Fresnel reflection.
        if(isPreExposedLinearScene(textureFlags))grazingOpacity=0;
        glassAlpha=saturate(Appearance.x+grazingOpacity);
        float3 diffuseGlassLight=illumination;
#ifndef DBL_NATIVE_GLASS
        if(linearClearGlass){
            // Clear glass scatters little ambient light across the whole
            // shell. Leave direct diffuse, highlights and transmission separate.
            diffuseGlassLight=max(0,illumination-ambientLighting*(.75*effectWeight(13)));
        }
#endif
        glass=glassPigment*.3*diffuseGlassLight;
        glassHighlight=specular*.35;
        // A restrained coating tint with deliberately broad, strong wet highlights
        // its existing specular response. Keep transmission/refraction untouched.
        float3 wetTint=neutralGlass?float3(1,1,1):
            lerp(float3(1,1,1),saturate(LiquidColor.rgb),wet*lerp(.08,.70,saturate(WetInfo.w)));
        glass*=wetTint;glassHighlight*=wetTint;
        glass+=wetSpecular*(lerp(.9,1.8,saturate(WetInfo.w))*wet);
        wearLighting=diffuseGlassLight;
        if(GlassColor.w>=2) {
            // CS lights legacy material cubemaps with the surface's direct and ambient diffuse light.
            const bool litAuthoredCube=(textureFlags&4096)!=0 && isPreExposedLinearScene(textureFlags);
            if(!liquidOnlyDirect){
                float3 reflected=Environment.SampleLevel(EnvironmentSampler,reflect(-worldView,worldNormal),0).rgb;
                if(litAuthoredCube)reflected*=illumination;
                reflectedLight=max(0,reflected)*max(0,EnvironmentData.x*MaterialData.x)*fresnel;
            }
            if(surface>0){
                float3 topReflected=Environment.SampleLevel(EnvironmentSampler,reflect(-worldView,worldReflectionNormal),0).rgb;
                if(litAuthoredCube)topReflected*=illumination;
                surfaceLight+=surface*max(0,topReflected)*max(0,EnvironmentData.x*MaterialData.x)*liquidFresnel*(1+.2*meniscusRim)*effectWeight(9);
            }
        }
    }
    // Self-lit liquid is independent of scene lights and is composed behind
    // glass using the existing liquid coverage. It adds no scene light/pass.
    float3 emission=RusticMapping.z>0 ? emissionPattern :
        (EmissionColor.w>0 ? EmissionColor.rgb*emissionPattern : liquidTint);
    liquid+=emission*LiquidEffects.x;
    reflectedLight*=effectWeight(11);
    reflectedLight*=(1-wear*.65)*(1+1.5*wet);
    glass*=effectWeight(17);glassAlpha*=effectWeight(17);reflectedLight*=effectWeight(17);wear*=effectWeight(17);
    // Surface highlights are reflected radiance, independent of shell opacity.
    // Keep authored material response, wear occlusion and the glass feature gate.
    glassHighlight*=effectWeight(17)*(1-wear);
    if(!neutralGlass && Appearance.y<=.5 && LiquidEffects.x>0)
        glass+=LiquidColor.rgb*(0.20*LiquidEffects.x);
    if(clearPreview){
        // Thin only the smooth glass. The separate wear mask keeps its original
        // coverage, and reflected highlights and the liquid keep their color.
        glassAlpha*=.40;
        glass=dot(glass,luminance).xxx;
        wearLighting=dot(wearLighting,luminance).xxx;
    }
    float oldGlassAlpha=glassAlpha;
    glassAlpha=wear+oldGlassAlpha*(1-wear);
    glass=(wearColor*wearLighting*wear+glass*oldGlassAlpha*(1-wear))/max(glassAlpha,.001);
    // Opaque native vessels retain their original walls; only the interior
    // proxy contributes liquid through an opening. No proxy glass or wear.
    if(Appearance.y>.5){glassAlpha=0;glass=0;reflectedLight=0;glassHighlight=0;}
    // Front glass remains visible over the liquid instead of disappearing as
    // liquid opacity grows. Both terms use straight-alpha output blending.
    // A colored deposit on the INNER wall, behind the original glass detail.
    // Actual contact history gates it: dry glass and submerged pixels get zero.
    float filmAlpha=.65*saturate(WetInfo.w)*wet*effectWeight(17)*(Appearance.y>.5?0:1);
    float3 filmColor=(neutralGlass?glassPigment:max(0,LiquidColor.rgb))*wearLighting;
    float3 coatingTint=neutralGlass?float3(1,1,1):
        lerp(float3(1,1,1),saturate(LiquidColor.rgb),wet*.65*saturate(WetInfo.w)*effectWeight(17));
    liquidAlpha*=1+VisualSurface.y; surfaceLight*=1+VisualSurface.y;
    glassHighlight*=(1+VisualSurface.x); reflectedLight*=(1+VisualSurface.x);
    glassAlpha*=1+VisualSurface.z; glassHighlight*=1+VisualSurface.z; reflectedLight*=1+VisualSurface.z;
    glassAlpha=sceneGlassOpacity(glassAlpha,textureFlags);
    float underAlpha=filmAlpha+liquidAlpha*(1-filmAlpha);
    float3 underColor=filmColor*filmAlpha+(liquid*liquidAlpha+surfaceLight)*(1-filmAlpha);
    float alpha=glassAlpha+underAlpha*(1-glassAlpha);
    float3 premul=glass*glassAlpha+underColor*(1-glassAlpha)+reflectedLight+glassHighlight;
    // The native body is already in the target. Reserve its front-glass share
    // in the blend and let the following native pass add its reflections.
    if(Appearance.y>.5){
        float transmission=1-Appearance.x;
        premul*=transmission;
        alpha*=transmission;
    }
    // Fog only bottle radiance and its occluded share. Captured scenery already carries fog.
    float3 fogColor=p.fog.rgb;float fogAmount=saturate(p.fog.w);
    const bool preExposed=isPreExposedLinearScene(textureFlags);
    if(preExposed){
        fogAmount=saturate(p.sceneFog.w);
        if(fogAmount>0)fogColor=decodeLegacySRGB(p.sceneFog.rgb);
    }else
        csConvertFog(fogColor,fogAmount);
    premul=lerp(premul,fogColor*alpha,fogAmount);
    // Store the bottle's radiance in the same domain as the captured MAIN image.
    const float sceneScale=glassRadianceScale(textureFlags);
    if(preExposed && isfinite(p.fogFade) && p.fogFade>0)
        premul*=p.fogFade;
    premul=encodeBottleRadiance(premul,sceneScale);
#ifndef DBL_NO_REFRACTION
    float environmentWeight=0;float3 liquidEnvironment=0;
    if(Refraction.x>0){
        // Glass can displace the background even on a ray that misses the liquid.
        UseDownsampledScene=TraceSettings.y;
        float3 baseNormal=safeNormalize(p.normal,normal);
        float normalScale=max(0,1+TraceSettings.w);
        float3 detailDelta=(normal-baseNormal)*normalScale;
        float resScale=clamp(Viewport.w*(1.0/1080.0),.75,2.5);
        float3 opticalNormal=safeNormalize(baseNormal+detailDelta*(1+4.5*resScale),baseNormal);
        float3 viewNormal=mul(p.viewBasis,opticalNormal);
        viewNormal/=max(length(viewNormal),.0001);
        float2 shift=float2(viewNormal.x,-viewNormal.y)*Refraction.w*(1+LiquidEffects.y)*(.4+.6*saturate(thickness));
        float3 surfaceBump=detailDelta*(.36*saturate(dot(-dir,baseNormal)*2.5)*effectWeight(0));
        // Fallout wet-film optics: coating bend plus its screen-space thickness
        // gradient, sharing the existing scene sample and foreground checks.
#ifndef DBL_NO_WET_REFRACTION
        [branch] if(quadAnyPositive(wet)){
            float2 filmGradient=float2(ddx(wet),ddy(wet));
            float2 filmShift=(float2(viewNormal.x,-viewNormal.y)*wet*2.4
                +clamp(filmGradient*24,-1.2,1.2)*wet)*saturate(Refraction.w/4);
            filmShift*=lerp(1,3,saturate(WetInfo.w));
            filmShift*=min(1,lerp(4,12,saturate(WetInfo.w))/max(length(filmShift),.0001));
            shift+=filmShift;
        }
#endif
        shift*=effectWeight(0);
        float4 currentClip=p.clipOrigin+p.clipX*p.local.x+p.clipY*p.local.y+p.clipZ*p.local.z;
        float2 currentNdc=currentClip.xy/max(abs(currentClip.w),1e-6)*sign(currentClip.w);
        float2 ndcPerPixel=float2(ddx(currentNdc.x),ddy(currentNdc.y));
#ifndef DBL_NO_LIQUID_LENS
        [branch] if(detailLOD>0 && Appearance.w<.5 && lengthWet>0 && wetEntry<1e29){
        float3 lensTarget,exitPoint,outgoing;
        // Refine the first air-to-liquid crossing, not a far-wall cylinder entry.
        float lo=max(0,wetEntry-wetEntryStep),hi=wetEntry+wetEntryStep;
        bool entryValid=false;
        [branch] if(liquidBoundary(p.localEye+dir*lo)>=0){
            entryValid=liquidBoundary(p.localEye+dir*hi)<0;
        }
        if(entryValid){int segment=0;float4 endpoints=0;[loop]for(int j=0;j<7;++j){float mid=(lo+hi)*.5;
            if(cachedLiquidBoundary(p.localEye+dir*mid,segment,endpoints)>0)lo=mid;else hi=mid;}}
        float3 entry=p.localEye+dir*hi;
        bool reflected=false;
        bool valid=entryValid && traceLiquidLens(entry,dir,GlassColor.w>=2?2:0,exitPoint,outgoing,reflected,surfaceBump);
        float screenWeight=0;
        if(valid){
            float3 forward=safeNormalize(p.viewBasis[2],float3(0,0,1));
            forward*=dot(forward,dir)<0?-1:1;
            lensTarget=liquidBackgroundTarget(exitPoint,outgoing,forward);
            float4 clip=p.clipOrigin+p.clipX*lensTarget.x+p.clipY*lensTarget.y+p.clipZ*lensTarget.z;
            if(clip.w*currentClip.w>0&&abs(clip.w)>1e-6&&all(abs(ndcPerPixel)>1e-8)){
                float2 lensPixels=(clip.xy/clip.w-currentNdc)/ndcPerPixel;
                float2 projected=p.position.xy+(clip.xy/clip.w-currentNdc)/ndcPerPixel;
                float edge=min(min(projected.x-Viewport.x,projected.y-Viewport.y),
                    min(Viewport.x+Viewport.z-projected.x,Viewport.y+Viewport.w-projected.y));
                screenWeight=smoothstep(0,.2,dot(outgoing,forward));
                if(reflected)screenWeight*=smoothstep(0,8,edge);
                float lensWeight=smoothstep(0,.3,lengthWet)*screenWeight*saturate(Refraction.w/4)*detailLOD;
                // A small fixed pixel cap destroys the lens's negative image
                // slope. Bound pathological projections by viewport extent,
                // leaving normal bottle-scale inversion intact.
                shift+=clamp(lensPixels,-Viewport.zw*.5,Viewport.zw*.5)*lensWeight;
                if(lensWeight>0)UseDownsampledScene=TraceSettings.z;
            }
        }
        if(reflected && GlassColor.w>=2){
            environmentWeight=(1-screenWeight)*smoothstep(0,.3,lengthWet)*saturate(Refraction.w/4);
            float3 worldRay=safeNormalize(mul(p.basis,outgoing),float3(0,0,1));
            float3 rawEnv=Environment.SampleLevel(EnvironmentSampler,worldRay,0).rgb;
            if((textureFlags&4096)!=0 && preExposed)rawEnv*=glassIllumination;
            liquidEnvironment=max(0,rawEnv)*max(0,EnvironmentData.x*MaterialData.x);
            liquidEnvironment=lerp(liquidEnvironment,fogColor,fogAmount);
            if(preExposed && isfinite(p.fogFade) && p.fogFade>0)liquidEnvironment*=p.fogFade;
            liquidEnvironment=encodeBottleRadiance(liquidEnvironment,sceneScale);
        }
        }
#endif
        environmentWeight*=detailLOD;
#ifdef DBL_NO_LIQUID_ENVIRONMENT
        environmentWeight=0;
#endif
        // The upscaler reads only the pixel centers covered by this viewport.
        int4 sceneBounds=SceneTexelBounds(Viewport);
        float2 upperSceneBound=max(sceneBounds.xy+.5,sceneBounds.zw+.499);
        float2 target=clamp(p.position.xy+shift,sceneBounds.xy+.5,upperSceneBound);
        #ifdef DBL_OPTICAL
        float3 tint=lerp(float3(1,1,1),float3(1,.28,.38),1-exp(-lengthWet*.10));
        // Reallocate the same attenuated image weight; do not add a second
        // unbent scene image or modify material opacity/absorption.
        float3 imageWeight=tint*coatingTint*(1-alpha)*effectWeight(15);
        return opticalResult(premul+imageWeight*liquidEnvironment*environmentWeight,
            imageWeight*(1-environmentWeight),target,p.position.z);
#else
        if(Refraction.x==5){
            // This image was captured before the menu model. World depth has
            // no meaning for the menu camera, so sample only the warped color.
            float3 background=SceneColor.SampleLevel(SceneSampler,target/Refraction.yz,UseDownsampledScene).rgb;
            return float4(premul+lerp(background,liquidEnvironment,environmentWeight)*(1-alpha),1);
        }
        // Reject all four bilinear footprint taps if any belongs to foreground.
        int2 corner=int2(floor(target-.5));bool foreground=false;
        [unroll]for(int y=0;y<2;y++)[unroll]for(int x=0;x<2;x++){
            int2 pixel=clamp(corner+int2(x,y),sceneBounds.xy,sceneBounds.zw);
            foreground=foreground||(orderedSceneDepth(SceneDepth.Load(int3(pixel,0)))<orderedSceneDepth(p.position.z)-1e-5);
        }
        if(foreground)target=p.position.xy;
#ifdef DBL_LIVE_COMPOSITE_PROBE
        // Opaque diagnostic only: scenery visible over this region identifies
        // a later engine write, not alpha transmission in this pixel shader.
        if(lengthWet>.15)return foreground?float4(1,0,1,1):float4(0,1,1,1);
#endif
        float3 transmitted=lerp(sampleRefractionScene(target,Refraction.yz,p.position.z),liquidEnvironment,environmentWeight);
        transmitted*=lerp(float3(1,1,1),float3(1,.28,.38),1-exp(-lengthWet*.10));
        transmitted*=coatingTint;
        return float4(premul+transmitted*(1-alpha),1);
#endif
    }
#endif
#ifdef DBL_OPTICAL
    return opticalResult(premul,(1-alpha).xxx*effectWeight(15)*coatingTint,p.position.xy,p.position.z);
#else
    float3 straightColor=premul/max(alpha,.001);
    straightColor=encodeInventoryRadiance(straightColor,textureFlags);
    return float4(straightColor,alpha);
#endif
}
#ifdef DBL_NATIVE_GLASS
#undef PSMain
struct NativeLiquidOutput {float4 color:SV_TARGET;float depth:SV_Depth;};
NativeLiquidOutput PSMain(Pixel p){NativeLiquidOutput o;o.color=PSNativeLiquidColor(p);o.depth=NativeLiquidDepth;return o;}
#endif
#endif


