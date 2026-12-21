// Only bound when the framework shadow data and texture types are verified.
struct CSLocalShadow {
    column_major float4x4 projection;
    float4 parameters, spot, origin;
};
struct CSOpenShadow {
    column_major float4x4 projection, inverseProjection;
    float4 parameters, atlasRect, fade;
};
StructuredBuffer<CSLocalShadow> CSLocalShadows : register(t40);
StructuredBuffer<CSOpenShadow> CSOpenShadows : register(t41);
Texture2DArray<float> CSPointDepth : register(t42);
Texture2D<float> CSPointAtlas : register(t43);
Texture2DArray<float> CSNativePointDepth : register(t45);

float csCompareDepth(Texture2DArray<float> maps, float2 uv, float receiver, uint slice, bool lower, bool dual, float4 rect)
{
    uint width = 0, height = 0, layers = 0;
    const bool atlas = all(rect.xy > 0);
    [branch] if (atlas) CSPointAtlas.GetDimensions(width, height);
    else maps.GetDimensions(width, height, layers);
    if (width < 2 || height < 2 || (!atlas && slice >= layers)) return 1;

    const float2 extent = float2(width, height);
    float2 lo = float2(0, dual && lower ? .5 : 0);
    float2 hi = float2(1, dual && !lower ? .5 : 1);
    if (atlas) {
        lo = rect.zw + lo * rect.xy;
        hi = rect.zw + hi * rect.xy;
        uv = rect.zw + uv * rect.xy;
    }
    const int2 low = max(0, int2(lo * extent));
    const int2 high = min(int2(extent) - 1, int2(hi * extent) - 1);
    const float2 texel = uv * extent - .5;
    const float2 weight = frac(texel);
    const int2 origin = int2(floor(texel));
    float lit = 0;
    [branch] if (atlas) {
        [unroll] for (uint i = 0; i < 4; ++i) {
            const int2 step = int2(i & 1, i >> 1);
            const int2 at = clamp(origin + step, low, high);
            const float depth = CSPointAtlas.Load(int3(at, 0));
            const float2 contribution = lerp(1 - weight, weight, step);
            lit += (depth >= receiver) * contribution.x * contribution.y;
        }
    } else {
        [unroll] for (uint i = 0; i < 4; ++i) {
            const int2 step = int2(i & 1, i >> 1);
            const int2 at = clamp(origin + step, low, high);
            const float depth = maps.Load(int4(at, slice, 0));
            const float2 contribution = lerp(1 - weight, weight, step);
            lit += (depth >= receiver) * contribution.x * contribution.y;
        }
    }
    return lit;
}

float csProjectedShadow(Texture2DArray<float> maps, float4 projected, float4 parameters, float exponent, uint slice, bool open, float4 rect)
{
    if (parameters.y <= 0) return open && parameters.y < 0 ? 0 : 1;
    const uint type = uint(parameters.x);
    if (type > 2) return 1;

    float2 uv = 0;
    float receiver = 0;
    float weight = 1;
    bool lower = false;
    bool dual = false;

    [branch] if (type == 0) {
        if (projected.w <= 1e-4) return 0;
        const float3 cone = projected.xyz / projected.w;
        const float r2 = dot(cone.xy, cone.xy);
        if (r2 >= 1 || cone.z < 0 || cone.z > 1) return 0;
        weight = saturate(1 - pow(sqrt(r2), max(exponent, .001)));
        uv = cone.xy * .5 + .5;
        receiver = cone.z - parameters.z;
    } else {
        if (open) {
            if (abs(projected.w) < 1e-6) return 1;
            projected.xyz /= projected.w;
        }
        lower = projected.z < (open ? 0 : -1);
        dual = type == 2;
        if (lower && !dual) return open ? 1 : 0;
        const float len2 = dot(projected.xyz, projected.xyz);
        if (len2 < 1e-8) return 1;
        const float invLen = rsqrt(len2);
        const float len = len2 * invLen;
        const float3 paraboloid = projected.xyz * invLen + float3(0, 0, lower ? -1 : 1);
        const float axis = (lower ? -1 : 1) * max(abs(paraboloid.z), 1e-4);
        uv = paraboloid.xy / axis * .5 + .5;
        if (dual) uv.y = lower ? 1 - .5 * uv.y : .5 * uv.y;
        receiver = saturate(len / parameters.y) - parameters.z;
    }
    return weight * csCompareDepth(maps, uv, receiver, slice, lower, dual, rect);
}

float csShadow(CSLight light, float3 worldPosition)
{
    uint count = 0, stride = 0;
    [branch] if (csOpen() && (light.flags & 2)) {
        CSOpenShadows.GetDimensions(count, stride);
        if (light.shadowIndex >= count || stride != 176) return 1;
        const CSOpenShadow shadow = CSOpenShadows[light.shadowIndex];
        const float raw = csProjectedShadow(CSPointDepth,
            mul(shadow.projection, float4(worldPosition, 1)),
            shadow.parameters, 2, light.shadowIndex, true, shadow.atlasRect);
        return shadow.parameters.x == 0 ? raw : lerp(1, raw, saturate(shadow.fade.x));
    }
    [branch] if (csPreExposed() && (light.flags & 16)) {
        CSLocalShadows.GetDimensions(count, stride);
        if (light.localShadowIndex >= count || stride != 112) return 1;
        const CSLocalShadow shadow = CSLocalShadows[light.localShadowIndex];
        const float raw = csProjectedShadow(CSPointDepth,
            mul(shadow.projection, float4(worldPosition - shadow.origin.xyz, 1)),
            shadow.parameters, shadow.spot.x, light.localShadowIndex, false, 0);
        return lerp(1, raw, saturate(shadow.parameters.w));
    }
    CSNativeShadow shadow;
    [branch] if ((light.flags & 2) && csNativeShadowAt(light, shadow)) {
        const float4 receiver = float4(worldPosition - shadow.originAndFalloff.xyz, 1);
        return csProjectedShadow(CSNativePointDepth,
            mul(shadow.projection, receiver),
            shadow.parameters, shadow.originAndFalloff.w, uint(shadow.parameters.w), false, 0);
    }
    return 1;
}
