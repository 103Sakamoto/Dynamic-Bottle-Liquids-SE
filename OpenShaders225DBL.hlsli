Texture2D<float4> DBLOpenTransmission : register(t115);
StructuredBuffer<float4> DBLOpenPoint : register(t116);

float DBLOpenPointTransmission(float3 position, float radius, int2 pixel)
{
    uint count, stride;
    DBLOpenPoint.GetDimensions(count, stride);
    if (count != 1 || stride != 16)
        return 1.0;
    float4 receiverLight = DBLOpenPoint[0];
    float3 delta = position - receiverLight.xyz;
    if (dot(delta, delta) > 1.0 || abs(radius - receiverLight.w) > max(0.5, 0.02 * receiverLight.w))
        return 1.0;
    uint width, height;
    DBLOpenTransmission.GetDimensions(width, height);
    if (any(pixel < 0) || pixel.x >= int(width) || pixel.y >= int(height))
        return 1.0;
    return DBLOpenTransmission.Load(int3(pixel, 0)).r;
}
