#define PI 3.1415926535897932384626433832795

float4 getGrid(uint vID, float sep,int2 dim)
{
    uint index = vID / 6;
    float2 map[6] = { 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1 };
    float2 uv = map[vID % 6];
    float2 grid = (float2((index % dim.x), index / dim.x) + (uv - .5) * sep + .5) / float2(dim.x,dim.y);
    return float4(grid, uv);
}

float4 getGridP(uint vID, float sep,int2 dim)
{
    uint index = vID / 6;
    float2 map[6] = { 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1 };
    float2 uv = map[vID % 6];
    float2 grid = (float2((index % dim.x), index / dim.x)) / float2(dim.x,dim.y);
    return float4(grid, uv);
}

float4 getGridInst(uint vID, uint iID, int gX,int gY)
{
    float2 map[6] = { 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1 };
    return float4(float2(iID % gX, floor(iID / gX))/float2(gX,gY), map[vID % 6]); 
}

float4 getGridInst2(uint vID, uint iID, uint gX,uint gY)
{
    uint index = vID / 6;
    float2 map[6] = { 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1 };
    float2 uv = map[vID % 6];
    float2 grid = (float2((index % gX), index / gX)+ (uv - .5) + .5) / float2(gX,gY);
    return float4(grid, uv);

    //uint index = vID / 6;
    //float2 map[6] = { 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1 };
    return float4(float2(index % ((uint)gX), floor(index / ((uint)gX)))/float2(gX,gY), map[vID % 6]); 
} 

float3 ACESFilm(float3 x)
{
    float a = 2.51f;
    float b = 0.03f;
    float c = 2.43f;
    float d = 0.59f;
    float e = 0.14f;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

float3 rotX(float3 pos, float a)
{
    float s, c;
    sincos(a, s, c);
    return float3(pos.x, pos.y * c + pos.z * s, -pos.y * s + pos.z * c);
}

float3 rotY(float3 pos, float a)
{
    float s, c;
    sincos(a, s, c);
    return float3(pos.x * c - pos.z * s, pos.y, pos.x * s + pos.z * c);
}

float3 rotZ(float3 pos, float a)
{
    float s, c;
    sincos(a, s, c);
    return float3(pos.x * c + pos.y * s, -pos.x * s + pos.y * c, pos.z);
}

float hash(float n)
{
    return frac(sin(n) * 43758.5453);
}

float noise_u(float3 x)
{
    float3 p = floor(x);
    float3 f = frac(x);
    f = f * f * (3.0 - 2.0 * f);
    float n = p.x + p.y * 57.0 + 113.0 * p.z;

    float a = lerp(lerp(lerp(hash(n + 0.0), hash(n + 1.0), f.x),
                        lerp(hash(n + 57.0), hash(n + 58.0), f.x), f.y),
                   lerp(lerp(hash(n + 113.0), hash(n + 114.0), f.x),
                        lerp(hash(n + 170.0), hash(n + 171.0), f.x), f.y), f.z);
    return a;
}

float noise(float3 x)
{
    float3 p = floor(x);
    float3 f = frac(x);
    f = f * f * (3.0 - 2.0 * f);
    float n = p.x + p.y * 57.0 + 113.0 * p.z;

    float a = lerp(lerp(lerp(hash(n + 0.0), hash(n + 1.0), f.x),
                        lerp(hash(n + 57.0), hash(n + 58.0), f.x), f.y),
                   lerp(lerp(hash(n + 113.0), hash(n + 114.0), f.x),
                        lerp(hash(n + 170.0), hash(n + 171.0), f.x), f.y), f.z);
    return a - 0.5;
}

float3 noise3(float3 p)
{
    //return float3(noise(p.x),noise(p.y),noise(p.z));
    return float3(noise(p.xyz),noise(p.yzx),noise(p.zxy));
}

float3 noise3_u(float3 p)
{
    //return float3(noise(p.x),noise(p.y),noise(p.z));
    return float3(noise(p.xyz),noise(p.yzx),noise(p.zxy))+.5;
}

struct pos_color
{
    float4 pos;
    float4 color;
    float sz;
};

struct pos_color2
{
    float4 pos;
    float4 wpos;
    float4 color;
    float sz;
};

float hash_s(int qid)
{
    return hash(qid)-.5;
}

float3 rot3(float3 pos, float3 angle)
{
    return rotZ(rotY(rotX(pos,angle.x),angle.y),angle.z);
}

float3 hash3(int qid)
{
    return float3(hash(qid*.27),hash(qid*.28),hash(qid*.29))-.5;
}

float smoothf(float x)
{
    return x + (x - (x * x * (3.0 - 2.0 * x)));

}

float3 tube(float2 uv)
{
    float2 a = uv * PI * 2;
    a.x *= -1;
    //float3 pos = float3(sin(a.x), (uv.y-.5)*2, cos(a.x));
    float3 pos = float3(sin(a.x), 0, cos(a.x))*.1;
    pos=rot3(pos,noise3(float3(pos.x,uv.y,pos.z)*112));
    pos.y+=(uv.y-.5)*2;

    return pos;
}


float3 shp(float2 uv)
{
    float2 a = uv * PI * 2;
    a.x *= -1;
    float3 pos = float3(sin(a.x), sin(a.y ), cos(a.x));
    pos.xz *= cos(a.y );

    return pos;
}

float3 quantize3(float3 x,float q)
{
    return floor(x*q)/q;
}

float quantize(float x,float q)
{
    return floor(x*q)/q;
}

float4 transform(float3 pos, float2 grid, float size)
{
    float2 uv = grid - 0.5f;
    float4 posT = mul(float4(pos, 1.0f), view[0]);
    posT.xy += uv * size * 0.1f;
    return mul(posT, proj[0]);
}

float4 transform_unisize(float3 pos, float2 grid, float size)
{
    float2 uv = grid - 0.5f;
    float2 scale = float2(proj[0]._m00, proj[0]._m11);
    float4 posT = mul(float4(pos, 1.0f), view[0]);
    float2 sz = uv * 0.002f * (posT.z / posT.w) * size;
    sz *= normalize(scale) * 2.0f;
    posT = mul(posT, proj[0]);
    posT.xy += sz;
    return posT;
}


