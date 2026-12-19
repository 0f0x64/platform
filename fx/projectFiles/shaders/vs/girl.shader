#include <../lib/constBuf.shader>
#include <../lib/io.shader>
#include <../lib/constants.shader>
#include <../lib/utils.shader>

cbuffer params : register(b0)
{
    float4x4 model;
    int gX;
    int gY;
    int mode;
    int skipper;
    float4 base_color;
    float4 colorMultiplier;
    float4 modelPos;
    float4 triCount;
    float4 brightness;
    float4 tickness;
    float4 modelCenterScale;
    float4 zoom;
    float onLineOfs;
    float jumpCharge;
}

cbuffer bones : register(b4) {
    float4x4 gBones[256];
}

//struct Vertex { // OLD
//    float4 pos;
//};

struct Vertex { // NEW
    float4 pos;
    uint4 joints;
    float4 weights;
};

// Our StructuredBuffer at t0
StructuredBuffer<Vertex> vbf : register(t0);

struct Index {
    float4 i;
};
 
// Our StructuredBuffer at t1
StructuredBuffer<Index> ibf : register(t1);

float toRad(float a)
{
    return a*PI/180.;
}

float smin(float a, float b, float k) {
    float h = clamp(0.5 + 0.5 * (b - a) / k, 0.0, 1.0);
    return lerp(b, a, h) - k * h * (1.0 - h);
}

float3 hash33(float3 p)
{
    return float3(hash(p.x),hash(p.y),hash(p.z))-.5;
}

float3 hash31(float p) {
   float3 p3 = frac(p * float3(.1031, .1030, .0973));
   p3 += dot(p3, p3.yzx + 33.33);
   return frac((p3.xxy + p3.yzz) * p3.zyx); 
}

float3 sm2(float x)
{
    return smoothstep(0,1,smoothstep(0,1,x));
}

float3 sm3(float3 x)
{
    return smoothstep(0,1,smoothstep(0,1,x));
}

float3 skinPos(Vertex v) {
    uint4 ids = min(v.joints, 255);
    float4 p =
        mul(float4(v.pos.xyz, 1), gBones[ids.x]) * v.weights.x +
        mul(float4(v.pos.xyz, 1), gBones[ids.y]) * v.weights.y +
        mul(float4(v.pos.xyz, 1), gBones[ids.z]) * v.weights.z +
        mul(float4(v.pos.xyz, 1), gBones[ids.w]) * v.weights.w;
    return (p.xyz - modelCenterScale.xyz) * modelCenterScale.w;
}

float3 SafeTriangleNormal(float3 p0, float3 p1, float3 p2) {
    float3 n = cross(p1 - p0, p2 - p0);
    float l = length(n);
    if (l < 0.000001f) return float3(0, 0, 0);
    return n / l;
}

float CalculateTriangleArea(float3 p0, float3 p1, float3 p2)
{
    float3 edge1 = p1 - p0;
    float3 edge2 = p2 - p0;
    
    // ƒлина векторного произведени€ дает площадь параллелограмма
    // ƒелим на 2, чтобы получить площадь треугольника
    return length(cross(edge1, edge2)) * 0.5f;
}

float3 SurfaceRandom(uint particleId)
{
    uint3 value = particleId * 3u + uint3(0u, 1u, 2u);
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    value ^= value >> 16u;
    return float3(value >> 8u) * (1.0f / 16777216.0f);
}

float3 getRandomPointInTriangle(float3 g, float3 g1, float3 g2, uint iid)
{
    float3 rnd = SurfaceRandom(iid);
    float sqrtR1 = sqrt(rnd.x);
    float u = 1.0f - sqrtR1;
    float v = rnd.y * sqrtR1;
    return u * g + v * g1 + (1.0f - u - v) * g2;
}

float3 CalculateNormal(float3 p0, float3 p1, float3 p2)
{
    // Ќаходим два вектора из одной точки
    float3 edge1 = p1 - p0;
    float3 edge2 = p2 - p0;
    
    // ¬ычисл€ем векторное произведение и нормализуем результат
    // ѕор€док (edge1, edge2) определ€ет направление нормали (правило правой руки)
    return normalize(cross(edge1, edge2));
}

float3 SphericalToCartesian(float3 p)
{
    float radius=p.x;
    float theta=p.y;
    float phi=p.z;
    float3 cartesian;
    // ¬ HLSL обычно Y Ч это верх (Up), поэтому:
    // x = r * sin(phi) * cos(theta)
    // y = r * cos(phi)
    // z = r * sin(phi) * sin(theta)
    
    float sinPhi = sin(phi);
    
    cartesian.x = radius * sinPhi * cos(theta);
    cartesian.y = radius * cos(phi);
    cartesian.z = radius * sinPhi * sin(theta);
    
    return cartesian;
}

float3 CartesianToSpherical(float3 p)
{
    float radius = length(p);
    
    // ≈сли точка в центре координат, углы не определены
    if (radius <= 0.0) return float3(0, 0, 0);

    // theta = угол в плоскости XZ (азимут)
    // »спользуем atan2(z, x) дл€ полного диапазона [-PI, PI]
    float theta = atan2(p.z, p.x);
    
    // phi = угол от оси Y (зенит) [0, PI]
    // acos возвращает значени€ от 0 до PI
    float phi = acos(p.y / radius);
    
    return float3(radius, theta, phi);
}

pos_color CalcParticles(uint vid, uint iid, float4 grid)
{
    float3 pos;
    pos_color p1;
    p1.sz = 1.2f;
    p1.color = 0;

    if (mode == 2)
    {
        uint4 ind4 = ibf[vid / 3].i;
        uint ind2[3] = { ind4.x, ind4.y, ind4.z };
        pos = skinPos(vbf[ind2[vid % 3]]);

        pos *= zoom.xyz;
        pos.y += onLineOfs;
        pos.y *= 0.5f + jumpCharge * 0.5f;
        pos = mul((float3x3)model, pos) + modelPos.xyz;

        float4 posT = mul(float4(pos, 1.0f), view[0]);
        p1.pos = mul(posT, proj[0]);
        p1.color = 0;
        return p1;
    }

    float3 surfaceRandom = SurfaceRandom(iid);
    uint triangleIndex = iid % (uint)triCount.x;
    if (triCount.y > 0.0f)
    {
        triangleIndex = min((uint)(surfaceRandom.x * triCount.x), (uint)triCount.x - 1);
    }

    uint4 ind4 = ibf[triangleIndex].i;
    float3 _p0 = skinPos(vbf[ind4.x]);
    float3 _p1 = skinPos(vbf[ind4.y]);
    float3 _p2 = skinPos(vbf[ind4.z]);

    float s = CalculateTriangleArea(_p0, _p1, _p2);

    float sqrtR = sqrt(surfaceRandom.y);
    pos = (1.0f - sqrtR) * _p0 + sqrtR * surfaceRandom.z * _p1
        + sqrtR * (1.0f - surfaceRandom.z) * _p2;

    float3 nrml = CalculateNormal(_p0, _p1, _p2);
    pos += nrml * (tickness.x * 0.01f);

    pos *= zoom.xyz;
    pos.y += onLineOfs;
    pos.y *= 0.5f + jumpCharge * 0.5f;
    pos = mul((float3x3)model, pos) + modelPos.xyz;

    if (mode == 0)
    {
        p1.color = pow(max(s, 1e-6f), 0.125f) * 0.25f;
        p1.pos = transform_unisize(pos, grid.zw, 4.2f);
        p1.color /= (0.6f * p1.pos.w);
    }

    p1.color.rgb *= (brightness.r * 0.01f) * float3(0.25f, 0.5f, 0.75f) * colorMultiplier.rgb;
    return p1;
}

#include <../lib/particleVS_main2.shader>
