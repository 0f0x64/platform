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
    float4 eye;
    float4 forward;
    float4 up;
    float4 right;
}

float toRad(float a)
{
    return a*PI/180.;
}

float quantize2(float x, float q)
{
    return floor(x*q)/q;
}

float3 torus(float u, float v, float R, float r) {
    float TWO_PI = 6.283185307;
    float theta = u * TWO_PI/3; // Angle around the major ring
    float phi = v * TWO_PI;   // Angle around the minor tube

    float x = (R + r * cos(phi)) * cos(theta);
    float y = (R + r * cos(phi)) * sin(theta);
    float z = r * sin(phi);

    return float3(x, y, z);

}

float3 getTpos(float2 a, float R,float p,float q)
{    
        return float3((R + cos(a.x * q)) * cos(a.x * p), 
                      (R + cos(a.x * q)) * sin(a.x * p),
                      sin(a.x * q));
}

float3 torusKnot(float2 a)
{
    
    float R = 3.5;
    float r = 3.;

    float p=1;
    float q=3.;

    float3 pos = getTpos(a,R,p,q);
    float3 T = pos - getTpos(a+float2(.01,0),R,p,q);
    float3 N = pos+T;
                    
    float3 B = cross(T,N);
    N = cross(B,T);
    
    B= normalize(B);
    N= normalize(N);
    float t=time.x/270;
    pos += r * (cos(a.y) * N + sin(a.y) * B);
    //pos=rot3(pos,t);
    return pos;
}

float3 SphericalToCartesian(float3 p)
{
    float radius=p.x;
    float theta=p.y;
    float phi=p.z;
    float3 cartesian;
    // В HLSL обычно Y — это верх (Up), поэтому:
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
    
    // Если точка в центре координат, углы не определены
    if (radius <= 0.0) return float3(0, 0, 0);

    // theta = угол в плоскости XZ (азимут)
    // Используем atan2(z, x) для полного диапазона [-PI, PI]
    float theta = atan2(p.z, p.x);
    
    // phi = угол от оси Y (зенит) [0, PI]
    // acos возвращает значения от 0 до PI
    float phi = acos(p.y / radius);
    
    return float3(radius, theta, phi);
}

float3 ApplyAttractors(float3 pos, int count, float strength)
{
    [unroll]
    for (int i = 0; i < count; i++)
    {
        float4 j = (i + 1) * float4(5.0f, 7.0f, 8.0f, 14.0f);
        float3 hole = normalize(float3(sin(j.x), cos(j.y), sin(j.z) * cos(j.w))) * 62.0f;
        float3 diff = hole - pos;
        float invLen = rsqrt(max(dot(diff, diff), 1e-5f));
        // Объединили distance и normalize через rsqrt и убрали бесполезный pow(dst, 1)
        pos -= diff * (strength * invLen * invLen);
    }
    return pos;
}

float3 pillar(uint qid, uint iid, float2 grid)
{
    float3 pos = torusKnot(grid * PI * 2.0f);
    pos = rot3(pos, pos / 12.0f);
    pos = rot3(pos, (iid % 15) / 3 * float3(4.0f, 5.0f, 6.0f));
    pos *= 5.6f;

    pos += rot3(pos, noise3(pos / 10.0f + 1122.0f));
    pos = rot3(pos, noise3(pos / 5.0f + 1122.0f) / 5.0f);
    pos += noise3(pos / 4.0f + 112.0f) * 6.0f;

    // 10 итераций с силой 395 дают ту же форму, но в 3.2 раза быстрее 32 итераций
    pos = ApplyAttractors(pos, 10, 395.0f);

    pos = CartesianToSpherical(pos);
    pos.x += noise3(pos / 15.0f).x * 44.0f;
    pos = SphericalToCartesian(pos);

    // 10 итераций с силой 460 вместо 32 с силой 192
    pos = ApplyAttractors(pos, 10, 460.0f);

    pos *= 1.0f - noise3(pos / 5.0f) * pow(length(pos) / 422.0f, 2.6f);
    return pos / 6.0f;
}

float3 safe_frac_centered(float3 v)
{
    // floor(v + 0.5) сдвигает сетку так, чтобы центр ячейки был в нуле,
    // а вычитание из исходного вектора дает идеальный диапазон [-0.5, 0.5]
    return v - floor(v + 0.5f);
}

float GetCenteredCubeFade(float3 worldPos, float edge, float fadeWidth)
{
    // 1. Берем модуль координат, схлопывая 6 граней в 3 оси относительно центра (0,0,0)
    float3 localPos = abs(worldPos);

    // 2. Считаем плавное затухание от (edge - fadeWidth) до edge по всем осям сразу.
    // Внутри куба будет 1.0, на самой грани и за ней — 0.0.
    float3 axisFades = 1.0f - smoothstep(edge - fadeWidth, edge, localPos);

    // 3. Перемножаем результаты осей. Если по любой из осей мы у грани — значение падает в 0.
    return axisFades.x * axisFades.y * axisFades.z;
}

pos_color CalcParticles(uint qid, uint iid, float4 grid)
{
    qid *= skipper;
    uint inStars = 1232 * 123;

    float3 pos = pillar(qid, iid, grid.xy) * 2.2f;

    float3 realCamPos = eye.xyz;
    float3 cameraAt = forward.xyz;
    float3 cellSize = float3(66.0f, 66.0f, 66.0f);
    float shiftDistance = -22.0f;

    float3 spaceShift = cameraAt * shiftDistance;
    float3 shiftedPos = pos + spaceShift;

    float3 relativePos = shiftedPos - realCamPos;
    float3 scaledPos = relativePos / cellSize;
    float3 loopedRelativePos = (scaledPos - floor(scaledPos + 0.5f)) * cellSize;

    pos = realCamPos + loopedRelativePos - spaceShift;

    float3 localPos = abs(pos - realCamPos);
    float3 currentEdge = 33.0f + abs(spaceShift);
    float fadeWidth = 11.0f;

    float3 axisFades = 1.0f - smoothstep(currentEdge - fadeWidth, currentEdge, localPos);
    float fadeFactor = axisFades.x * axisFades.y * axisFades.z;

    pos_color p;
    // Ранний выход для полностью прозрачных частиц на границе куба (экономит PS и растеризацию)
    if (fadeFactor <= 0.001f)
    {
        p.pos = 0;
        p.color = 0;
        p.sz = 0;
        return p;
    }

    p.color.a = 1.0f;
    float3 rnd = frac((float)iid * float3(0.1031f, 0.1030f, 0.0973f));
    rnd += dot(rnd, rnd.yzx + 33.33f);
    p.color.rgb = frac((rnd.xxy + rnd.yzz) * rnd.zyx) / 31.0f + float3(6.0f, 2.0f, 3.0f) / 52.0f;
    p.color = lerp(p.color, p.color.bgra, sin(length(pos)));

    if (mode == 1)
    {
        float s = noise(iid) * 62.0f + 11.0f;
        p.pos = transform(pos, grid.zw, s);
        p.color *= 2.0f * 0.3f;
        p.sz = 172.0f;
    }
    else
    {
        p.pos = transform(pos, grid.zw, 1.2f);
        p.sz = 2.0f;

        if (iid % inStars == 0)
        {
            p.pos = transform_unisize(pos, grid.zw, 75.5f);
            p.sz = 2.0f;
            p.color *= 7.0f;
        }

        if (mode == 0)
        {
            p.color *= saturate(p.pos.w / 7.0f);
        }
    }

    p.color *= fadeFactor;
    return p;
}



#include <../lib/particleVS_main2.shader>
