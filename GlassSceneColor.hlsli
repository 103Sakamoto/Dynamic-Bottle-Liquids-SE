#if defined(DBL_CS_PREEXPOSED_ONLY) || defined(DBL_CS_OPEN_ONLY) || defined(DBL_VANILLA_ONLY)
// Specialized fast-path permutations: selected only when ShaderCompatibility
// verified the standard c4.w / c5.w / c10.xy constant-offset layout.
cbuffer GlassSceneColor : register(b9) {
    float CSGlassMipBias : packoffset(c4.w);
    uint CSTonemapOwner : packoffset(c5.w);
    uint2 SceneModeOrExposure : packoffset(c10.x);
};

bool usesPreExposedScene(uint flags)
{
    return (flags&128)!=0 && CSTonemapOwner==1u;
}

bool isPreExposedLinearScene(uint flags)
{
    return usesPreExposedScene(flags);
}

float sceneGlassOpacity(float alpha, uint flags)
{
    if(alpha<=0 || alpha>=1) return alpha;
    const bool linearScene=usesPreExposedScene(flags) ||
                           ((flags&256)!=0 && SceneModeOrExposure.x==1u);
    if(!linearScene) return alpha;
    return 1-pow(saturate(1-alpha),1.35);
}

float glassSurfaceMipBias(uint flags)
{
    if((flags&128)!=0 && isfinite(CSGlassMipBias) && CSGlassMipBias>=-16 && CSGlassMipBias<16)
        return CSGlassMipBias;
    return 0;
}

float glassRadianceScale(uint flags)
{
    if(!usesPreExposedScene(flags)) return 1;
    const float scale=asfloat(SceneModeOrExposure.x);
    const float inverse=asfloat(SceneModeOrExposure.y);
    if(!isfinite(scale) || !isfinite(inverse) ||
       scale<1e-20 || scale>65504 || inverse<=0 ||
       abs(scale*inverse-1)>0.001) return 1;
    return scale;
}

bool usesInventoryDisplayColor(uint flags)
{
    return (flags&1024)!=0 && CSTonemapOwner==1u;
}
#else
// General permutations (BottleForward, BottleDirectLiquid, BottleImmediate,
// BottleNativeLiquid, BottleOptical): support arbitrarily shifted CS 2.x / Open
// word offsets reflected into RusticMapping.w and direct CSShared b5 fallback.
cbuffer GlassSceneColor : register(b9) {
    uint4 GlassSceneWords[16];
};

uint glassSceneWord(uint index)
{
    const uint clamped=min(index,63u);
    return GlassSceneWords[clamped>>2u][clamped&3u];
}

uint4 glassSceneWordOffsets()
{
    const uint packed=(uint)max(0.0,RusticMapping.w);
    if(packed==0u) return uint4(19u,23u,40u,41u);
    return uint4(packed&63u,(packed>>6u)&63u,(packed>>12u)&63u,(packed>>18u)&63u);
}

bool usesPreExposedScene(uint flags)
{
    const uint4 words=glassSceneWordOffsets();
    return (flags&128)!=0 && glassSceneWord(words.y)==1u;
}

bool isPreExposedLinearScene(uint flags)
{
    if((flags&128)!=0) return usesPreExposedScene(flags);
    return csLighting() && csPreExposed() && csLinear();
}

float sceneGlassOpacity(float alpha, uint flags)
{
    if(alpha<=0 || alpha>=1) return alpha;
    const uint4 words=glassSceneWordOffsets();
    const bool linearScene=isPreExposedLinearScene(flags) ||
                           ((flags&256)!=0 && glassSceneWord(words.z)==1u);
    if(!linearScene) return alpha;
    return 1-pow(saturate(1-alpha),1.35);
}

float glassSurfaceMipBias(uint flags)
{
    if((flags&128)!=0){
        const uint4 words=glassSceneWordOffsets();
        if(words.x!=words.y){
            const float bias=asfloat(glassSceneWord(words.x));
            if(isfinite(bias) && bias>=-16 && bias<16) return bias;
        }
    }
    return 0;
}

float glassRadianceScale(uint flags)
{
    if((flags&128)!=0){
        if(!usesPreExposedScene(flags)) return 1;
        const uint4 words=glassSceneWordOffsets();
        const float scale=asfloat(glassSceneWord(words.z));
        const float inverse=asfloat(glassSceneWord(words.w));
        if(isfinite(scale) && isfinite(inverse) &&
           scale>=1e-20 && scale<=65504 && inverse>0 &&
           abs(scale*inverse-1)<=0.001) return scale;
        return 1;
    }
    return csPreExposureScale();
}

bool usesInventoryDisplayColor(uint flags)
{
    const uint4 words=glassSceneWordOffsets();
    return (flags&1024)!=0 && glassSceneWord(words.y)==1u;
}
#endif

float3 decodeLegacySRGB(float3 color)
{
    color=max(color,0);
    return lerp(color/12.92,pow((color+.055)/1.055,2.4),step(.04045,color));
}

float3 encodeInventoryRadiance(float3 radiance, uint flags)
{
    if(usesInventoryDisplayColor(flags))
        return pow(max(0,radiance),1.0/2.2);
    return radiance;
}

float3 encodeBottleRadiance(float3 radiance, float scale)
{
    return scale==1 ? radiance : clamp(radiance*scale,-65504,65504);
}
