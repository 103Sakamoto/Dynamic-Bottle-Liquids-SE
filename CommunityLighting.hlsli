// DBL's lighting view. The runtime verifies the native layouts and supplies
// register indices. The shader enters this path only with matching live bindings.
struct CSLight {
    float3 color; float fade;
    float radius, invRadius, fadeZone, sizeBias;
    float4 positionWS;
    uint4 roomFlags;
    uint flags, shadowIndex, localShadowIndex, pad;
};
struct CSOpenLight {
    float4 colorAndFade, falloff, positionWS, otherEye;
    uint4 roomFlags, metadata;
};
struct CSNativeShadow {
    column_major float4x4 projection;
    float4 parameters, originAndFalloff;
};
cbuffer CSStrict : register(b3) { uint4 CSStrictHeader; uint4 CSStrictBody[91]; };
cbuffer CSShared : register(b5) { uint4 CSSceneData[256]; };
cbuffer CSFeatures : register(b6) { uint4 CSFeatureData[256]; };
cbuffer CSLayout : register(b11) {
    uint4 CSLightLayout, CSSceneLayout, CSLinearLayout;
    uint4 CSLegacyGamma, CSLightMultipliers, CSOpenLayout;
};
StructuredBuffer<CSLight> CSLights : register(t35);
StructuredBuffer<uint> CSList : register(t36);
StructuredBuffer<uint4> CSGrid : register(t37);
StructuredBuffer<CSOpenLight> CSOpenLights : register(t39);
StructuredBuffer<CSNativeShadow> CSNativeShadows : register(t44);

bool csLighting() {
#if defined(DBL_CS_PREEXPOSED_ONLY) || defined(DBL_CS_OPEN_ONLY)
    return true;
#elif defined(DBL_VANILLA_ONLY)
    return false;
#else
    return ((uint)Eye.w & 4) != 0;
#endif
}
uint csSceneWord(uint offset) { return CSSceneData[offset / 4][offset % 4]; }
uint csFeatureWord(uint offset) { return CSFeatureData[offset / 4][offset % 4]; }
float csFeatureFloat(uint offset) { return asfloat(csFeatureWord(offset)); }
bool csLegacy() {
#if defined(DBL_CS_PREEXPOSED_ONLY) || defined(DBL_CS_OPEN_ONLY) || defined(DBL_VANILLA_ONLY)
    return false;
#else
    return CSLightLayout.z == 1;
#endif
}
bool csPreExposed() {
#if defined(DBL_CS_PREEXPOSED_ONLY)
    return true;
#elif defined(DBL_CS_OPEN_ONLY) || defined(DBL_VANILLA_ONLY)
    return false;
#else
    return CSLightLayout.z == 2;
#endif
}
bool csOpen() {
#if defined(DBL_CS_OPEN_ONLY)
    return true;
#elif defined(DBL_CS_PREEXPOSED_ONLY) || defined(DBL_VANILLA_ONLY)
    return false;
#else
    return CSLightLayout.z == 3;
#endif
}
bool csLinear()
{
    return csPreExposed() ? csSceneWord(CSSceneLayout.w) == 1 : csFeatureWord(CSLinearLayout.x) != 0;
}

float csPreExposureScale()
{
    if (!csLighting() || !csPreExposed() || !csLinear() || CSOpenLayout.w == 0u) return 1;
    const float scale = asfloat(csSceneWord(CSOpenLayout.z));
    const float inverse = asfloat(csSceneWord(CSOpenLayout.w));
    if (!isfinite(scale) || !isfinite(inverse) ||
        scale < 1e-20 || scale > 65504 || inverse <= 0 ||
        abs(scale * inverse - 1) > 0.001) return 1;
    return scale;
}

float3 csOpenWorkingColor(float3 color, bool alreadyLinear)
{
    if (!csLinear()) return color;
    if (!alreadyLinear) {
        color = max(0, color);
        color = lerp(color / 12.92, pow((color + .055) / 1.055, 2.4), step(.04045, color));
    }
    if (csFeatureWord(CSLinearLayout.w)) {
        // Linear sRGB to ACEScg (AP1).
        color = mul(float3x3(.6131, .3395, .0474, .0702, .9163, .0135, .0206, .1096, .8698), color);
    }
    return color;
}

float3 csAmbient(float3 value)
{
    const float scale = csFeatureFloat(CSLightMultipliers.z);
    if (csPreExposed()) return value * scale;
    if (csOpen()) {
        const float linearScale = csLinear() ? csFeatureFloat(CSOpenLayout.x) : 1;
        return csOpenWorkingColor(value, false) * scale * linearScale;
    }
    return csLinear() ? pow(abs(value), max(csFeatureFloat(CSLegacyGamma.x), 1e-4)) * scale : value;
}

float3 csDirectional(float3 value)
{
    const float scale = csFeatureFloat(CSLightMultipliers.y);
    if (csPreExposed()) return value * scale;
    const bool linearLighting = csLinear();
    const bool alreadyLinear = csFeatureWord(CSLinearLayout.y) != 0;
    if (csOpen()) return csOpenWorkingColor(value, alreadyLinear) * scale * (linearLighting && !alreadyLinear ? 3.14159265 : 1);
    if (!linearLighting || alreadyLinear) return value;
    const float undo = csSceneWord(CSSceneLayout.z) ? 1 : csFeatureFloat(CSLinearLayout.z);
    return pow(abs(value / max(undo, 1e-5)), max(csFeatureFloat(CSLegacyGamma.y), 1e-4)) * (3.14159265 * scale * undo);
}

void csConvertFog(inout float3 color, inout float alpha)
{
    if (!csLighting() || !csLinear()) return;
    if (csLegacy()) {
        color = pow(abs(color), max(csFeatureFloat(CSLegacyGamma.z), 1e-4));
        if (alpha > 0) alpha = pow(alpha, max(csFeatureFloat(CSLegacyGamma.w), 1e-4));
    } else if (csOpen()) {
        color = csOpenWorkingColor(color, false);
    }
    // Recent frameworks apply their fog domain separately. Keep the existing
    // DBL fog here and let the usual scene pre-exposure apply to the output.
}

uint csStrictCount() { return min(CSStrictHeader.x, 15u); }

uint2 csCluster(float2 pixel, float viewDepth)
{
    uint count, stride;
    CSGrid.GetDimensions(count, stride);
    const float4 camera = asfloat(CSSceneData[CSSceneLayout.x]);
    const uint3 size = CSFeatureData[CSLightLayout.w].xyz;
    if (count == 0 || any(size == 0) || camera.y <= 0 || camera.x <= camera.y ||
        (csOpen() && csFeatureWord(CSOpenLayout.y) == 0))
        return 0;
    const float z = max(viewDepth, camera.y);
    const float2 inverseSize = asfloat(CSSceneData[CSSceneLayout.y]).zw;
    const float2 uv = all(Viewport.zw > 0) ? (pixel - Viewport.xy) / Viewport.zw : pixel * inverseSize;
    if (any(uv < 0) || any(uv >= 1)) return 0;
    const uint3 cell = uint3(uv * size.xy, log(z / camera.y) * size.z / log(camera.x / camera.y));
    if (any(cell >= size)) return 0;
    const uint index = cell.x + size.x * (cell.y + size.y * cell.z);
    if (index >= count) return 0;
    uint2 range = CSGrid[index].xy;
    uint listSize;
    CSList.GetDimensions(listSize, stride);
    if (range.x >= listSize) return 0;
    range.y = min(min(range.y, 256u), listSize - range.x);
    return range;
}

CSLight csUnpack(float4 color, float4 falloff, float4 position, uint4 rooms, uint4 metadata)
{
    CSLight light;
    light.color = color.xyz;
    light.fade = color.w;
    light.radius = falloff.x;
    light.invRadius = falloff.y;
    light.fadeZone = falloff.z;
    light.sizeBias = falloff.w;
    light.positionWS = position;
    light.roomFlags = rooms;
    light.flags = metadata.x;
    light.shadowIndex = metadata.y;
    light.localShadowIndex = metadata.z;
    light.pad = metadata.w;
    return light;
}

bool csNativeShadowAtCount(CSLight light, uint count, uint stride, out CSNativeShadow shadow)
{
    shadow = (CSNativeShadow)0;
    const uint engineMask = 2u, shadowCaster = 8u, cachedShadow = 16u;
    if (!csPreExposed() || light.shadowIndex >= 4 ||
        (light.flags & (engineMask | shadowCaster | cachedShadow)) != (engineMask | shadowCaster))
        return false;
    if (light.shadowIndex >= count || stride != 96) return false;
    shadow = CSNativeShadows[light.shadowIndex];
    return shadow.parameters.y > 0;
}

bool csNativeShadowAt(CSLight light, out CSNativeShadow shadow)
{
    uint count = 0, stride = 0;
    if (csPreExposed()) CSNativeShadows.GetDimensions(count, stride);
    return csNativeShadowAtCount(light, count, stride, shadow);
}

uint csLightTableCount()
{
    uint count, stride;
    if (csOpen()) CSOpenLights.GetDimensions(count, stride);
    else CSLights.GetDimensions(count, stride);
    return count;
}

bool csStrictLightAt(uint index, out CSLight light)
{
    const uint stride = max(CSLightLayout.y, 2u);
    const uint first = clamp(CSLightLayout.x + stride * index, 1u, 89u);
    const uint roomRow = min(first + stride - 2u, 90u);
    light = csUnpack(asfloat(CSStrictBody[first - 1u]), asfloat(CSStrictBody[first]),
        asfloat(CSStrictBody[first + 1u]), CSStrictBody[roomRow - 1u], CSStrictBody[roomRow]);
    return (light.flags & 512u) == 0 && light.radius > 0 && light.fade > 0;
}

void csClusterLightSphere(uint id, out float3 positionWS, out float radius)
{
    if (csOpen()) {
        radius = CSOpenLights[id].falloff.x;
        positionWS = CSOpenLights[id].positionWS.xyz;
    } else {
        radius = CSLights[id].radius;
        positionWS = CSLights[id].positionWS.xyz;
    }
}

bool csFinishClusterLight(uint id, float3 positionWS, float radius, out CSLight light)
{
    light = (CSLight)0;
    const uint flags = csOpen() ? CSOpenLights[id].metadata.x : CSLights[id].flags;
    if ((flags & 512u) != 0 || radius <= 0) return false;
    const int room = asint(CSStrictHeader.y);
    if (csOpen()) {
        const float4 cf = CSOpenLights[id].colorAndFade;
        if (cf.w <= 0) return false;
        [branch] if ((flags & 1u) != 0 && room >= 0) {
            const uint uroom = (uint)room;
            if (uroom >= 128u) return false;
            const uint4 rf = CSOpenLights[id].roomFlags;
            const uint word = (uroom < 64u) ? ((uroom < 32u) ? rf.x : rf.y)
                                            : ((uroom < 96u) ? rf.z : rf.w);
            if ((word & (1u << (uroom & 31u))) == 0) return false;
        }
        const float4 fo = CSOpenLights[id].falloff;
        const uint4 md = CSOpenLights[id].metadata;
        light.color = cf.xyz; light.fade = cf.w;
        light.radius = radius; light.invRadius = fo.y; light.fadeZone = fo.z; light.sizeBias = fo.w;
        light.positionWS = float4(positionWS, 1);
        light.flags = flags; light.shadowIndex = md.y; light.localShadowIndex = md.z;
        return true;
    }
    const float fade = CSLights[id].fade;
    if (fade <= 0) return false;
    [branch] if ((flags & 2u) != 0) {
        const uint sIdx = CSLights[id].shadowIndex;
        const bool masked = sIdx < 32u && (CSStrictHeader.z & (1u << sIdx)) != 0;
        [branch] if (!masked) {
            CSLight probe = (CSLight)0;
            probe.flags = flags; probe.shadowIndex = sIdx;
            CSNativeShadow shadow;
            if (!csNativeShadowAt(probe, shadow)) return false;
        }
        light.shadowIndex = sIdx;
    }
    [branch] if ((flags & 1u) != 0 && room >= 0) {
        const uint uroom = (uint)room;
        if (uroom >= 128u) return false;
        const uint4 rf = CSLights[id].roomFlags;
        const uint word = (uroom < 64u) ? ((uroom < 32u) ? rf.x : rf.y)
                                        : ((uroom < 96u) ? rf.z : rf.w);
        if ((word & (1u << (uroom & 31u))) == 0) return false;
    }
    light.color = CSLights[id].color;
    light.fade = fade;
    light.radius = radius;
    light.invRadius = CSLights[id].invRadius;
    light.fadeZone = CSLights[id].fadeZone;
    light.sizeBias = CSLights[id].sizeBias;
    light.positionWS = float4(positionWS, 1);
    light.flags = flags;
    if ((flags & 16u) != 0) light.localShadowIndex = CSLights[id].localShadowIndex;
    return true;
}

bool csLightAt(uint index, uint offset, uint tableCount, out CSLight light)
{
    light = (CSLight)0;
    const uint strictCount = csStrictCount();
    if (index < strictCount) return csStrictLightAt(index, light);
    const uint id = CSList[offset + index - strictCount];
    if (id >= tableCount) return false;
    float3 pos; float rad;
    csClusterLightSphere(id, pos, rad);
    return csFinishClusterLight(id, pos, rad, light);
}

float csAttenuationCached(float distance, float dist2, CSLight light, bool linearLighting)
{
    [branch] if (csPreExposed() && (light.flags & 32u) != 0)
        return 3.14159265 * light.sizeBias / max(dist2 + light.sizeBias, 1e-6);
    const float t = saturate(distance * light.invRadius);
    const float regular = 1 - t * t;
    [branch] if (csOpen() && (light.flags & 4096u) != 0) {
        const float squared = regular * regular;
        return squared * squared;
    }
    [branch] if ((light.flags & 1024u) != 0) {
        const float edge = saturate((light.radius - distance) * light.fadeZone);
        return (3920 / max(dist2 + light.sizeBias, 1e-6)) * edge * edge * (3 - 2 * edge);
    }
    return (!csLegacy() && linearLighting) ? pow(max(regular, 0), 1.6) : regular;
}

float csAttenuation(float distance, CSLight light)
{
    return csAttenuationCached(distance, distance * distance, light, csLinear());
}

float3 csLightColorCached(CSLight light, float pointMult, bool linearLighting, bool acesCg)
{
    const bool alreadyLinear = (light.flags & 2048) != 0;
    if (csPreExposed()) return light.color * (pointMult * light.fade);
    if (csOpen()) {
        float3 color = light.color;
        if (linearLighting) {
            if (!alreadyLinear) {
                color = max(0, color);
                color = lerp(color / 12.92, pow((color + .055) / 1.055, 2.4), step(.04045, color));
            }
            if (acesCg) {
                color = mul(float3x3(.6131, .3395, .0474, .0702, .9163, .0135, .0206, .1096, .8698), color);
            }
        }
        const float mult = linearLighting && alreadyLinear ? csFeatureFloat(CSLightMultipliers.w) : pointMult;
        return color * (mult * light.fade * (linearLighting && !alreadyLinear ? 3.14159265 : 1));
    }
    return linearLighting && !alreadyLinear
        ? pow(abs(light.color), max(csFeatureFloat(CSLegacyGamma.y), 1e-4)) * (3.14159265 * pointMult * light.fade)
        : light.color * light.fade;
}

float3 csLightColor(CSLight light)
{
    return csLightColorCached(light, csFeatureFloat(CSLightMultipliers.x), csLinear(),
        !csPreExposed() && csFeatureWord(CSLinearLayout.w) != 0);
}
