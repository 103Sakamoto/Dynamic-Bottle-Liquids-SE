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
cbuffer CSStrict : register(b3) { uint4 CSStrictData[92]; };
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

bool csLighting() { return ((uint)Eye.w & 4) != 0; }
uint csSceneWord(uint offset) { return CSSceneData[offset / 4][offset % 4]; }
uint csFeatureWord(uint offset) { return CSFeatureData[offset / 4][offset % 4]; }
float csFeatureFloat(uint offset) { return asfloat(csFeatureWord(offset)); }
bool csLegacy() { return CSLightLayout.z == 1; }
bool csPreExposed() { return CSLightLayout.z == 2; }
bool csOpen() { return CSLightLayout.z == 3; }
bool csLinear()
{
    return csPreExposed() ? csSceneWord(CSSceneLayout.w) == 1 : csFeatureWord(CSLinearLayout.x) != 0;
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
    return csLinear() ? pow(abs(value), csFeatureFloat(CSLegacyGamma.x)) * scale : value;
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
    return pow(abs(value / max(undo, 1e-5)), csFeatureFloat(CSLegacyGamma.y)) * (3.14159265 * scale * undo);
}

void csConvertFog(inout float3 color, inout float alpha)
{
    if (!csLighting() || !csLinear()) return;
    if (csLegacy()) {
        color = pow(abs(color), csFeatureFloat(CSLegacyGamma.z));
        alpha = pow(alpha, csFeatureFloat(CSLegacyGamma.w));
    }
    // Recent frameworks apply their fog domain separately. Keep the existing
    // DBL fog here and let the usual scene pre-exposure apply to the output.
}

uint csStrictCount() { return min(CSStrictData[0].x, 15u); }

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

bool csNativeShadowAt(CSLight light, out CSNativeShadow shadow)
{
    shadow = (CSNativeShadow)0;
    const uint engineMask = 2u, shadowCaster = 8u, cachedShadow = 16u;
    if (!csPreExposed() || light.shadowIndex >= 4 ||
        (light.flags & (engineMask | shadowCaster | cachedShadow)) != (engineMask | shadowCaster))
        return false;
    uint count, stride;
    CSNativeShadows.GetDimensions(count, stride);
    if (light.shadowIndex >= count || stride != 96) return false;
    shadow = CSNativeShadows[light.shadowIndex];
    return shadow.parameters.y > 0;
}

bool csLightAt(uint index, uint offset, out CSLight light)
{
    light = (CSLight)0;
    const uint strictCount = csStrictCount();
    if (index < strictCount) {
        const uint first = CSLightLayout.x + CSLightLayout.y * index;
        const uint roomRow = first + CSLightLayout.y - 2;
        light = csUnpack(asfloat(CSStrictData[first]), asfloat(CSStrictData[first + 1]),
            asfloat(CSStrictData[first + 2]), CSStrictData[roomRow], CSStrictData[roomRow + 1]);
    } else {
        uint count, stride;
        const uint id = CSList[offset + index - strictCount];
        if (csOpen()) {
            CSOpenLights.GetDimensions(count, stride);
            if (id >= count) return false;
            const CSOpenLight entry = CSOpenLights[id];
            light = csUnpack(entry.colorAndFade, entry.falloff, entry.positionWS, entry.roomFlags, entry.metadata);
        } else {
            CSLights.GetDimensions(count, stride);
            if (id >= count) return false;
            light = CSLights[id];
        }
    }
    if ((light.flags & 512) != 0 || light.radius <= 0 || light.fade <= 0) return false;
    if (index < strictCount) return true;
    if (!csOpen() && (light.flags & 2)) {
        if (light.shadowIndex < 32 && (CSStrictData[0].z & (1u << light.shadowIndex)) != 0) return true;
        // The transparent pass can lack a mask channel even though the engine
        // selected this caster. Continue through the room check if its map exists.
        CSNativeShadow shadow;
        if (!csNativeShadowAt(light, shadow)) return false;
    }
    const int room = asint(CSStrictData[0].y);
    if ((light.flags & 1) && room >= 0)
        return room < 128 && (light.roomFlags[room / 32] & (1u << (room % 32))) != 0;
    return true;
}

float csAttenuation(float distance, CSLight light)
{
    if (csPreExposed() && (light.flags & 32))
        return 3.14159265 * light.sizeBias / max(distance * distance + light.sizeBias, 1e-6);
    const float t = saturate(distance * light.invRadius);
    const float regular = 1 - t * t;
    if (csOpen() && (light.flags & 4096)) {
        const float squared = regular * regular;
        return squared * squared;
    }
    if (light.flags & 1024) {
        const float edge = saturate((light.radius - distance) * light.fadeZone);
        return (3920 / max(distance * distance + light.sizeBias, 1e-6)) * edge * edge * (3 - 2 * edge);
    }
    return (!csLegacy() && csLinear()) ? pow(regular, 1.6) : regular;
}

float3 csLightColor(CSLight light)
{
    const bool alreadyLinear = (light.flags & 2048) != 0;
    const float pointMult = csFeatureFloat(CSLightMultipliers.x);
    if (csPreExposed()) return light.color * (pointMult * light.fade);
    if (csOpen()) {
        const bool linearLighting = csLinear();
        const float mult = linearLighting && alreadyLinear ? csFeatureFloat(CSLightMultipliers.w) : pointMult;
        return csOpenWorkingColor(light.color, alreadyLinear) * (mult * light.fade * (linearLighting && !alreadyLinear ? 3.14159265 : 1));
    }
    return csLinear() && !alreadyLinear
        ? pow(abs(light.color), csFeatureFloat(CSLegacyGamma.y)) * (3.14159265 * pointMult * light.fade)
        : light.color * light.fade;
}
