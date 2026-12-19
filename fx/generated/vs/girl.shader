//#include<../lib/constBuf.shader>
//#include<../lib/io.shader>
//#include<../lib/constants.shader>
//#include<../lib/utils.shader>
//cbuffer params:register(b0){float4x4 model;int gX;int gY;int mode;int skipper;float4 base_color;float4 modelPos;float4 triCount;float4 brightness;float4 tickness;};struct Vertex{float4 pos;};StructuredBuffer<Vertex> vbf:register(t0);struct Index{float4 i;};StructuredBuffer<Index> ibf:register(t1);float toRad(float s){return s*PI/180.;}float smin(float f,float s,float l){float z=clamp(.5+.5*(s-f)/l,0.,1.);return lerp(s,f,z)-l*z*(1.-z);}float3 hash33(float3 s){return float3(hash(s.x),hash(s.y),hash(s.z))-.5;}float3 hash31(float f){float3 s=frac(f*float3(.1031,.103,.0973));s+=dot(s,s.yzx+33.33);return frac((s.xxy+s.yzz)*s.zyx);}float3 sm2(float f){return smoothstep(0,1,smoothstep(0,1,f));}float3 sm3(float3 f){return smoothstep(0,1,smoothstep(0,1,f));}float CalculateTriangleArea(float3 f,float3 s,float3 m){s-=f;f=m-f;return length(cross(s,f))*.5f;}float3 getRandomPointInTriangle(float3 f,float3 s,float3 t,float z,int l,float i){float2 m;m.x=hash(z);m.y=z/12;float3 r=(f+s+t)/3.;z=sqrt(m.x);i=1.f-z;z*=m.y;f=i*f+z*s+(1.f-i-z)*t;r+=2*rot3(f-r,noise(f/12.+time.x/18.)*float3(4,5,3));return f;}float3 CalculateNormal(float3 f,float3 s,float3 m){s-=f;f=m-f;return normalize(cross(s,f));}float3 SphericalToCartesian(float3 f){float s=f.x,m=f.y,z=f.z,r=sin(z);f.x=s*r*cos(m);f.y=s*cos(z);f.z=s*r*sin(m);return f;}float3 CartesianToSpherical(float3 f){float s=length(f);if(s<=0.)return float3(0,0,0);float m=atan2(f.z,f.x),z=acos(f.y/s);return float3(s,m,z);}pos_color CalcParticles(uint s,uint f,float4 m){float3 z;pos_color r;uint4 i=ibf[f%(int)triCount.x].i;uint C[]={i.x,i.y,i.z};float3 t=vbf[i.x].pos.xyz,x=vbf[i.y].pos.xyz,y=vbf[i.z].pos.xyz;float l=CalculateTriangleArea(t,x,y);z=getRandomPointInTriangle(t,x,y,f/11231.,f,l);float3 v=CalculateNormal(t,x,y);z+=v*tickness.xxx/100;float p=hash(f/1231.)+.1;v=mul((float3x3)view[0],float3(0,0,1));bool b=f>1000000;v=0;p=0;if(mode==2){i=ibf[s/3].i;uint f[]={i.x,i.y,i.z};z=vbf[f[s%3]].pos.xyz;r.color=1.15;r.sz=1.2;float3 m=vbf[i.x].pos.xyz,x=vbf[i.y].pos.xyz,y=vbf[i.z].pos.xyz;m=CalculateNormal(m,x,y);}z+=modelPos.xyz;z.y-=95.167;z*=.01;if(mode==0){r.color=pow(l,.125)/4.;float f=4.2;if(b)f=clamp(9./p,1.2,9),r.color/=5;r.pos=transform_unisize(z,m.zw,f);r.sz=1.2;r.color/=.2*r.pos.w*3;if(b)r.color*=1+p,r.color/=.29*r.pos.w;}if(mode==2){float4 f=mul(float4(z,1),view[0]);f=mul(f,proj[0]);r.pos=f;}r.color.xyz*=brightness.xxx/1e2;r.color.xyz*=float3(1,2,3)/4;return r;}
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
    float4 modelPos;
    float4 triCount;
    float4 brightness;
    float4 tickness;
};

struct Vertex { float4 pos; };
StructuredBuffer<Vertex> vbf : register(t0);

struct Index { float4 i; };
StructuredBuffer<Index> ibf : register(t1);

float CalculateTriangleArea(float3 a, float3 b, float3 c)
{
    return length(cross(b - a, c - a)) * 0.5f;
}

float3 CalculateNormal(float3 a, float3 b, float3 c)
{
    return normalize(cross(b - a, c - a));
}

float3 getRandomPointInTriangle(float3 a, float3 b, float3 c, uint id)
{
    float3 rnd = hash31((float)id * 1.137f);
    float r1 = sqrt(rnd.x);
    float r2 = rnd.y;
    float u = 1.0f - r1;
    float v = r1 * r2;
    float w = 1.0f - u - v;
    return u * a + v * b + w * c;
}


pos_color CalcParticles(uint s, uint f, float4 m)
{
    pos_color r;
    r.sz = 1.2f;
    r.color = 0;

    if (mode == 2)
    {
        uint4 idx = ibf[s / 3].i;
        uint tri[3] = { idx.x, idx.y, idx.z };
        float3 z = vbf[tri[s % 3]].pos.xyz + modelPos.xyz;
        z.y -= 95.167f;
        z *= 0.01f;

        float4 p = mul(float4(z, 1.0f), view[0]);
        r.pos = mul(p, proj[0]);
        r.color = 1.15f;
    }
    else
    {
        uint4 idx = ibf[f % (uint)triCount.x].i;
        float3 v0 = vbf[idx.x].pos.xyz;
        float3 v1 = vbf[idx.y].pos.xyz;
        float3 v2 = vbf[idx.z].pos.xyz;

        float area = CalculateTriangleArea(v0, v1, v2);
        float3 z = getRandomPointInTriangle(v0, v1, v2, f / 11231.0f);
        z += CalculateNormal(v0, v1, v2) * (tickness.x * 0.01f);
        z += modelPos.xyz;
        z.y -= 95.167f;
        z *= 0.01f;

        if (mode == 0)
        {
            r.color = pow(max(area, 1e-6f), 0.125f) * 0.25f;
            r.pos = transform_unisize(z, m.zw, 6.8f);
            r.color /= (0.6f * r.pos.w);
        }
    }

    r.color.xyz *= (brightness.x * 0.01f) * float3(0.25f, 0.5f, 0.75f);
    return r;
}

#include<../lib/particleVS_main2.shader>
