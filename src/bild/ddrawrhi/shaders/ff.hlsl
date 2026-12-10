// Direct3D 7's fixed-function pipeline for DDrawRhi (src/bild/ddrawrhi/device.cpp): one vertex and one pixel shader for
// every draw the game makes, driven by constants the device fills from the Direct3D 7 state. The rules followed are
// Direct3D 9's (what the D3D9 backend gets from the driver): pixel centers on integer coordinates, lighting in camera
// space, material sources, the texture stage combiners, the alpha test.
// Compiled by tools/re/gen_rhi_shaders.py into ff_shaders.inc.

#define FLAG_RHW            0x001   // pretransformed (XYZRHW) vertices
#define FLAG_LIGHTING       0x002
#define FLAG_NORMAL         0x004   // the vertex format has a normal
#define FLAG_DIFFUSE        0x008   // ... a diffuse color
#define FLAG_SPECULAR       0x010   // ... a specular color
#define FLAG_NORMALIZE      0x020   // NORMALIZENORMALS
#define FLAG_LOCALVIEWER    0x040
#define FLAG_SPECULARON     0x080   // SPECULARENABLE
#define FLAG_FILTER2D       0x1000  // pixel flag: stage 0 sampled through the edge-directed 2D filter ([Render] SpriteFilter)
#define FLAG_COLORVERTEX    0x100
#define FLAG_GROUND         0x200   // GroundMesh's quads (ddrawrhi/ground.h): sector space, placed by groundTransform
#define FLAG_SKIN           0x400   // GpuSkin's meshes (ddrawrhi/skin.h): bind pose skinned by the bone palette
#define FLAG_SKINNORMALIZE  0x800   // ... normals normalized after skinning, as Granny did
#define FLAG_SKINCOLOR      0x1000  // ... one diffuse color for all vertices (skinColor), not a stream
#define FLAG_DEPTHBAND      0x2000  // [Render] InstanceSkinned: depth moved into the band of the draw's place (depthMap)

struct Light
{
    float4 diffuse;
    float4 specular;
    float4 ambient;
    float4 position;        // camera space; w: type (1 point, 2 spot, 3 directional)
    float4 direction;       // camera space, normalized, pointing away from the light
    float4 attenuation;     // range, att0, att1, att2
    float4 spot;            // falloff, cos(theta / 2), cos(phi / 2), unused
};

// No constant buffers: the device writes the vertex shader's constants and bone palettes into the frame's upload ring,
// which is bound once as `data` (16-byte elements); each draw's push constants (root constants) say where its blocks are
// and carry the pixel shader's whole state. A change of constants is then a few words recorded with the draw, with no
// buffer written or bound, and the pixel state stays uniform (the combiner switches don't diverge).
StructuredBuffer<uint4> data : register(t2);

struct DrawConstants
{
    uint vsBase;            // the vertex block: device.cpp's VertexConstants (16-byte elements of `data`)
    uint boneBase;          // FLAG_SKIN: the palette, 3 rows a bone
    uint textureFactor;     // D3DCOLOR
    uint alpha;             // alpha function | specular << 4 | 2D filter << 5 | sprite mips << 6 | reference << 8
    uint stage0;            // COLOROP | COLORARG1 << 8 | COLORARG2 << 16 | ALPHAOP << 24
    uint stage1;
    uint alphaArgs;         // per stage, 16 bits apart: ALPHAARG1 | ALPHAARG2 << 6 | texture bound << 12
    uint textureSlots;      // BINDLESS: stage 0 | stage 1 << 16, entries of the texture table
    uint samplerSlots;      //   ... and of the sampler array
};
[[vk::push_constant]] ConstantBuffer<DrawConstants> draw : register(b0);

#ifdef SKIN_STREAM
// The skinned draws a batch draws with one indirect call (device.cpp's drawSkinned): each command's DrawConstants come
// from an instance stream (StartInstanceLocation names the command's record), not from the push constants, and reach
// the pixel shader as flat outputs.
static DrawConstants streamed;
#define DRAW streamed
DrawConstants unpackDraw(uint4 a, uint4 b, uint c)
{
    DrawConstants d;
    d.vsBase = a.x; d.boneBase = a.y; d.textureFactor = a.z; d.alpha = a.w;
    d.stage0 = b.x; d.stage1 = b.y; d.alphaArgs = b.z; d.textureSlots = b.w;
    d.samplerSlots = c;
    return d;
}
#else
#define DRAW draw
#endif

#define vsBase DRAW.vsBase
#define boneBase DRAW.boneBase

float4 vsVector(uint at) { return asfloat(data[vsBase + at]); }
float4x4 vsMatrix(uint at) { return float4x4(vsVector(at), vsVector(at + 1), vsVector(at + 2), vsVector(at + 3)); }

#define worldView vsMatrix(0)
#define projection vsMatrix(4)
#define normalMatrix vsMatrix(8)        // inverse transpose of worldView (upper 3x3 used)
#define target vsVector(20)             // render target width, height, 1 / width, 1 / height
#define materialDiffuse vsVector(21)
#define materialAmbient vsVector(22)
#define materialSpecular vsVector(23)
#define materialEmissive vsVector(24)
#define sceneAmbient vsVector(25)       // AMBIENT render state
#define power asfloat(data[vsBase + 26].x)
#define vsFlags (data[vsBase + 26].y)
#define materialSources (data[vsBase + 26].z)   // 2 bits each: diffuse, specular, ambient, emissive (0 material, 1 color 1, 2 color 2)
#define lightCount (data[vsBase + 26].w)
#define texCoords (data[vsBase + 27])   // per stage: coordinate set (bits 0-15), transform count (bits 16-23), projected (bit 24)
#define groundTransform vsVector(28)    // FLAG_GROUND: target pixels = position * x + (y, z); depth w
#define skinColor vsVector(29)          // FLAG_SKINCOLOR
#define depthMap vsVector(30)           // FLAG_DEPTHBAND: clip z = z * x + y * w
// Texture transforms at 12 and 16, the lights (7 elements each, as many as lightCount) from 31 on.

Light loadLight(uint i)
{
    const uint at = 31 + i * 7;
    Light l;
    l.diffuse = vsVector(at);
    l.specular = vsVector(at + 1);
    l.ambient = vsVector(at + 2);
    l.position = vsVector(at + 3);
    l.direction = vsVector(at + 4);
    l.attenuation = vsVector(at + 5);
    l.spot = vsVector(at + 6);
    return l;
}

// FLAG_SKIN: out = (dot(row0, v), dot(row1, v), dot(row2, v)) with v = (x, y, z, 1).
float4 boneRow(uint at) { return asfloat(data[boneBase + at]); }

// The pixel state, unpacked in psMain from the draw's constants (device.cpp packs them).
static uint4 stage0;        // COLOROP, COLORARG1, COLORARG2, ALPHAOP
static uint4 stage0b;       // ALPHAARG1, ALPHAARG2, texture bound, unused
static uint4 stage1;
static uint4 stage1b;
static float4 textureFactor;
static uint alphaFunc;      // 0: alpha test off, else D3DCMP_*
static float alphaRef;      // 0..255
static uint psFlags;        // FLAG_SPECULARON, FLAG_FILTER2D

#ifdef GROUND_SLOTS
// GroundMesh's quads name their textures themselves (the flat `slots`), so one draw samples many.
static uint pixelSlots;
#endif

#ifdef BINDLESS
// bindless.cpp's sizes. The slots are push constants, uniform over the draw: no NonUniformResourceIndex.
#ifdef GROUND_ARRAY
// [Render] GroundArrays: the ground's sheets as slices of texture arrays (render/ground_textures.cpp); the table's
// entries for them are array views.
Texture2DArray textureTable[8192] : register(t0, space1);
#else
Texture2D textureTable[8192] : register(t0, space1);
#endif
SamplerState samplerArray[32] : register(s0);
#ifdef GROUND_SLOTS
#define tex0 textureTable[NonUniformResourceIndex(pixelSlots & 0xFFFF)]
#define tex1 textureTable[NonUniformResourceIndex(pixelSlots >> 16)]
#elif defined(SKIN_STREAM)
// Uniform within a command, but one wave may hold several commands' pixels.
#define tex0 textureTable[NonUniformResourceIndex(DRAW.textureSlots & 0xFFFF)]
#define tex1 textureTable[NonUniformResourceIndex(DRAW.textureSlots >> 16)]
#else
#define tex0 textureTable[DRAW.textureSlots & 0xFFFF]
#define tex1 textureTable[DRAW.textureSlots >> 16]
#endif
#ifdef SKIN_STREAM
#define samp0 samplerArray[NonUniformResourceIndex(DRAW.samplerSlots & 0xFFFF)]
#define samp1 samplerArray[NonUniformResourceIndex(DRAW.samplerSlots >> 16)]
#else
#define samp0 samplerArray[DRAW.samplerSlots & 0xFFFF]
#define samp1 samplerArray[DRAW.samplerSlots >> 16]
#endif
#else
#ifdef GROUND_ARRAY
Texture2DArray tex0 : register(t0);
Texture2DArray tex1 : register(t1);
#else
Texture2D tex0 : register(t0);
Texture2D tex1 : register(t1);
#endif
SamplerState samp0 : register(s0);
SamplerState samp1 : register(s1);
#endif

// Semantics without digits: NVRHI's Direct3D 12 input layouts number a name's elements from 0. The order is the
// Vulkan locations' (device.cpp lists the attributes in this order).
struct VSIn
{
    float4 position : POSITION;
    float3 normal : NORMAL;
    uint diffuse : DIFFUSE;
    uint specular : SPECULAR;
    float4 tc0 : TEXA;
    float4 tc1 : TEXB;
    float4 tc2 : TEXC;
    float4 tc3 : TEXD;
    uint boneIndices : BONES;   // FLAG_SKIN: four palette indices, one per byte
    float4 weights : WEIGHTS;
#ifdef GROUND_SLOTS
    uint slots : SLOTS;
#endif
#ifdef GROUND_ONEPASS
    // [Render] GroundOnePass: a tile's base texture and blend layers in one quad (render/ground_mesh.cpp): up to six
    // texture coordinates and what each sample is (groundOnePass).
    float4 uvA : UVA;
    float4 uvB : UVB;
    float4 uvC : UVC;
    uint roles : ROLES;
#endif
#ifdef SKIN_STREAM
    uint4 drawA : DRAWA;        // per instance: DrawConstants 0-3, 4-7, 8
    uint4 drawB : DRAWB;
    uint drawC : DRAWC;
#endif
};

struct VSOut
{
    float4 position : SV_Position;
    float4 diffuse : COLOR0;
    float4 specular : COLOR1;
    float2 uv0 : TEXCOORD0;
    float2 uv1 : TEXCOORD1;
#ifdef GROUND_SLOTS
    nointerpolation uint slots : SLOTS;
#endif
#ifdef GROUND_ONEPASS
    float4 uvA : TEXCOORD2;
    float4 uvB : TEXCOORD3;
    float4 uvC : TEXCOORD4;
    nointerpolation uint roles : ROLES;
#endif
#ifdef SKIN_STREAM
    nointerpolation uint4 drawA : DRAWA;
    nointerpolation uint4 drawB : DRAWB;
    nointerpolation uint drawC : DRAWC;
#endif
};

float4 unpackColor(uint c)
{
    return float4((c >> 16) & 255, (c >> 8) & 255, c & 255, c >> 24) / 255.0;
}

float4 materialColor(uint source, float4 material, float4 color1, float4 color2)
{
    if ((vsFlags & FLAG_COLORVERTEX) != 0)
    {
        if (source == 1 && (vsFlags & FLAG_DIFFUSE) != 0)
            return color1;
        if (source == 2 && (vsFlags & FLAG_SPECULAR) != 0)
            return color2;
    }
    return material;
}

float2 texCoord(uint stage, VSIn v)
{
    const uint info = texCoords[stage];
    const uint set = (vsFlags & FLAG_SKIN) != 0 ? 0 : info & 0xFFFF;     // a skinned mesh has one set
    float4 tc = set == 0 ? v.tc0 : set == 1 ? v.tc1 : set == 2 ? v.tc2 : v.tc3;
    if (((info >> 16) & 0xFF) != 0)
    {
        // Two coordinates go in as (u, v, 1, 0): the matrix's third row is the translation, as in Direct3D 9.
        float4 t = mul(float4(tc.xy, 1.0, 0.0), vsMatrix(12 + stage * 4));
        if (((info >> 24) & 1) != 0 && t.w != 0.0)
            t.xy /= t.w;
        return t.xy;
    }
    return tc.xy;
}

VSOut vsMain(VSIn v)
{
    VSOut o;
#ifdef SKIN_STREAM
    streamed = unpackDraw(v.drawA, v.drawB, v.drawC);
    o.drawA = v.drawA;
    o.drawB = v.drawB;
    o.drawC = v.drawC;
#endif
    const float4 color1 = (vsFlags & FLAG_DIFFUSE) == 0 ? float4(1, 1, 1, 1)
        : (vsFlags & FLAG_SKINCOLOR) != 0 ? skinColor : unpackColor(v.diffuse);
    const float4 color2 = (vsFlags & FLAG_SPECULAR) != 0 ? unpackColor(v.specular) : float4(0, 0, 0, 0);

    if ((vsFlags & FLAG_RHW) != 0)
    {
        // Screen pixels of the render target, Direct3D 9's pixel centers (integer coordinates) moved to the half pixel
        // of today's APIs; w = 1 / rhw keeps texturing perspective correct. An edge on whole pixels (the game's sprites)
        // runs exactly through pixel centers, and the rounding of the scale to clip space put it a hair to either side:
        // where it fell right of (below) the center, a sprite's first column (row) was left out, a 1-pixel line of
        // what is behind. Two 256ths of a pixel to the left and up (beyond the rasterizer's 1/256 snapping) keep
        // those pixels in, as Direct3D 9's top-left rule did, and leave edges between the centers where they were.
        float4 p = v.position;
        if ((vsFlags & FLAG_GROUND) != 0)
            p = float4(v.position.xy * groundTransform.x + groundTransform.yz, groundTransform.w, 1.0);
        const float w = p.w != 0.0 ? 1.0 / p.w : 1.0;
        const float kCenter = 0.5 - 1.0 / 128.0;
        const float x = (p.x + kCenter) * target.z * 2.0 - 1.0;
        const float y = 1.0 - (p.y + kCenter) * target.w * 2.0;
        o.position = float4(x * w, y * w, p.z * w, w);
        o.diffuse = color1;
        o.specular = color2;
    }
    else
    {
        float3 position = v.position.xyz;
        float3 normal = v.normal;
        if ((vsFlags & FLAG_SKIN) != 0)
        {
            const float4 bind = float4(v.position.xyz, 1.0);
            position = 0;
            normal = 0;
            [unroll] for (uint k = 0; k < 4; ++k)
            {
                const uint b = ((v.boneIndices >> (k * 8)) & 0xFF) * 3;
                const float w = v.weights[k];
                const float4 r0 = boneRow(b), r1 = boneRow(b + 1), r2 = boneRow(b + 2);
                position += w * float3(dot(r0, bind), dot(r1, bind), dot(r2, bind));
                normal += w * float3(dot(r0.xyz, v.normal), dot(r1.xyz, v.normal), dot(r2.xyz, v.normal));
            }
            if ((vsFlags & FLAG_SKINNORMALIZE) != 0 && dot(normal, normal) > 0.0)
                normal = normalize(normal);
        }
        const float4 viewPos = mul(float4(position, 1.0), worldView);
        o.position = mul(viewPos, projection);
        if ((vsFlags & FLAG_LIGHTING) != 0)
        {
            const float4 mDiffuse = materialColor(materialSources & 3, materialDiffuse, color1, color2);
            const float4 mSpecular = materialColor((materialSources >> 2) & 3, materialSpecular, color1, color2);
            const float4 mAmbient = materialColor((materialSources >> 4) & 3, materialAmbient, color1, color2);
            const float4 mEmissive = materialColor((materialSources >> 6) & 3, materialEmissive, color1, color2);
            float3 n = float3(0, 0, 0);
            if ((vsFlags & FLAG_NORMAL) != 0)
            {
                n = mul(float4(normal, 0.0), normalMatrix).xyz;
                if ((vsFlags & FLAG_NORMALIZE) != 0 && dot(n, n) > 0.0)
                    n = normalize(n);
            }
            const float3 p = viewPos.xyz;
            const float3 eye = (vsFlags & FLAG_LOCALVIEWER) != 0 ? -normalize(p) : float3(0, 0, -1);
            float3 diffuse = float3(0, 0, 0), specular = float3(0, 0, 0), ambientSum = float3(0, 0, 0);
            for (uint i = 0; i < lightCount; ++i)
            {
                const Light l = loadLight(i);
                const uint type = (uint)l.position.w;
                float3 toLight;
                float atten = 1.0;
                if (type == 3)
                {
                    toLight = -l.direction.xyz;
                }
                else
                {
                    const float3 d = l.position.xyz - p;
                    const float dist = length(d);
                    if (dist > l.attenuation.x)
                        continue;
                    toLight = dist > 0.0 ? d / dist : float3(0, 0, 1);
                    const float denom = l.attenuation.y + l.attenuation.z * dist + l.attenuation.w * dist * dist;
                    atten = denom > 0.0 ? 1.0 / denom : 1.0;
                    if (type == 2)
                    {
                        const float rho = dot(-toLight, l.direction.xyz);
                        if (rho <= l.spot.z)
                            atten = 0.0;
                        else if (rho <= l.spot.y)
                        {
                            const float range = l.spot.y - l.spot.z;
                            atten *= range > 0.0 ? pow(saturate((rho - l.spot.z) / range), l.spot.x) : 1.0;
                        }
                    }
                }
                ambientSum += l.ambient.rgb * atten;
                const float ndotl = dot(n, toLight);
                if (ndotl > 0.0)
                {
                    diffuse += l.diffuse.rgb * ndotl * atten;
                    if ((vsFlags & FLAG_SPECULARON) != 0 && power > 0.0)
                    {
                        const float3 h = normalize(toLight + eye);
                        specular += l.specular.rgb * pow(saturate(dot(n, h)), power) * atten;
                    }
                }
            }
            o.diffuse.rgb = saturate(mEmissive.rgb + sceneAmbient.rgb * mAmbient.rgb + ambientSum * mAmbient.rgb + diffuse * mDiffuse.rgb);
            o.diffuse.a = saturate(mDiffuse.a);
            o.specular = float4(saturate(specular * mSpecular.rgb), 0.0);
        }
        else
        {
            o.diffuse = color1;
            o.specular = color2;
        }
    }
    if ((vsFlags & FLAG_DEPTHBAND) != 0)
        o.position.z = o.position.z * depthMap.x + depthMap.y * o.position.w;
    o.uv0 = texCoord(0, v);
    o.uv1 = texCoord(1, v);
#ifdef GROUND_SLOTS
    o.slots = v.slots;
#endif
#ifdef GROUND_ONEPASS
    o.uvA = v.uvA;
    o.uvB = v.uvB;
    o.uvC = v.uvC;
    o.roles = v.roles;
#endif
    return o;
}

// D3DTA_*: 0 diffuse, 1 current, 2 texture, 3 texture factor, 4 specular; 0x10 complement, 0x20 alpha replicate.
float4 argument(uint a, float4 current, float4 diffuse, float4 specular, float4 texel)
{
    float4 x;
    switch (a & 0xF)
    {
    case 0: x = diffuse; break;
    case 1: x = current; break;
    case 2: x = texel; break;
    case 3: x = textureFactor; break;
    case 4: x = specular; break;
    default: x = current; break;
    }
    if ((a & 0x10) != 0)
        x = 1.0 - x;
    if ((a & 0x20) != 0)
        x = x.aaaa;
    return x;
}

// D3DTOP_* on one channel set (color or alpha); both arguments already chosen.
float4 operation(uint op, float4 a1, float4 a2, float4 current, float4 diffuse, float4 texel)
{
    switch (op)
    {
    case 2: return a1;                                      // SELECTARG1
    case 3: return a2;                                      // SELECTARG2
    case 4: return a1 * a2;                                 // MODULATE
    case 5: return saturate(a1 * a2 * 2.0);                 // MODULATE2X
    case 6: return saturate(a1 * a2 * 4.0);                 // MODULATE4X
    case 7: return saturate(a1 + a2);                       // ADD
    case 8: return saturate(a1 + a2 - 0.5);                 // ADDSIGNED
    case 9: return saturate((a1 + a2 - 0.5) * 2.0);         // ADDSIGNED2X
    case 10: return saturate(a1 - a2);                      // SUBTRACT
    case 11: return saturate(a1 + a2 - a1 * a2);            // ADDSMOOTH
    case 12: return lerp(a2, a1, diffuse.a);                // BLENDDIFFUSEALPHA
    case 13: return lerp(a2, a1, texel.a);                  // BLENDTEXTUREALPHA
    case 14: return lerp(a2, a1, textureFactor.a);          // BLENDFACTORALPHA
    case 15: return saturate(a1 + a2 * (1.0 - texel.a));    // BLENDTEXTUREALPHAPM
    case 16: return lerp(a2, a1, current.a);                // BLENDCURRENTALPHA
    case 18: return saturate(a1 + a1.a * a2);               // MODULATEALPHA_ADDCOLOR
    case 19: return saturate(a1 * a2 + a1.a);               // MODULATECOLOR_ADDALPHA
    case 20: return saturate((1.0 - a1.a) * a2 + a1);       // MODULATEINVALPHA_ADDCOLOR
    case 21: return saturate((1.0 - a1) * a2 + a1.a);       // MODULATEINVCOLOR_ADDALPHA
    case 24: return saturate(dot(a1.rgb - 0.5, a2.rgb - 0.5) * 4.0).xxxx;  // DOTPRODUCT3
    default: return a1;                                     // PREMODULATE, BUMPENVMAP*: not done
    }
}

// One texture stage: COLOROP 1 (DISABLE) ends the cascade, the caller checks.
float4 stage(uint4 s, uint4 sb, float4 current, float4 diffuse, float4 specular, float4 texel)
{
    const float4 c1 = argument(s.y, current, diffuse, specular, texel);
    const float4 c2 = argument(s.z, current, diffuse, specular, texel);
    const float4 color = operation(s.x, c1, c2, current, diffuse, texel);
    float alpha = current.a;
    if (s.w > 1)
    {
        const float4 a1 = argument(sb.x, current, diffuse, specular, texel);
        const float4 a2 = argument(sb.y, current, diffuse, specular, texel);
        alpha = operation(s.w, a1.aaaa, a2.aaaa, current, diffuse, texel).a;
    }
    return float4(color.rgb, alpha);
}

#ifndef GROUND_ARRAY
// [Render] SpriteFilter: an edge-directed magnification filter in the manner of xBR (level 1), for the game's
// point-sampled 2D art (ground tiles, sprites) in the world view. Each screen pixel looks at the texel it falls in (E)
// and the 5x5 texels around it, mirrored so that the corner of E nearest to the pixel is the lower right one. Where an
// edge runs across that corner (the weighted color distances along it are smaller than across it), the corner is cut
// along the diagonal: the pixel takes the color of the neighbour on the edge's side, blended over one screen pixel at
// the cut. Elsewhere it is E, as point sampling gives. Texels are read with Load (no filtering), clamped to the texture.
float colorDistance(float4 a, float4 b)
{
    const float3 d = a.rgb - b.rgb;
    // Luma weighs most; alpha edges (sprite outlines) count like color.
    return abs(dot(d, float3(0.299, 0.587, 0.114))) * 2.0 + dot(abs(d), float3(0.333, 0.333, 0.333)) + abs(a.a - b.a) * 2.0;
}

float4 texelAt(int2 p, int2 size)
{
    return tex0.Load(int3(clamp(p, int2(0, 0), size - 1), 0));
}

float4 filter2D(float2 uv)
{
    uint w, h;
    tex0.GetDimensions(w, h);
    const int2 size = int2(w, h);
    const float2 t = uv * float2(size);
    const int2 e = int2(floor(t));
    const float2 f = t - float2(e);
    // Mirror so that the nearest corner is (+1, +1).
    const int2 d = int2(f.x >= 0.5 ? 1 : -1, f.y >= 0.5 ? 1 : -1);
    const float2 q = float2(d.x > 0 ? f.x : 1.0 - f.x, d.y > 0 ? f.y : 1.0 - f.y);     // 0.5 .. 1 toward the corner
    const float4 E = texelAt(e, size);
    const float4 F = texelAt(e + int2(d.x, 0), size);
    const float4 H = texelAt(e + int2(0, d.y), size);
    const float4 I = texelAt(e + d, size);
    const float4 D = texelAt(e - int2(d.x, 0), size);
    const float4 B = texelAt(e - int2(0, d.y), size);
    const float4 C = texelAt(e + int2(d.x, -d.y), size);
    const float4 G = texelAt(e + int2(-d.x, d.y), size);
    const float4 F4 = texelAt(e + int2(2 * d.x, 0), size);
    const float4 I4 = texelAt(e + int2(2 * d.x, d.y), size);
    const float4 H5 = texelAt(e + int2(0, 2 * d.y), size);
    const float4 I5 = texelAt(e + int2(d.x, 2 * d.y), size);
    // The edge F-H (across the corner) against E-I (along it).
    const float along = colorDistance(E, C) + colorDistance(E, G) + colorDistance(I, F4) + colorDistance(I, H5) + 4.0 * colorDistance(H, F);
    const float across = colorDistance(H, D) + colorDistance(H, I5) + colorDistance(F, I4) + colorDistance(F, B) + 4.0 * colorDistance(E, I);
    if (!(along < across) || colorDistance(E, F) < 1e-4 || colorDistance(E, H) < 1e-4)
    {
        return E;
    }
    const float4 other = colorDistance(E, F) <= colorDistance(E, H) ? F : H;
    // The cut: the diagonal through the corner's middle (q.x + q.y = 1.5 of the texel), one screen pixel soft.
    const float position = q.x + q.y - 1.5;
    const float width = max(fwidth(t.x) + fwidth(t.y), 1e-4);
    const float cover = saturate(position / width + 0.5);
    return lerp(E, other, cover);
}

#endif

bool alphaPasses(float alpha)
{
    const float a = round(saturate(alpha) * 255.0);
    switch (alphaFunc)
    {
    case 1: return false;                   // NEVER
    case 2: return a < alphaRef;            // LESS
    case 3: return a == alphaRef;           // EQUAL
    case 4: return a <= alphaRef;           // LESSEQUAL
    case 5: return a > alphaRef;            // GREATER
    case 6: return a != alphaRef;           // NOTEQUAL
    case 7: return a >= alphaRef;           // GREATEREQUAL
    default: return true;                   // 0 (test off), ALWAYS
    }
}

#ifdef GROUND_ARRAY
// GroundArrays: a ground coordinate carries its sheet's slice as u + 2 * slice (the cell coordinates lie within -0.01 ..
// 1.01, render/ground_mesh.cpp), so neither the vertex format nor the vertex shader changes. Wrap addressing then works
// on the sheet itself.
float3 arrayCoord(float2 uv)
{
    const float slice = floor((uv.x + 0.5) * 0.5);
    return float3(uv.x - 2.0 * slice, uv.y, slice);
}
#define SAMPLE0(uv) tex0.Sample(samp0, arrayCoord(uv))
#define SAMPLE1(uv) tex1.Sample(samp1, arrayCoord(uv))
// GroundMips: one-pass samples sit in a branch, so their gradients are taken before it (all six, in uniform flow).
#define SAMPLELEVEL(t, uv) t.SampleGrad(samp0, arrayCoord(uv), gx, gy)
#else
#define SAMPLE0(uv) tex0.Sample(samp0, uv)
#define SAMPLE1(uv) tex1.Sample(samp1, uv)
#define SAMPLELEVEL(t, uv) t.SampleLevel(samp0, uv, 0)
#endif

// Level 0's alpha filtered bilinearly (the sprite sampler's minification without levels), whatever the magnification
// filter: the 2x2 the sample falls in and its weights.
float bilinearAlpha0(float2 uv)
{
#ifdef GROUND_ARRAY
    const float3 c = arrayCoord(uv);
    uint w, h, elements, levels;
    tex0.GetDimensions(0, w, h, elements, levels);
    const float2 t = c.xy * float2(w, h) - 0.5;
    const float4 a = tex0.GatherAlpha(samp0, float3((floor(t) + 1.0) / float2(w, h), c.z));
#else
    uint w, h, levels;
    tex0.GetDimensions(0, w, h, levels);
    const float2 t = uv * float2(w, h) - 0.5;
    const float4 a = tex0.GatherAlpha(samp0, (floor(t) + 1.0) / float2(w, h));     // (0,1) (1,1) (1,0) (0,0)
#endif
    const float2 f = frac(t);
    return lerp(lerp(a.w, a.z, f.x), lerp(a.x, a.y, f.x), f.y);
}

#ifdef GROUND_ONEPASS
// Sample j of a one-pass tile: from atlas page 0 (stage 0's texture) or page 1 (stage 1's), bit 16 + j of the roles.
// No mipmaps on the pages: SampleLevel, which also stays valid in the branch (arrays: SampleGrad with the gradients).
float4 groundSample(uint roles, uint j, float2 uv, float2 gx, float2 gy)
{
    float4 t;
    [branch] if (((roles >> (16 + j)) & 1) != 0)
        t = SAMPLELEVEL(tex1, uv);
    else
        t = SAMPLELEVEL(tex0, uv);
    return t;
}

// The game's ground passes for one tile, blended here instead of in the target. Each sample's role (2 bits): 1 a base or
// one-texture layer (texture * light, its alpha * the light's: stage 0 MODULATE for both), 2 a two-texture layer's color
// (texture * light), 3 its mask (alpha of the texture: stage 1 SELECTARG1), 0 the end. Each layer goes over what is
// below with its alpha (SRCALPHA, INVSRCALPHA); the result is premultiplied and drawn with ONE, INVSRCALPHA, so the
// target ends up as it would after the passes (to the rounding of the passes' 8-bit targets).
float4 groundOnePass(VSOut i)
{
    const uint r = i.roles;
    const float4 d = i.diffuse;
    const float2 uv[6] = {i.uvA.xy, i.uvA.zw, i.uvB.xy, i.uvB.zw, i.uvC.xy, i.uvC.zw};
    float2 gx[6], gy[6];
    [unroll] for (uint k = 0; k < 6; ++k)
    {
        gx[k] = ddx(uv[k]);
        gy[k] = ddy(uv[k]);
    }
    float3 color = 0;
    float through = 1;          // how much of the target shows through
    float3 pending = 0;
    [unroll] for (uint j = 0; j < 6; ++j)
    {
        const uint role = (r >> (2 * j)) & 3;
        if (role == 0)
            break;
        const float4 t = groundSample(r, j, uv[j], gx[j], gy[j]);
        if (role == 2)
        {
            pending = t.rgb * d.rgb;
            continue;
        }
        const float3 c = role == 1 ? t.rgb * d.rgb : pending;
        const float a = role == 1 ? t.a * d.a : t.a;
        color = color * (1.0 - a) + c * a;
        through *= 1.0 - a;
    }
    return float4(color, 1.0 - through);
}
#endif

float4 psMain(VSOut i) : SV_Target
{
#ifdef GROUND_ONEPASS
    return groundOnePass(i);
#endif
#ifdef SKIN_STREAM
    streamed = unpackDraw(i.drawA, i.drawB, i.drawC);
#endif
#ifdef GROUND_SLOTS
    pixelSlots = i.slots;
#endif
    stage0 = (DRAW.stage0.xxxx >> uint4(0, 8, 16, 24)) & 255;
    stage1 = (DRAW.stage1.xxxx >> uint4(0, 8, 16, 24)) & 255;
    stage0b = uint4(DRAW.alphaArgs & 63, (DRAW.alphaArgs >> 6) & 63, (DRAW.alphaArgs >> 12) & 1, 0);
    stage1b = uint4((DRAW.alphaArgs >> 16) & 63, (DRAW.alphaArgs >> 22) & 63, (DRAW.alphaArgs >> 28) & 1, 0);
    textureFactor = unpackColor(DRAW.textureFactor);
    alphaFunc = DRAW.alpha & 15;
    alphaRef = float((DRAW.alpha >> 8) & 255);
    psFlags = ((DRAW.alpha & 16) != 0 ? FLAG_SPECULARON : 0) | ((DRAW.alpha & 32) != 0 ? FLAG_FILTER2D : 0);
    float4 current = i.diffuse;
    if (stage0.x > 1)
    {
        float4 texel0 = stage0b.z == 0 ? float4(1, 1, 1, 1)
#ifdef GROUND_ARRAY
            : SAMPLE0(i.uv0);
        // SpriteArrays (this shader with a sprite slice array): coverage from level 0, as below.
        if ((DRAW.alpha & 64) != 0 && stage0b.z != 0)
            texel0.a = bilinearAlpha0(i.uv0);
#else
            : (psFlags & FLAG_FILTER2D) != 0 ? filter2D(i.uv0) : SAMPLE0(i.uv0);
        // SpriteMips: the color through the levels, the coverage from level 0 as without them. A level's alpha is the
        // mean of 2x2, so a cutout's edge moves in by up to a texel of level 0 where it meets a transparent one: where
        // two pieces meet (a wall above, its continuation below) a gap opens, a line of what lies behind.
        if ((DRAW.alpha & 64) != 0 && stage0b.z != 0)
            texel0.a = bilinearAlpha0(i.uv0);
#endif
        current = stage(stage0, stage0b, current, i.diffuse, i.specular, texel0);
        if (stage1.x > 1)
        {
            const float4 texel1 = stage1b.z != 0 ? SAMPLE1(i.uv1) : float4(1, 1, 1, 1);
            current = stage(stage1, stage1b, current, i.diffuse, i.specular, texel1);
        }
    }
    if ((psFlags & FLAG_SPECULARON) != 0)
        current.rgb = saturate(current.rgb + i.specular.rgb);
    if (!alphaPasses(current.a))
        discard;
    return current;
}
