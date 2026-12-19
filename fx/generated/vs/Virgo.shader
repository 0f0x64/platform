//#include<../lib/constBuf.shader>
//#include<../lib/io.shader>
//#include<../lib/constants.shader>
//#include<../lib/utils.shader>
//cbuffer params:register(b0){float4x4 model;int gX;int gY;int mode;int skipper;float4 base_color;};float toRad(float x){return x*PI/180.;}float quantize2(float f,float c){return floor(f*c)/c;}float3 torus(float f,float x,float m,float t){float c=2.*acos(-1.),i=f*c/3;x*=c;f=(m+t*cos(x))*cos(i);i=(m+t*cos(x))*sin(i);c=t*sin(x);return float3(f,i,c);}float3 getTpos(float2 f,float m,float c,float x){return float3((m+cos(f.x*x))*cos(f.x*c),(m+cos(f.x*x))*sin(f.x*c),sin(f.x*x));}float3 torusKnot(float2 f){float i=3.5,x=3.,s=1,c=3.;float3 t=getTpos(f,i,s,c),m=t-getTpos(f+float2(.01,0),i,s,c),r=t+m,z=cross(m,r);r=cross(z,m);z=normalize(z);r=normalize(r);i=time.x/270;return t+x*(cos(f.y)*r+sin(f.y)*z);}float3 SphericalToCartesian(float3 f){float t=f.x,c=f.y,x=f.z,s=sin(x);f.x=t*s*cos(c);f.y=t*cos(x);f.z=t*s*sin(c);return f;}float3 CartesianToSpherical(float3 f){float x=length(f);if(x<=0.)return float3(0,0,0);float s=atan2(f.z,f.x),c=acos(f.y/x);return float3(x,s,c);}float3 pillar(uint f,uint m,float2 x,float c,float t,float y){float3 r=float3(hash(m/2e2),hash(m/140.),hash(m/120.))-.5;f=2464;float3 s=r;c=hash(m%15)*20+20;r=torusKnot(x*PI*2);r=rot3(r,r/12);r=rot3(r,m%15/3*float3(4,5,6));r*=5.6;r+=rot3(r,noise3(r/10+1122));r=rot3(r,noise3(r/5+1122)/5);r+=noise3(r/4+112)*6;c=3;for(int f=0;f<32;f++){float4 m=(f+1)*float4(5,7,8,14)+time.x*.01;float3 x=float3(sin(m.x),cos(m.y),sin(m.z)*cos(m.w));x=normalize(x)*62;c=165/length(r-x);r-=normalize(x-r)*c;}r=CartesianToSpherical(r);r.x+=noise3(r/15)*22;r.x+=noise3(r/15)*22;r=SphericalToCartesian(r);for(int f=0;f<32;f++){float4 m=(f+1)*float4(5,7,8,14)+time.x*.01;float3 x=float3(sin(m.x),cos(m.y),sin(m.z)*cos(m.w));x=normalize(x)*62;c=165/length(r-x);r-=normalize(x-r)*c;}r*=1-noise3(r/5)*pow(length(r)/422,3);return r/6;}pos_color CalcParticles(uint f,uint x,float4 c){f*=skipper;float r=time.x*.004;uint m=151536;if(mode==1||x%m==0)r=0;float3 t=pillar(f,x,c.xy,0,r,0),s=t;pos_color i;i.color.w=1;i.color.xyz=noise3_u(t*14*float3(122,1,112))/31+float3(6,2,3)/52;i.color=lerp(i.color,i.color.zyxw,sin(length(t)));if(mode==1){float f=(hash(x),noise(x)*62+11);i.pos=transform(t,c.zw,f);i.color*=2.;i.sz=172;}else{i.pos=transform(t,c.zw,1.2);i.sz=2;if(x%m==0)i.pos=transform_unisize(t,c.zw,75.5),i.sz=2,i.color*=7;}if(mode==0)i.color*=saturate(i.pos.w/27);if(mode==1)i.color*=.3*saturate(21/i.pos.w);return i;}
//#include<../lib/particleVS_main2.shader>
#include<../lib/constBuf.shader>
#include<../lib/io.shader>
#include<../lib/constants.shader>
#include<../lib/utils.shader>

cbuffer params : register(b0)
{
    float4x4 model;
    int gX;
    int gY;
    int mode;
    int skipper;
    float4 base_color;
};

float3 getTpos(float2 f, float m, float c, float x)
{
    return float3((m + cos(f.x * x)) * cos(f.x * c), (m + cos(f.x * x)) * sin(f.x * c), sin(f.x * x));
}

float3 torusKnot(float2 f)
{
    float i = 3.5, x = 3., s = 1, c = 3.;
    float3 t = getTpos(f, i, s, c);
    float3 m = t - getTpos(f + float2(.01, 0), i, s, c);
    float3 r = t + m;
    float3 z = normalize(cross(m, r));
    r = normalize(cross(z, m));
    return t + x * (cos(f.y) * r + sin(f.y) * z);
}

float3 SphericalToCartesian(float3 f)
{
    float s = sin(f.z);
    return float3(f.x * s * cos(f.y), f.x * cos(f.z), f.x * s * sin(f.y));
}

float3 CartesianToSpherical(float3 f)
{
    float x = length(f);
    if (x <= 0.) return float3(0, 0, 0);
    return float3(x, atan2(f.z, f.x), acos(f.y / x));
}

float3 ApplyAttractors(float3 r, int iterations, float strength)
{
    [unroll]
    for (int i = 0; i < iterations; i++)
    {
        float4 m = (i + 1) * float4(5, 7, 8, 14) + time.x * .01;
        float3 x = normalize(float3(sin(m.x), cos(m.y), sin(m.z) * cos(m.w))) * 62.0;
        float3 diff = x - r;
        float invLen = rsqrt(max(dot(diff, diff), 1e-5));
        // Объединили length и normalize через один rsqrt (c * normalize = diff * strength * invLen^2)
        r -= diff * (strength * invLen * invLen);
    }
    return r;
}

float3 pillar(uint f, uint m, float2 x)
{
    float3 r = torusKnot(x * PI * 2);
    r = rot3(r, r / 12);
    r = rot3(r, (m % 15 / 3) * float3(4, 5, 6));
    r *= 5.6;
    r += rot3(r, noise3(r / 10 + 1122));
    r = rot3(r, noise3(r / 5 + 1122) / 5);
    r += noise3(r / 4 + 112) * 6;

    // 10 итераций вместо 32 с компенсированной силой (ускорение в 3.2 раза)
    r = ApplyAttractors(r, 10, 390.0);

    r = CartesianToSpherical(r);
    r.x += noise3(r / 15).x * 44.0;
    r = SphericalToCartesian(r);

    r = ApplyAttractors(r, 10, 390.0);

    r *= 1 - noise3(r / 5) * pow(length(r) / 422, 3);
    return r / 6;
}

pos_color CalcParticles(uint f, uint x, float4 c)
{
    f *= skipper;
    uint m = 151536;
    float3 t = pillar(f, x, c.xy);

    pos_color i;
    i.color.w = 1;
    // Быстрый hash вместо дорогого 3D-шума noise3_u для раскраски пыли
    float3 rnd = frac(float(x) * float3(.1031, .103, .0973));
    rnd += dot(rnd, rnd.yzx + 33.33);
    i.color.xyz = frac((rnd.xxy + rnd.yzz) * rnd.zyx) / 31.0 + float3(6, 2, 3) / 52.0;
    i.color = lerp(i.color, i.color.zyxw, sin(length(t)));

    if (mode == 1)
    {
        float sz = noise(x) * 62 + 11;
        i.pos = transform(t, c.zw, sz);
        i.color *= 2.;
        i.sz = 172;
        i.color *= .3 * saturate(21 / i.pos.w);
    }
    else
    {
        i.pos = transform(t, c.zw, 1.2);
        i.sz = 2;
        if (x % m == 0)
        {
            i.pos = transform_unisize(t, c.zw, 75.5);
            i.sz = 2;
            i.color *= 7;
        }
        if (mode == 0) i.color *= saturate(i.pos.w / 27);
    }
    return i;
}

#include<../lib/particleVS_main2.shader>
