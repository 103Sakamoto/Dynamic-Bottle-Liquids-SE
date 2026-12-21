Texture2D<float4> surfaceNormal : register(t1);
Texture2D<float4> scene : register(t15);
Texture2D<float> sceneDepth : register(t14);
Texture2D<float4> levels : register(t13);
SamplerState baseSampler : register(s0);
SamplerState normalSampler : register(s1);
SamplerState linearClamp : register(s15);
#include "RefractionCamera.hlsli"
#include "SceneViewport.hlsli"

cbuffer Shell : register(b10) {
    float2 strength; float2 size;
    float4 viewport;
    float projectionDepth;
    float normalMode;
    float normalScale;
};
struct Pixel { float4 fog:COLOR1; float4 position : SV_POSITION; float3 local : TEXCOORD0; nointerpolation float3 localEye : TEXCOORD1; float3 world : TEXCOORD2; nointerpolation float3x3 basis : TEXCOORD3; float3 normal : TEXCOORD6; float2 uv:TEXCOORD7; float3 tangent:TEXCOORD8; float3 bitangent:TEXCOORD9; nointerpolation float3x3 viewBasis:TEXCOORD10; nointerpolation float4 clipOrigin:TEXCOORD13; nointerpolation float4 clipX:TEXCOORD14; nointerpolation float4 clipY:TEXCOORD15; nointerpolation float4 clipZ:TEXCOORD16; };
float4 main(Pixel p):SV_Target {
    float depthSign=size.x<0?-1:1;
    if(projectionDepth)depthSign=ProjectionDepthSign(depthSign);
    float2 extent=abs(size);
    float3 baseN=p.normal*rsqrt(max(dot(p.normal,p.normal),1e-8));
    float3 n=baseN;
    [branch] if(normalMode>.5 && normalScale>0){
        float4 mapped=normalMode>1.5?surfaceNormal.Sample(baseSampler,p.uv):surfaceNormal.Sample(normalSampler,p.uv);
        float3 rawT=mapped.xyz*2-1;
        float rawLen2=dot(rawT,rawT);
        float3 tanN=rawLen2>1e-2?rawT*rsqrt(rawLen2):float3(0,0,1);
        float3 detail=p.tangent*tanN.x+p.bitangent*tanN.y+p.normal*tanN.z;
        float detLen2=dot(detail,detail);
        float3 detailN=detLen2>1e-8?detail*rsqrt(detLen2):baseN;
        float3 bumped=baseN+(detailN-baseN)*normalScale;
        n=bumped*rsqrt(max(dot(bumped,bumped),1e-8));
    }
    float facing=dot(baseN,p.localEye-p.local)>=0?1:-1;
    float3 viewBase=mul(p.viewBasis,baseN);
    viewBase*=rsqrt(max(dot(viewBase,viewBase),1e-8))*facing;
    float3 viewN=mul(p.viewBasis,n);
    float3 smoothView=viewN*rsqrt(max(dot(viewN,viewN),1e-8))*facing;
    float resScale=clamp(viewport.w*(1.0/1080.0),.75,2.5);
    float2 slope=(viewBase.xy+3.5*resScale*(smoothView.xy-viewBase.xy))*strength.x;
    int4 bounds=SceneTexelBounds(viewport);
    float2 upperBound=max(bounds.xy+.5,bounds.zw+.499);
    float2 pixel=clamp(p.position.xy+4*slope*float2(1,-1),bounds.xy+.5,upperBound);
    int2 corner=int2(floor(pixel-.5));
    bool foreground=false;
    [unroll]for(int y=0;y<2;y++)[unroll]for(int x=0;x<2;x++)
        foreground=foreground||(depthSign*sceneDepth.Load(int3(clamp(corner+int2(x,y),bounds.xy,bounds.zw),0))<depthSign*p.position.z-.00001);
    float4 original=scene.Load(int3(int2(p.position.xy),0));
    if(foreground)return original;
    if(strength.y>=1){
        uint w,h,count;levels.GetDimensions(0,w,h,count);
        if(count>0){
            uint mip=min((uint)max(0,round(strength.y)-1),count-1);
            levels.GetDimensions(mip,w,h,count);
            if(w>0&&h>0){
                int2 start=int2(floor(pixel/extent*float2(w,h)-.5));bool safe=true;
                [unroll]for(int j=0;j<2;j++)[unroll]for(int i=0;i<2;i++)
                    safe=safe && levels.Load(int3(clamp(start+int2(i,j),0,int2(w,h)-1),mip)).a>=depthSign*p.position.z-.00001;
                if(safe)return float4(levels.SampleLevel(linearClamp,pixel/extent,mip).rgb,original.a);
            }
        }
    }
    return float4(scene.SampleLevel(linearClamp,pixel/extent,0).rgb,original.a);
}
