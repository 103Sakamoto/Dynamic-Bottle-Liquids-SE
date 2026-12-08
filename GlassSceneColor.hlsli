cbuffer GlassSceneColor : register(b9) {
    // The source range starts at the preceding 16-register boundary.
    float CSGlassMipBias : packoffset(c4.w);
    uint CSTonemapOwner : packoffset(c5.w);
    uint2 SceneModeOrExposure : packoffset(c10.x);
};

bool usesPreExposedScene(uint flags)
{
    return (flags&128)!=0 && CSTonemapOwner==1;
}

float sceneGlassOpacity(float alpha, uint flags)
{
    if(alpha<=0 || alpha>=1) return alpha;
    // Community and Bottled select linear light when their Post Processing
    // owns the display transform. Open exposes the actual lighting switch.
    const bool linearScene=usesPreExposedScene(flags) ||
                           ((flags&256)!=0 && SceneModeOrExposure.x==1);
    if(!linearScene) return alpha;
    // Stock glass blends in gamma space. In linear MAIN the same transmission
    // can visually wash out darker authored glass. A conservative conversion
    // of the transmission approximates the stock appearance at that opacity.
    return 1-pow(1-alpha,1.35);
}

float glassSurfaceMipBias(uint flags)
{
    // Match the framework material samples. This is independent of the
    // scene mip used for liquid and glass refraction.
    if((flags&128)!=0 && CSGlassMipBias>=-16 && CSGlassMipBias<16)
        return CSGlassMipBias;
    return 0;
}

float glassRadianceScale(uint flags)
{
    // CS/Bottled encode newly shaded scene radiance before writing MAIN.
    // Open 2.25 only publishes a linear-lighting switch in this slot.
    if(!usesPreExposedScene(flags)) return 1;
    const float scale=asfloat(SceneModeOrExposure.x);
    const float inverse=asfloat(SceneModeOrExposure.y);
    if(!isfinite(scale) || !isfinite(inverse) ||
       scale<1e-20 || scale>65504 || inverse<=0 ||
       abs(scale*inverse-1)>0.001) return 1;
    return scale;
}

float3 decodeLegacySRGB(float3 color)
{
    color=max(color,0);
    return lerp(color/12.92,pow((color+.055)/1.055,2.4),step(.04045,color));
}

bool usesInventoryDisplayColor(uint flags)
{
    // CS puts menu models through WorkingToUI instead of scene pre-exposure.
    return (flags&1024)!=0 && CSTonemapOwner==1;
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
