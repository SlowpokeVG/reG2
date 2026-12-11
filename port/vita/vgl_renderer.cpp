#include "vgl_renderer.hpp"
#include <SDL3/SDL_log.h>
#include <psp2/gxm.h>
#include <psp2/kernel/processmgr.h>
#include <algorithm>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

// The shaders are GLSL 1.00, which vitaGL turns into Cg with macros (glsl_translator_hdr.h) and compiles at run time:
// no names s, t, st or ts (its macros for the texture coordinates' letters), no global variables outside uniforms and
// varyings (Cg makes them uniforms), no out parameters, no array constructors, no names of Cg's functions (lit).
namespace
{
// GLRenderer's faithful shaders: the vertex positions in logical pixels with 1/w, the D3D pixel centre offset and the
// texture times the vertex colour. uXform: 2 / the logical size, the offset. No alpha test (the game never asks for
// one) and no branch for an untextured draw (Flush binds a white texel): a discard anywhere in a program turns off the
// PowerVR's hidden surface removal for every draw with it.
const char* kSceneVS =
    "attribute vec3 aPos;\n"
    "attribute vec4 aCol;\n"
    "attribute vec2 aUV;\n"
    "uniform vec4 uXform;\n"
    "varying vec4 vCol;\n"
    "varying vec2 vUV;\n"
    "void main()\n"
    "{\n"
    "    float w = 1.0 / max(aPos.z, 1e-7);\n"
    "    vec2 p = (aPos.xy + uXform.zw) * uXform.xy;\n"
    "    gl_Position = vec4((p.x - 1.0) * w, (p.y - 1.0) * w, 0.0, w);\n"
    "    vCol = aCol;\n"
    "    vUV = aUV;\n"
    "}\n";

const char* kSceneFS =
    "precision highp float;\n"
    "uniform sampler2D uTex;\n"
    "varying vec4 vCol;\n"
    "varying vec2 vUV;\n"
    "void main()\n"
    "{\n"
    "    gl_FragColor = texture2D(uTex, vUV) * vCol;\n"
    "}\n";

// kSceneFS with the bloom's mask as the alpha written (uFlags.z: 0 an opaque draw's none, 1 the blend's, 2 an additive
// draw's brightness).
const char* kGlowFS =
    "precision highp float;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec4 uFlags;\n"
    "varying vec4 vCol;\n"
    "varying vec2 vUV;\n"
    "void main()\n"
    "{\n"
    "    vec4 o = texture2D(uTex, vUV) * vCol;\n"
    "    if (uFlags.z > 1.5) o.a = max(o.r, max(o.g, o.b));\n"
    "    else if (uFlags.z < 0.5) o.a = 0.0;\n"
    "    gl_FragColor = o;\n"
    "}\n";

// A soft shadow (RS_SHADOW) with kSceneVS, and in the same batch the alpha blended sprites, the one it is the shadow of
// among them, all with its texture: the shadow's UVs moved kShadowU along (KeyOf), its sprite's alpha averaged over 3 x 3
// bilinear taps 3/4 of the blur radius apart, the radius the vertex red (texels * 32), times the vertex alpha; the
// sprites as kSceneFS. uTexSize: the texture's size in texels, z 1 for the SPRITE ATLAS. A shadow of a sprite's copy in
// the atlas has where the copy starts in its UVs' whole part, in steps of 4 texels, its own UVs (from -1.5 to 2.5) in the
// rest and its size in the vertex green (texels): its taps are taken and kept inside the copy as they are inside a
// texture of its own (z 0: the start 0, the size the texture's).
const char* kShadowFS =
    "precision highp float;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec4 uTexSize;\n"
    "varying vec4 vCol;\n"
    "varying vec2 vUV;\n"
    "void main()\n"
    "{\n"
    "    if (vUV.x < 2.0)\n"
    "    {\n"
    "        gl_FragColor = texture2D(uTex, vUV) * vCol;\n"
    "    }\n"
    "    else\n"
    "    {\n"
    "        vec2 uv = vUV - vec2(4.0, 0.0);\n"
    "        vec2 org = floor(uv * 0.25) * (4.0 * uTexSize.z);\n"
    "        vec2 own = uv - org - vec2(1.5 * uTexSize.z);\n"
    "        vec2 size = mix(uTexSize.xy, vec2(floor(vCol.g * 255.0 + 0.5)), uTexSize.z);\n"
    "        vec2 stepUV = vec2(vCol.r * (255.0 * 0.75 / 32.0)) / size;\n"
    "        vec2 base = org / uTexSize.xy;\n"
    "        vec2 span = mix(vec2(1.0), size / uTexSize.xy, uTexSize.z);\n"
    "        float sum = 0.0;\n"
    "        for (int y = -1; y <= 1; y++)\n"
    "        {\n"
    "            for (int x = -1; x <= 1; x++)\n"
    "            {\n"
    "                vec2 p = own + vec2(float(x), float(y)) * stepUV;\n"
    "                vec2 inside = step(vec2(0.0), p) * step(p, vec2(1.0));\n"
    "                sum += texture2D(uTex, base + p * span).a * inside.x * inside.y;\n"
    "            }\n"
    "        }\n"
    "        gl_FragColor = vec4(0.0, 0.0, 0.0, sum / 9.0 * vCol.a);\n"
    "    }\n"
    "}\n";
// How far a soft shadow's UVs are moved for kShadowFS to know it (the sprites' are 0 to 1)
const float kShadowU = 4.0f;
// The own UVs of a shadow of a copy in the sprite atlas go from -kShadowOwn to 4 - kShadowOwn (kShadowFS)
const float kShadowOwn = 1.5f;

// A texture over the viewport: the frame on the screen with the gamma, the CPU surface over the frame.
const char* kBlitVS =
    "attribute vec2 aPos;\n"
    "attribute vec2 aUV;\n"
    "varying vec2 vUV;\n"
    "void main()\n"
    "{\n"
    "    gl_Position = vec4(aPos, 0.0, 1.0);\n"
    "    vUV = aUV;\n"
    "}\n";

const char* kBlitFS =
    "precision highp float;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec3 uGamma;\n"
    "varying vec2 vUV;\n"
    "void main()\n"
    "{\n"
    "    vec4 c = texture2D(uTex, vUV);\n"
    "    gl_FragColor = vec4(pow(c.rgb, 1.0 / uGamma), c.a);\n"
    "}\n";

// kBlitFS without the gamma (all 1, the default): no pow over the whole screen.
const char* kCopyFS =
    "precision highp float;\n"
    "uniform sampler2D uTex;\n"
    "varying vec2 vUV;\n"
    "void main()\n"
    "{\n"
    "    gl_FragColor = texture2D(uTex, vUV);\n"
    "}\n";

// Bloom, as GLRenderer's: a 4x4 box down (four bilinear taps) of the colour under the mask, a separable 9 tap gaussian
// (five bilinear taps, between texels where two weigh in), added as the frame is shown. The taps' coordinates come
// from the vertex shader: the SGX reads the texture ahead for those, not for ones the fragment shader works out.
const char* kDownVS =
    "attribute vec2 aPos;\n"
    "attribute vec2 aUV;\n"
    "uniform vec4 uTexel;\n"
    "varying vec2 vUV0;\n"
    "varying vec2 vUV1;\n"
    "varying vec2 vUV2;\n"
    "varying vec2 vUV3;\n"
    "void main()\n"
    "{\n"
    "    gl_Position = vec4(aPos, 0.0, 1.0);\n"
    "    vUV0 = aUV - uTexel.xy;\n"
    "    vUV1 = aUV + vec2(uTexel.x, -uTexel.y);\n"
    "    vUV2 = aUV + vec2(-uTexel.x, uTexel.y);\n"
    "    vUV3 = aUV + uTexel.xy;\n"
    "}\n";

const char* kDownFS =
    "precision highp float;\n"
    "uniform sampler2D uTex;\n"
    "varying vec2 vUV0;\n"
    "varying vec2 vUV1;\n"
    "varying vec2 vUV2;\n"
    "varying vec2 vUV3;\n"
    "void main()\n"
    "{\n"
    "    vec4 a = texture2D(uTex, vUV0);\n"
    "    vec4 b = texture2D(uTex, vUV1);\n"
    "    vec4 c = texture2D(uTex, vUV2);\n"
    "    vec4 d = texture2D(uTex, vUV3);\n"
    "    gl_FragColor = vec4((a.rgb * a.a + b.rgb * b.a + c.rgb * c.a + d.rgb * d.a) * 0.25, 1.0);\n"
    "}\n";

// Weights 0.227027 at the centre, 0.1945946 + 0.1216216 at 1.3846154 texels out and 0.054054 + 0.016216 at 3.2307692.
const char* kBlurVS =
    "attribute vec2 aPos;\n"
    "attribute vec2 aUV;\n"
    "uniform vec4 uStep;\n"
    "varying vec2 vUV0;\n"
    "varying vec2 vUV1;\n"
    "varying vec2 vUV2;\n"
    "varying vec2 vUV3;\n"
    "varying vec2 vUV4;\n"
    "void main()\n"
    "{\n"
    "    gl_Position = vec4(aPos, 0.0, 1.0);\n"
    "    vec2 o1 = uStep.xy * 1.3846154;\n"
    "    vec2 o2 = uStep.xy * 3.2307692;\n"
    "    vUV0 = aUV;\n"
    "    vUV1 = aUV + o1;\n"
    "    vUV2 = aUV - o1;\n"
    "    vUV3 = aUV + o2;\n"
    "    vUV4 = aUV - o2;\n"
    "}\n";

const char* kBlurFS =
    "precision highp float;\n"
    "uniform sampler2D uTex;\n"
    "varying vec2 vUV0;\n"
    "varying vec2 vUV1;\n"
    "varying vec2 vUV2;\n"
    "varying vec2 vUV3;\n"
    "varying vec2 vUV4;\n"
    "void main()\n"
    "{\n"
    "    vec4 c = texture2D(uTex, vUV0) * 0.2270270;\n"
    "    c += (texture2D(uTex, vUV1) + texture2D(uTex, vUV2)) * 0.3162162;\n"
    "    c += (texture2D(uTex, vUV3) + texture2D(uTex, vUV4)) * 0.0702703;\n"
    "    gl_FragColor = c;\n"
    "}\n";

// The frame and its bloom on the screen: uGammaBloom xyz the gamma, w the bloom's strength.
const char* kComposeFS =
    "precision highp float;\n"
    "uniform sampler2D uTex;\n"
    "uniform sampler2D uBloom;\n"
    "uniform vec4 uGammaBloom;\n"
    "varying vec2 vUV;\n"
    "void main()\n"
    "{\n"
    "    vec3 c = min(texture2D(uTex, vUV).rgb + texture2D(uBloom, vUV).rgb * uGammaBloom.w, vec3(1.0));\n"
    "    gl_FragColor = vec4(pow(c, 1.0 / uGammaBloom.xyz), 1.0);\n"
    "}\n";

// kComposeFS without the gamma.
const char* kAddFS =
    "precision highp float;\n"
    "uniform sampler2D uTex;\n"
    "uniform sampler2D uBloom;\n"
    "uniform vec4 uGammaBloom;\n"
    "varying vec2 vUV;\n"
    "void main()\n"
    "{\n"
    "    gl_FragColor = vec4(min(texture2D(uTex, vUV).rgb + texture2D(uBloom, vUV).rgb * uGammaBloom.w, vec3(1.0)), 1.0);\n"
    "}\n";

const s32 kMaxBatchVerts = 6 * 4096;
const s32 kScreenW = 960;
const s32 kScreenH = 544;
// The batch's texture has mip levels and is filtered (with the RenderStateBits of a batch's state).
const u32 kStateMipmap = 1u << 31;
// The tile atlas (VGLRenderer::AtlasReady): cells of a tile with 4 texels repeated around it. Down to mip level 2 a tile's
// levels are those of a texture of its own, to the texel; level 3 (9 texels a cell, the tile half a texel in) still takes
// nothing from the next cell. The furthest zoom's smallest tiles are at level 2 or a little past it. Below level 3 the
// cells' levels are rough: a tile 4 texels across or less.
const s32 kAtlasSize = 2048;
const s32 kAtlasLevels = 12;
const s32 kTileTexels = 64;
const s32 kCellGutter = 4;
const s32 kCellSize = kTileTexels + 2 * kCellGutter;
const s32 kCellsAcross = kAtlasSize / kCellSize;
const s32 kAtlasCells = kCellsAcross * kCellsAcross;
// Scenes a freed cell waits before it is taken again: past the frames vitaGL may still have in flight.
const u32 kCellReuseScenes = 8;
// HUD COPIES (VGLRenderer::UpdateHudCopy): the HUD's sprites, each its own texture, are uploaded while the HUD draws and
// also copied into the atlas, where its text and icons, drawn without filtering, share draw calls: a glyph was one
// each. A copy is the texture's level 0 with a texel of its edges around it (as CLAMP_TO_EDGE gives), in a place of
// its size's class in a cell: 8, 16, 32 and 64 texels, 7, 4, 2 and 1 to a cell's row. Drawn with the nearest texel
// only, never from the levels below: those draws read what the texture's own would. Texels changed at an upload go to
// a new place, the old one taken again only after kCellReuseScenes (the score's rolling digits change in a frame).
const s32 kHudCellsMax = 64; // of the atlas's cells, the rest the tiles'
const s32 kHudPlaceBits = 6; // a place: its cell << kHudPlaceBits | its index in the cell

s32 HudSize(s32 cls)
{
    return 8 << cls;
}

s32 HudPerRow(s32 cls)
{
    return kCellSize / (HudSize(cls) + 2);
}

// The texels' hash (FNV-1a over 32-bit words), their count in it
uint64_t HudHash(const u32* pData, s32 count)
{
    uint64_t h = 1469598103934665603ull ^ (uint64_t)count;
    for (s32 i = 0; i < count; i++)
    {
        h = (h ^ pData[i]) * 1099511628211ull;
    }
    return h;
}

// The corners' UVs inside lo .. hi
bool UvsWithin(const RVertex* pVerts, s32 count, f32 lo, f32 hi)
{
    for (s32 i = 0; i < count; i++)
    {
        const RVertex& v = pVerts[i];
        if (!(v.u >= lo && v.u <= hi && v.v >= lo && v.v <= hi))
        {
            return false;
        }
    }
    return true;
}

// A copy is drawn from where its UVs are no further out than half its edge's texel: further, the texture's own clamps.
bool HudUvsInside(const RVertex* pVerts, s32 count, const RTexture* pTex)
{
    const f32 margin = 0.5f / (f32)HudSize(pTex->mHudClass);
    return UvsWithin(pVerts, count, -margin, 1.0f + margin);
}

// SPRITE ATLAS (VGLRenderer::UploadSprite): the game's sprites (SetGameTexture's textures first uploaded while sprites or
// their soft shadows draw), each its own texture, one per sprite and remap, were most of the frame's draw calls: a new
// batch at each sprite with another texture, its shadow in it (1.2's log: 113 to 146 a frame of 144 to 286, x8 traffic).
// In a texture of their own as the tiles are in theirs, a frame's sprites and shadows are a few batches. 14 x 14 blocks of
// 144 texels, each of one size's regions: 81 of 16 texels for the sprites of 8, 36 of 24 for 16, 9 of 48 for 32, 4 of 72
// for 64, 1 of 144 for 128 (larger ones keep a texture of their own); a sprite's slot in the middle of its region, its edge
// texels repeated 4 or 8 times around it (as CLAMP_TO_EDGE gives), its mip levels made here and written into the
// texture's memory directly. Regions start at multiples of 8 texels: down to level 3 a copy's levels are those of a
// texture of its own (but for the edges' repeated texels from level 1 on), below they are rough (written where a level's
// texel is the region's alone).
// The copy is the sprite's only texels: with no room it takes the region of the copy drawn longest ago, if not drawn for
// kSprEvictAge scenes (the frames in flight long done with it), which gbh_api uploads again when it is drawn again
// (TextureLost); else a block of another size none of whose copies were drawn for as long; else the sprite gets a texture
// of its own as before, and is tried again every kSprRetryScenes scenes while there is room. Drawn past its edges (UVs
// further out than kSprMargin texels), it gets a texture of its own at its next upload, which is at once.
const s32 kSprBlock = 144;
const s32 kSprBlocksAcross = kAtlasSize / kSprBlock;
const s32 kSprBlocks = kSprBlocksAcross * kSprBlocksAcross;
const s32 kSprPerBlockMax = 81;
const s32 kSprPerRow[5] = {9, 6, 3, 2, 1};
const u32 kSprEvictAge = 30;
const u32 kSprRetryScenes = 64;
const f32 kSprMargin = 3.0f;

s32 SprSlot(s32 cls)
{
    return 8 << cls;
}

s32 SprRegionSize(s32 cls)
{
    return kSprBlock / kSprPerRow[cls];
}

s32 SprGutter(s32 cls)
{
    return (SprRegionSize(cls) - SprSlot(cls)) / 2;
}

s32 SprPerBlock(s32 cls)
{
    return kSprPerRow[cls] * kSprPerRow[cls];
}

// A region's first texel (its gutter's) in the atlas
void SprRegionAt(s32 region, s32 cls, s32* pX, s32* pY)
{
    const s32 block = region / kSprPerBlockMax, index = region % kSprPerBlockMax;
    const s32 size = SprRegionSize(cls), perRow = kSprPerRow[cls];
    *pX = (block % kSprBlocksAcross) * kSprBlock + (index % perRow) * size;
    *pY = (block / kSprBlocksAcross) * kSprBlock + (index / perRow) * size;
}

// Where a level of a 2048 texel atlas starts in its memory (vitaGL's layout: the levels one after another, each row at
// least 8 texels)
size_t AtlasLevelOffset(s32 level)
{
    size_t offset = 0;
    for (s32 l = 0; l < level; l++)
    {
        const size_t size = (size_t)(kAtlasSize >> l);
        offset += (size < 8 ? 8 : size) * size * 4;
    }
    return offset;
}

// A box of texels' average, channel by channel
u32 BoxAverage(const u32* pTexels, s32 stride, s32 n)
{
    u32 sum[4] = {0, 0, 0, 0};
    for (s32 y = 0; y < n; y++)
    {
        for (s32 x = 0; x < n; x++)
        {
            const u32 c = pTexels[(size_t)y * stride + x];
            sum[0] += c & 0xFF;
            sum[1] += (c >> 8) & 0xFF;
            sum[2] += (c >> 16) & 0xFF;
            sum[3] += c >> 24;
        }
    }
    const u32 count = (u32)(n * n);
    u32 out = 0;
    for (s32 k = 0; k < 4; k++)
    {
        out |= ((sum[k] + count / 2) / count) << (8 * k);
    }
    return out;
}

GLuint Compile(GLenum stage, const char* pSource, const char** ppError)
{
    static char sLog[1024];
    const GLuint shader = glCreateShader(stage);
    glShaderSource(shader, 1, &pSource, NULL);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok != GL_TRUE)
    {
        sLog[0] = 0;
        glGetShaderInfoLog(shader, sizeof(sLog) - 1, NULL, sLog);
        SDL_Log("vitaGL: %s shader: %s", stage == GL_VERTEX_SHADER ? "vertex" : "fragment", sLog);
        *ppError = sLog[0] ? sLog : "a shader did not compile (is ur0:data/libshacccg.suprx there?)";
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

// Attributes 0 and up in the order of names; the sampler uTex on unit 0.
GLuint Link(const char* pVs, const char* pFs, const char* const* ppNames, int names, const char** ppError)
{
    const GLuint vs = Compile(GL_VERTEX_SHADER, pVs, ppError);
    if (!vs)
    {
        return 0;
    }
    const GLuint fs = Compile(GL_FRAGMENT_SHADER, pFs, ppError);
    if (!fs)
    {
        glDeleteShader(vs);
        return 0;
    }
    const GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    for (int i = 0; i < names; i++)
    {
        glBindAttribLocation(program, i, ppNames[i]);
    }
    glLinkProgram(program);
    // vitaGL translates and compiles GLSL shaders in glLinkProgram (its default VGL_MODE_POSTPONED), where a shader
    // always "compiled" and the program linked even when the compiler failed: outside that mode, the compile status is
    // whether vitaShaRK made the shader, and the log is its compiler's.
    vglSetSemanticBindingMode(VGL_MODE_SHADER_PAIR);
    const GLuint stages[2] = {vs, fs};
    bool compiled = true;
    for (GLuint shader : stages)
    {
        GLint status = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
        static char sLog[1024];
        sLog[0] = 0;
        glGetShaderInfoLog(shader, sizeof(sLog) - 1, NULL, sLog);
        if (sLog[0] || status != GL_TRUE)
        {
            SDL_Log("vitaGL: %s shader %s: %s", shader == vs ? "vertex" : "fragment",
                    status == GL_TRUE ? "compiled" : "did not compile", sLog[0] ? sLog : "(no log)");
        }
        if (status != GL_TRUE)
        {
            compiled = false;
            *ppError = sLog[0] ? sLog : "a shader did not compile (is ur0:data/libshacccg.suprx there?)";
            break; // its log stays the error's
        }
    }
    vglSetSemanticBindingMode(VGL_MODE_POSTPONED);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!compiled || ok != GL_TRUE)
    {
        if (compiled)
        {
            *ppError = "a shader program did not link";
        }
        glDeleteProgram(program);
        return 0;
    }
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uTex"), 0);
    return program;
}

void TextureParameters()
{
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

// The largest rectangle of the frame's shape in the drawable, centred.
void Letterbox(s32 frameW, s32 frameH, s32 drawableW, s32 drawableH, s32* pX, s32* pY, s32* pW, s32* pH)
{
    s32 w = drawableW;
    s32 h = (s32)((long long)drawableW * frameH / frameW);
    if (h > drawableH)
    {
        h = drawableH;
        w = (s32)((long long)drawableH * frameW / frameH);
    }
    *pX = (drawableW - w) / 2;
    *pY = (drawableH - h) / 2;
    *pW = w;
    *pH = h;
}

// An alpha texture with its transparent texels given the colour of their visible neighbours (two texels out), alpha
// kept: vitaGL's mip levels are plain 2x2 boxes, which would otherwise bring in the transparent texels' palette colour
// at the edges (GLRenderer's Downsample weighs by alpha instead). A texel with no visible neighbour is passed over at
// the cost of a test: a sprite's slot is mostly empty, and the cars' damage textures are uploaded again and again.
void Dilate(const u32* pSrc, s32 w, s32 h, std::vector<u32>& out)
{
    static std::vector<u8> sFilled;
    static std::vector<u8> sNext;
    static std::vector<u8> sNear;
    const size_t n = (size_t)w * h;
    out.assign(pSrc, pSrc + n);
    sFilled.resize(n);
    sNear.resize(n);
    for (size_t i = 0; i < n; i++)
    {
        sFilled[i] = (pSrc[i] >> 24) != 0;
    }
    for (int pass = 0; pass < 2; pass++)
    {
        // A filled texel in the row at x - 1 .. x + 1: with the rows above and below, whether any neighbour is.
        for (s32 y = 0; y < h; y++)
        {
            const u8* pRow = &sFilled[(size_t)y * w];
            u8* pNear = &sNear[(size_t)y * w];
            for (s32 x = 0; x < w; x++)
            {
                pNear[x] = pRow[x] | (x > 0 ? pRow[x - 1] : 0) | (x + 1 < w ? pRow[x + 1] : 0);
            }
        }
        sNext = sFilled;
        for (s32 y = 0; y < h; y++)
        {
            for (s32 x = 0; x < w; x++)
            {
                const size_t i = (size_t)y * w + x;
                if (sFilled[i] || !(sNear[i] | (y > 0 ? sNear[i - w] : 0) | (y + 1 < h ? sNear[i + w] : 0)))
                {
                    continue;
                }
                u32 sum[3] = {0, 0, 0};
                u32 count = 0;
                for (s32 ny = y - 1; ny <= y + 1; ny++)
                {
                    for (s32 nx = x - 1; nx <= x + 1; nx++)
                    {
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h || !sFilled[(size_t)ny * w + nx])
                        {
                            continue;
                        }
                        const u32 c = out[(size_t)ny * w + nx];
                        sum[0] += c & 0xFF;
                        sum[1] += (c >> 8) & 0xFF;
                        sum[2] += (c >> 16) & 0xFF;
                        count++;
                    }
                }
                out[i] = ((sum[0] + count / 2) / count) | (((sum[1] + count / 2) / count) << 8) | (((sum[2] + count / 2) / count) << 16);
                sNext[i] = 1;
            }
        }
        sFilled.swap(sNext);
    }
}

// SHOW FPS's times of the calls into vitaGL (VGLRenderer::SetTiming), in microseconds: all of them, POST's (the bloom
// and the frame's last copy), the scene's longest single call since the last read; and PROFILER's by kind. Only the
// outermost of nested calls counts, as its kind; no clock is read while timing is off. With PROFILER on, each is its
// part kGl too.
enum GlKind
{
    kGlOther,
    kGlPost,
    kGlDraw, // a batch drawn (Flush)
    kGlUpload, // a texture uploaded or freed
    kGlKinds
};
bool sTiming;
s32 sTimingDepth;
SceUInt64 sGlUs, sPostUs, sGlMaxUs;
SceUInt64 sKindUs[kGlKinds];

class GLTime
{
  public:
    explicit GLTime(int kind = kGlOther) : mStart(0), mKind(kind)
    {
        if (sTimingDepth++ == 0)
        {
            mStart = sTiming ? sceKernelGetProcessTimeWide() : 0;
        }
    }
    ~GLTime()
    {
        sTimingDepth--;
        if (mStart)
        {
            const SceUInt64 us = sceKernelGetProcessTimeWide() - mStart;
            sGlUs += us;
            sKindUs[mKind] += us;
            if (mKind == kGlPost)
            {
                sPostUs += us;
            }
            else if (us > sGlMaxUs)
            {
                sGlMaxUs = us;
            }
            // The same two clock reads for PROFILER's part
            if (PortProfile::gOn)
            {
                PortProfile::AddGl(us * 1000);
            }
        }
    }

  private:
    SceUInt64 mStart;
    int mKind;
};

// The forecasts' key for the game's sprites and tiles: all in one texture.
const RTexture* const kOneTexture = reinterpret_cast<const RTexture*>(1);
} // namespace

void VGLRenderer::SetTiming(bool on)
{
    sTiming = on;
}

void VGLRenderer::ReadTimes(unsigned long long* pGlUs, unsigned long long* pPostUs, unsigned long long* pMaxUs)
{
    *pGlUs = sGlUs;
    *pPostUs = sPostUs;
    *pMaxUs = sGlMaxUs;
    sGlMaxUs = 0;
}

void VGLRenderer::ReadStats(PortProfile::RenderStats* pStats) const
{
    *pStats = mStats;
    pStats->calls = mDrawCalls;
    pStats->verts = mVertices;
    pStats->blendSwitches = mBlendSwitches;
    pStats->uploads = mUploads;
    pStats->drawUs = sKindUs[kGlDraw];
    pStats->uploadUs = sKindUs[kGlUpload];
    pStats->postUs = sKindUs[kGlPost];
    pStats->otherUs = sKindUs[kGlOther];
    pStats->swapUs = 0;
}

// PROFILER: vitaGL's memory left, a line for the log.
void port_VitaMemory(char* pOut, size_t size)
{
    snprintf(pOut, size, "memory left, MB: vitaGL's video %.1f of %.1f, its main %.1f of %.1f, physically contiguous %.1f of %.1f",
             vglMemFree(VGL_MEM_VRAM) / 1048576.0, vglMemTotal(VGL_MEM_VRAM) / 1048576.0, vglMemFree(VGL_MEM_RAM) / 1048576.0,
             vglMemTotal(VGL_MEM_RAM) / 1048576.0, vglMemFree(VGL_MEM_PHYCONT) / 1048576.0, vglMemTotal(VGL_MEM_PHYCONT) / 1048576.0);
}

// Under 16 MB of vitaGL's video memory left (its pool of 96): what the frames themselves take comes from it as well.
bool VGLRenderer::TextureMemoryLow() const
{
    return vglMemFree(VGL_MEM_VRAM) < 16u * 1048576u;
}

VGLRenderer::VGLRenderer()
    : mpAtlasData(0), mNextCell(0), mAtlasNo(0), mpSprData(0), mGameTexture(false), mReady(false), mLogicalW(640), mLogicalH(480), mTargetW(640), mTargetH(480), mDrawableW(kScreenW), mDrawableH(kScreenH),
      mClipping(false), mScissorOn(false), mFbo(0), mFboTex(0), mDepth(0), mpApplied(0), mBlit(0), mUniGamma(-1), mCopy(0),
      mSamplerNearest(0), mSamplerLinear(0), mSamplerMip(0), mWhiteTex(0), mSurfaceTex(0), mSurfaceW(0), mSurfaceH(0),
      mImageTex(0), mImageW(0), mImageH(0), mDown(0), mBlur(0), mCompose(0), mUniDownTexel(-1), mUniBlurStep(-1),
      mUniComposeGamma(-1), mAdd(0), mUniAddBloom(-1), mBloomW(0), mBloomH(0), mBloomValid(false), mBatchCount(0), mBatchTex(0), mBatchState(0), mAppliedState(0),
      mStateValid(false), mOffsetX(0.5f - 1.0f / 2048.0f), mOffsetY(0.5f - 1.0f / 2048.0f), mSmoothMagnify(false),
      mDrawCalls(0), mUploads(0), mVertices(0), mAppliedBlend(-1), mBlendSwitches(0), mDrawKind(PortProfile::kDrawOther),
      mBatchKind(PortProfile::kDrawOther), mFlushReason(PortProfile::kFlushOther), mFrameNo(0)
{
    memset(&mAtlas, 0, sizeof(mAtlas));
    mAtlas.mCell = -1;
    mAtlas.mHudPlace = -1;
    mAtlas.mSpr = -1;
    mAtlas.mSprWaiting = -1;
    mSprAtlas = mAtlas;
    mSprBlocks.assign((size_t)kSprBlocks, SprBlock{-1, 0});
    mSprRegions.assign((size_t)kSprBlocks * kSprPerBlockMax, SprRegion{0, 0, 0});
    memset(mSprNoRoom, 0, sizeof(mSprNoRoom));
    for (s32 i = 0; i < kHudClasses; i++)
    {
        mHudCell[i] = -1;
        mHudNext[i] = 0;
    }
    mBatchShadows = false;
    memset(&mStats, 0, sizeof(mStats));
    memset(mForecast, 0, sizeof(mForecast));
    memset(mClip, 0, sizeof(mClip));
    memset(mScissor, 0, sizeof(mScissor));
    memset(&mFaithful, 0, sizeof(mFaithful));
    memset(&mGlow, 0, sizeof(mGlow));
    memset(&mShadow, 0, sizeof(mShadow));
    memset(mBloomFbo, 0, sizeof(mBloomFbo));
    memset(mBloomTex, 0, sizeof(mBloomTex));
    mGamma[0] = mGamma[1] = mGamma[2] = 1.0f;
}

VGLRenderer::~VGLRenderer()
{
    Shutdown();
}

bool VGLRenderer::Init(void* (*)(const char*), const char** ppError)
{
    static const char* const kSceneAttribs[] = {"aPos", "aCol", "aUV"};
    static const char* const kBlitAttribs[] = {"aPos", "aUV"};
    const auto Uniforms = [](SceneProgram* p)
    {
        p->mXform = glGetUniformLocation(p->mId, "uXform");
        p->mFlags = glGetUniformLocation(p->mId, "uFlags");
        p->mTexSize = glGetUniformLocation(p->mId, "uTexSize");
    };
    mFaithful.mId = Link(kSceneVS, kSceneFS, kSceneAttribs, 3, ppError);
    mBlit = mFaithful.mId ? Link(kBlitVS, kBlitFS, kBlitAttribs, 2, ppError) : 0;
    if (!mBlit)
    {
        Shutdown();
        return false;
    }
    Uniforms(&mFaithful);
    mUniGamma = glGetUniformLocation(mBlit, "uGamma");
    const char* pCopyError = "";
    mCopy = Link(kBlitVS, kCopyFS, kBlitAttribs, 2, &pCopyError);

    // The enhanced programs: without them, the original's look.
    const char* pError = "";
    mGlow.mId = Link(kSceneVS, kGlowFS, kSceneAttribs, 3, &pError);
    if (mGlow.mId)
    {
        Uniforms(&mGlow);
    }
    else
    {
        SDL_Log("vitaGL renderer: no bloom, %s", pError);
    }
    pError = "";
    mShadow.mId = Link(kSceneVS, kShadowFS, kSceneAttribs, 3, &pError);
    if (mShadow.mId)
    {
        Uniforms(&mShadow);
    }
    else
    {
        SDL_Log("vitaGL renderer: no soft shadows, %s", pError);
    }
    pError = "";
    mDown = mGlow.mId ? Link(kDownVS, kDownFS, kBlitAttribs, 2, &pError) : 0;
    mBlur = mDown ? Link(kBlurVS, kBlurFS, kBlitAttribs, 2, &pError) : 0;
    mCompose = mBlur ? Link(kBlitVS, kComposeFS, kBlitAttribs, 2, &pError) : 0;
    if (mCompose)
    {
        mUniDownTexel = glGetUniformLocation(mDown, "uTexel");
        mUniBlurStep = glGetUniformLocation(mBlur, "uStep");
        mUniComposeGamma = glGetUniformLocation(mCompose, "uGammaBloom");
        glUseProgram(mCompose);
        glUniform1i(glGetUniformLocation(mCompose, "uBloom"), 1);
        const char* pAddError = "";
        mAdd = Link(kBlitVS, kAddFS, kBlitAttribs, 2, &pAddError);
        if (mAdd)
        {
            mUniAddBloom = glGetUniformLocation(mAdd, "uGammaBloom");
            glUniform1i(glGetUniformLocation(mAdd, "uBloom"), 1);
        }
    }
    else
    {
        SDL_Log("vitaGL renderer: no bloom, %s", pError);
        const GLuint programs[3] = {mDown, mBlur, mCompose};
        for (GLuint program : programs)
        {
            if (program)
            {
                glDeleteProgram(program);
            }
        }
        mDown = mBlur = mCompose = 0;
    }

    glGenSamplers(1, &mSamplerNearest);
    glGenSamplers(1, &mSamplerLinear);
    glGenSamplers(1, &mSamplerMip);
    const GLuint samplers[3] = {mSamplerNearest, mSamplerLinear, mSamplerMip};
    const GLint minFilters[3] = {GL_NEAREST, GL_LINEAR, GL_LINEAR_MIPMAP_LINEAR};
    for (int i = 0; i < 3; i++)
    {
        glSamplerParameteri(samplers[i], GL_TEXTURE_MIN_FILTER, minFilters[i]);
        glSamplerParameteri(samplers[i], GL_TEXTURE_MAG_FILTER, i ? GL_LINEAR : GL_NEAREST);
        glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    const u32 white = 0xFFFFFFFFu;
    glGenTextures(1, &mWhiteTex);
    glBindTexture(GL_TEXTURE_2D, mWhiteTex);
    TextureParameters();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white);
    glGenTextures(1, &mSurfaceTex);
    glGenTextures(1, &mImageTex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    glGenFramebuffers(1, &mFbo);
    glGenTextures(1, &mFboTex);
    glGenRenderbuffers(1, &mDepth);
    if (mCompose)
    {
        glGenFramebuffers(3, mBloomFbo);
        glGenTextures(3, mBloomTex);
    }
    mReady = true;
    UpdateTargetSize();
    CreateTarget();
    Clear(0, 0, 0, 0, 0, 0, 0);
    SDL_Log("vitaGL renderer: target %dx%d for a %dx%d frame; bloom %s, soft shadows %s", mTargetW, mTargetH, mLogicalW,
            mLogicalH, mCompose ? "ready" : "none", mShadow.mId ? "ready" : "none");
    return true;
}

void VGLRenderer::Shutdown()
{
    mBatchCount = 0;
    if (mAtlas.mId)
    {
        glDeleteTextures(1, &mAtlas.mId);
    }
    if (mpAtlasData)
    {
        mStats.liveTextures--;
        mStats.liveBytes -= mAtlas.mBytes;
        mStats.slotTextures--;
        mStats.slotBytes -= mAtlas.mBytes;
    }
    // The cells stay taken by their textures: a new atlas has them written again as they are uploaded again.
    mAtlas.mId = 0;
    mpAtlasData = 0;
    if (mSprAtlas.mId)
    {
        glDeleteTextures(1, &mSprAtlas.mId);
    }
    if (mpSprData)
    {
        mStats.liveTextures--;
        mStats.liveBytes -= mSprAtlas.mBytes;
        mStats.slotTextures--;
        mStats.slotBytes -= mSprAtlas.mBytes;
    }
    mSprAtlas.mId = 0;
    mpSprData = 0;
    LoseSprites();
    if (!mFaithful.mId && !mBlit && !mReady)
    {
        return;
    }
    const GLuint textures[7] = {mFboTex, mWhiteTex, mSurfaceTex, mImageTex, mBloomTex[0], mBloomTex[1], mBloomTex[2]};
    for (GLuint t : textures)
    {
        if (t)
        {
            glDeleteTextures(1, &t);
        }
    }
    const GLuint framebuffers[4] = {mFbo, mBloomFbo[0], mBloomFbo[1], mBloomFbo[2]};
    for (GLuint f : framebuffers)
    {
        if (f)
        {
            glDeleteFramebuffers(1, &f);
        }
    }
    if (mDepth)
    {
        glDeleteRenderbuffers(1, &mDepth);
    }
    if (mSamplerNearest)
    {
        glDeleteSamplers(1, &mSamplerNearest);
        glDeleteSamplers(1, &mSamplerLinear);
        glDeleteSamplers(1, &mSamplerMip);
    }
    const GLuint programs[9] = {mFaithful.mId, mGlow.mId, mShadow.mId, mBlit, mCopy, mDown, mBlur, mCompose, mAdd};
    for (GLuint program : programs)
    {
        if (program)
        {
            glDeleteProgram(program);
        }
    }
    memset(&mFaithful, 0, sizeof(mFaithful));
    memset(&mGlow, 0, sizeof(mGlow));
    memset(&mShadow, 0, sizeof(mShadow));
    mpApplied = 0;
    mFbo = mFboTex = mDepth = mWhiteTex = mSurfaceTex = mImageTex = mBlit = mCopy = mDown = mBlur = mCompose = mAdd = 0;
    memset(mBloomFbo, 0, sizeof(mBloomFbo));
    memset(mBloomTex, 0, sizeof(mBloomTex));
    mSamplerNearest = mSamplerLinear = mSamplerMip = 0;
    mSurfaceW = mSurfaceH = mImageW = mImageH = 0;
    mBloomW = mBloomH = 0;
    mBloomValid = false;
    mReady = false;
}

void VGLRenderer::SetOptions(const RenderOptions& asked)
{
    // Trilinear for anisotropic (vitaGL has no anisotropic filtering), bilinear for sharp bilinear; none of MSAA or per
    // pixel lighting.
    RenderOptions options = asked;
    options.mMsaa = 0;
    options.mTextureFilter = options.mTextureFilter == 4 ? 0 : options.mTextureFilter;
    options.mPerPixelLighting = false;
    if (mReady && !mCompose)
    {
        options.mBloom = 0.0f;
    }
    if (mReady && !mShadow.mId)
    {
        options.mSoftShadows = false;
    }
    Flush();
    mOptions = options;
    // The cells' levels are written with trilinear filtering on (gbh_api uploads every texture again when it changes).
    mAtlas.mLevels = mOptions.Mipmaps() ? kAtlasLevels : 1;
    mSprAtlas.mLevels = mAtlas.mLevels;
    mBloomValid = false;
    mStateValid = false;
}

void VGLRenderer::SetLogicalSize(s32 width, s32 height)
{
    if (width <= 0 || height <= 0)
    {
        return;
    }
    Flush();
    mLogicalW = width;
    mLogicalH = height;
    mStateValid = false;
    UpdateTargetSize();
}

// As GLRenderer's: the logical frame fitted into the screen, keeping its shape, never smaller than logical.
void VGLRenderer::UpdateTargetSize()
{
    s32 x, y, w, h;
    Letterbox(mLogicalW, mLogicalH, mDrawableW, mDrawableH, &x, &y, &w, &h);
    if (w < mLogicalW || h < mLogicalH)
    {
        w = mLogicalW;
        h = mLogicalH;
    }
    const bool changed = w != mTargetW || h != mTargetH;
    mTargetW = w;
    mTargetH = h;
    if (mReady && changed)
    {
        CreateTarget();
        Clear(0, 0, 0, 0, 0, 0, 0);
    }
}

// The scene's colour, RGBA8 (its alpha the bloom's mask), with a depth buffer the scissor works with (as Vita ports draw
// into their targets).
void VGLRenderer::CreateTarget()
{
    glBindTexture(GL_TEXTURE_2D, mFboTex);
    TextureParameters();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, mTargetW, mTargetH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glBindRenderbuffer(GL_RENDERBUFFER, mDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, mTargetW, mTargetH);
    glBindFramebuffer(GL_FRAMEBUFFER, mFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mFboTex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, mDepth);
    CreateBloomTargets();
    mStateValid = false;
}

// A quarter of the scene's size a side, three times: the downsample, the horizontal blur, the vertical one. Each its own
// target, drawn once a frame: vitaGL gives a framebuffer one scene a frame, and a second one waits for the GPU to finish
// the first (the bloom's whole cost was that wait).
void VGLRenderer::CreateBloomTargets()
{
    mBloomValid = false;
    if (!mCompose)
    {
        return;
    }
    mBloomW = (mTargetW + 3) / 4;
    mBloomH = (mTargetH + 3) / 4;
    for (int i = 0; i < 3; i++)
    {
        glBindTexture(GL_TEXTURE_2D, mBloomTex[i]);
        TextureParameters();
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, mBloomW, mBloomH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glBindFramebuffer(GL_FRAMEBUFFER, mBloomFbo[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mBloomTex[i], 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, mFbo);
}

void VGLRenderer::BindTarget()
{
    glBindFramebuffer(GL_FRAMEBUFFER, mFbo);
    glViewport(0, 0, mTargetW, mTargetH);
}

// vitaGL draws the scissor rectangle into the target each time it changes: set only when it does.
void VGLRenderer::Scissor(bool on, GLint x, GLint y, GLsizei w, GLsizei h)
{
    if (!on)
    {
        if (mScissorOn)
        {
            glDisable(GL_SCISSOR_TEST);
            mScissorOn = false;
        }
        return;
    }
    if (!mScissorOn)
    {
        glEnable(GL_SCISSOR_TEST);
        mScissorOn = true;
    }
    if (mScissor[0] != x || mScissor[1] != y || mScissor[2] != w || mScissor[3] != h)
    {
        glScissor(x, y, w, h);
        mScissor[0] = x;
        mScissor[1] = y;
        mScissor[2] = w;
        mScissor[3] = h;
    }
}

void VGLRenderer::Clear(u8 r, u8 g, u8 b, s32 left, s32 top, s32 right, s32 bottom)
{
    if (!mReady)
    {
        return;
    }
    Flush();
    GLTime time;
    BindTarget();
    const bool full = (left == 0 && top == 0 && right == 0 && bottom == 0) ||
                      (left <= 0 && top <= 0 && right >= mLogicalW && bottom >= mLogicalH);
    const f32 sx = (f32)mTargetW / mLogicalW;
    const f32 sy = (f32)mTargetH / mLogicalH;
    Scissor(!full, (GLint)(left * sx), (GLint)(top * sy), (GLsizei)((right - left) * sx), (GLsizei)((bottom - top) * sy));
    // No bloom where nothing is drawn.
    glClearColor(r / 255.0f, g / 255.0f, b / 255.0f, mOptions.mBloom > 0.0f ? 0.0f : 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ApplyClip();
    mStateValid = false;
}

RTexture* VGLRenderer::CreateTexture()
{
    RTexture* pTex = new RTexture;
    pTex->mId = 0;
    pTex->mWidth = 0;
    pTex->mHeight = 0;
    pTex->mLevels = 1;
    pTex->mFrameUsed = 0;
    pTex->mBytes = 0;
    pTex->mSlot = false;
    pTex->mCell = -1;
    pTex->mAtlasU = pTex->mAtlasV = 0.0f;
    pTex->mHud = false;
    pTex->mHudPlace = -1;
    pTex->mHudClass = 0;
    pTex->mHudU = pTex->mHudV = pTex->mHudScale = 0.0f;
    pTex->mHudHash = 0;
    pTex->mHudAtlas = 0;
    pTex->mKnown = false;
    pTex->mSprite = false;
    pTex->mSpr = -1;
    pTex->mSprClass = 0;
    pTex->mSprX = pTex->mSprY = 0;
    pTex->mSprU = pTex->mSprV = pTex->mSprScale = 0.0f;
    pTex->mSprHash = 0;
    pTex->mSprMips = false;
    pTex->mSprLost = false;
    pTex->mSprOwn = false;
    pTex->mSprWaiting = -1;
    return pTex;
}

// With trilinear filtering, mip levels made by vitaGL (glGenerateMipmap) for the textures of whole powers of two.
void VGLRenderer::UploadTexture(RTexture* pTex, s32 width, s32 height, const u32* pRgba, RMipmaps mipmaps)
{
    if (!mReady || !pTex || width <= 0 || height <= 0)
    {
        return;
    }
    // The game's tiles in the atlas while it has room.
    if (width == kTileTexels && height == kTileTexels && mipmaps != RMIP_NONE && !pTex->mSprite &&
        (pTex->mCell >= 0 || (!pTex->mId && mDrawKind == PortProfile::kDrawTile)) && UploadToAtlas(pTex, pRgba, mipmaps))
    {
        return;
    }
    if (pTex->mCell >= 0)
    {
        // Not a tile's size any more: a texture of its own.
        mFreedCells.push_back({pTex->mCell, mFrameNo});
        pTex->mCell = -1;
        mStats.atlasTiles--;
    }
    pTex->mSprLost = false;
    // What it is, from its first upload: HUD COPIES' HUD sprites are those the HUD uploads first, the SPRITE ATLAS's game
    // sprites the game's textures first uploaded while sprites or their soft shadows draw.
    if (!pTex->mKnown)
    {
        pTex->mKnown = true;
        pTex->mHud = mDrawKind == PortProfile::kDrawHud;
        pTex->mSprite = mGameTexture && (mDrawKind == PortProfile::kDrawQuad || mDrawKind == PortProfile::kDrawShadow);
    }
    const bool powers = !(width & (width - 1)) && !(height & (height - 1));
    const bool mips = mipmaps != RMIP_NONE && mOptions.Mipmaps() && powers && width > 1 && height > 1;
    const u32* pData = pRgba;
    {
        GLTime time(kGlUpload);
        if (mips && mipmaps == RMIP_ALPHA)
        {
            Dilate(pRgba, width, height, mDilated);
            pData = &mDilated[0];
        }
        bool same = false;
        if ((pTex->mSprite && UploadSprite(pTex, width, height, pData, mips, mipmaps, &same)) || same)
        {
            return;
        }
    }
    if (pTex == mBatchTex)
    {
        mFlushReason = PortProfile::kFlushUpload;
        Flush();
    }
    GLTime time(kGlUpload);
    if (!pTex->mId)
    {
        mStats.liveTextures++;
        glGenTextures(1, &pTex->mId);
        glBindTexture(GL_TEXTURE_2D, pTex->mId);
        TextureParameters();
        pTex->mWidth = pTex->mHeight = 0; // a copy's size, as a tile's or a sprite's: no texels of its own yet
    }
    mUploads++;
    UploadImage(pTex->mId, &pTex->mWidth, &pTex->mHeight, width, height, pData);
    s32 levels = 1;
    if (mips)
    {
        glGenerateMipmap(GL_TEXTURE_2D);
        for (s32 size = width < height ? width : height; size > 1; size >>= 1)
        {
            levels++;
        }
    }
    pTex->mLevels = levels;
    const u32 bytes = (u32)width * height * 4 * (levels > 1 ? 4 : 3) / 3;
    mStats.liveBytes = mStats.liveBytes + bytes - pTex->mBytes;
    if (pTex->mSlot)
    {
        mStats.slotTextures--;
        mStats.slotBytes -= pTex->mBytes;
    }
    pTex->mBytes = bytes;
    pTex->mSlot = mipmaps != RMIP_NONE && powers && width <= 256 && height <= 256;
    if (pTex->mSlot)
    {
        mStats.slotTextures++;
        mStats.slotBytes += bytes;
    }
    if (pTex->mHud)
    {
        UpdateHudCopy(pTex, width, height, pData, mipmaps);
    }
    mStateValid = false;
}

void VGLRenderer::UploadImage(GLuint tex, s32* pW, s32* pH, s32 width, s32 height, const void* pRgba)
{
    glBindTexture(GL_TEXTURE_2D, tex);
    if (*pW != width || *pH != height)
    {
        if (!*pW)
        {
            TextureParameters();
        }
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pRgba);
        *pW = width;
        *pH = height;
    }
    else
    {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pRgba);
    }
}

bool VGLRenderer::AtlasReady()
{
    if (mAtlas.mId || mpAtlasData)
    {
        return mpAtlasData != 0;
    }
    GLTime time(kGlUpload);
    glGenTextures(1, &mAtlas.mId);
    glBindTexture(GL_TEXTURE_2D, mAtlas.mId);
    TextureParameters();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kAtlasSize, kAtlasSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    // The levels made from the empty texture, by the GPU's transfers below 2048: done before the cells are written.
    glGenerateMipmap(GL_TEXTURE_2D);
    sceGxmTransferFinish();
    mpAtlasData = static_cast<u8*>(vglGetTexDataPointer(GL_TEXTURE_2D));
    mStateValid = false;
    mAtlasNo++;
    if (!mpAtlasData)
    {
        SDL_Log("vitaGL renderer: no tile atlas, its texture has no memory");
        return false;
    }
    mAtlas.mWidth = mAtlas.mHeight = kAtlasSize;
    mAtlas.mLevels = mOptions.Mipmaps() ? kAtlasLevels : 1;
    mAtlas.mBytes = (u32)kAtlasSize * kAtlasSize * 4 * 4 / 3;
    mAtlas.mSlot = true; // the forecasts' one texture of the game's
    mStats.liveTextures++;
    mStats.liveBytes += mAtlas.mBytes;
    mStats.slotTextures++;
    mStats.slotBytes += mAtlas.mBytes;
    mStats.atlasCapacity = kAtlasCells;
    SDL_Log("vitaGL renderer: tile atlas %dx%d, %d tiles", kAtlasSize, kAtlasSize, kAtlasCells);
    return true;
}

s32 VGLRenderer::TakeCell()
{
    if (mNextCell < kAtlasCells)
    {
        return mNextCell++;
    }
    if (!mFreedCells.empty() && mFrameNo - mFreedCells.front().mFrame > kCellReuseScenes)
    {
        const s32 cell = mFreedCells.front().mCell;
        mFreedCells.erase(mFreedCells.begin());
        return cell;
    }
    return -1;
}

bool VGLRenderer::UploadToAtlas(RTexture* pTex, const u32* pRgba, RMipmaps mipmaps)
{
    if (!AtlasReady())
    {
        return false;
    }
    if (pTex->mCell < 0)
    {
        const s32 cell = TakeCell();
        if (cell < 0)
        {
            return false;
        }
        pTex->mCell = cell;
        pTex->mAtlasU = (f32)((cell % kCellsAcross) * kCellSize + kCellGutter) / kAtlasSize;
        pTex->mAtlasV = (f32)((cell / kCellsAcross) * kCellSize + kCellGutter) / kAtlasSize;
        pTex->mWidth = pTex->mHeight = kTileTexels;
        mStats.atlasTiles++;
    }
    // No flush first: the GPU shades a scene's fragments after its last draw, so the draws queued before read what is
    // written now all the same. A cell takes another tile only once freed for kCellReuseScenes, and a tile uploaded
    // again (another colour depth, mip levels) is the same tile.
    GLTime time(kGlUpload);
    mUploads++;
    const bool mips = mOptions.Mipmaps();
    const u32* pData = pRgba;
    if (mips && mipmaps == RMIP_ALPHA)
    {
        Dilate(pRgba, kTileTexels, kTileTexels, mDilated);
        pData = &mDilated[0];
    }
    WriteCell(pTex->mCell, pData, mips);
    pTex->mLevels = mips ? kAtlasLevels : 1;
    return true;
}

// The tile with its edge texels repeated kCellGutter times around it, and with mips its levels averaged 2x2 down to a texel,
// each at its place in its level (vitaGL's layout: the levels one after another, each row at least 8 texels).
void VGLRenderer::WriteCell(s32 cell, const u32* pTile, bool mips)
{
    std::vector<u32>& level = mCellLevels[0];
    std::vector<u32>& next = mCellLevels[1];
    level.resize((size_t)kCellSize * kCellSize);
    for (s32 y = 0; y < kCellSize; y++)
    {
        const s32 sy = std::min(std::max(y - kCellGutter, 0), kTileTexels - 1);
        const u32* pRow = pTile + (size_t)sy * kTileTexels;
        u32* pOut = &level[(size_t)y * kCellSize];
        for (s32 x = 0; x < kCellGutter; x++)
        {
            pOut[x] = pRow[0];
            pOut[kCellSize - 1 - x] = pRow[kTileTexels - 1];
        }
        memcpy(pOut + kCellGutter, pRow, kTileTexels * 4);
    }
    const s32 cellX = (cell % kCellsAcross) * kCellSize;
    const s32 cellY = (cell / kCellsAcross) * kCellSize;
    u8* pLevel = mpAtlasData;
    s32 n = kCellSize;
    for (s32 l = 0; l < kAtlasLevels && n > 0; l++)
    {
        const s32 size = kAtlasSize >> l;
        const s32 stride = std::max(size, 8);
        const s32 x0 = cellX >> l, y0 = cellY >> l;
        const s32 w = std::min(n, size - x0), h = std::min(n, size - y0);
        for (s32 y = 0; y < h; y++)
        {
            memcpy(pLevel + ((size_t)(y0 + y) * stride + x0) * 4, &level[(size_t)y * n], (size_t)w * 4);
        }
        if (!mips)
        {
            break;
        }
        pLevel += (size_t)stride * size * 4;
        const s32 half = n / 2;
        next.resize((size_t)half * half);
        for (s32 y = 0; y < half; y++)
        {
            const u32* pA = &level[(size_t)(2 * y) * n];
            const u32* pB = pA + n;
            for (s32 x = 0; x < half; x++)
            {
                const u32 c[4] = {pA[2 * x], pA[2 * x + 1], pB[2 * x], pB[2 * x + 1]};
                u32 out = 0;
                for (s32 k = 0; k < 32; k += 8)
                {
                    const u32 sum = ((c[0] >> k) & 0xFF) + ((c[1] >> k) & 0xFF) + ((c[2] >> k) & 0xFF) + ((c[3] >> k) & 0xFF);
                    out |= ((sum + 2) >> 2) << k;
                }
                next[(size_t)y * half + x] = out;
            }
        }
        level.swap(next);
        n = half;
    }
    // The texels written before a draw that reads them is queued.
    __sync_synchronize();
}

// A HUD sprite's copy after an upload (UploadTexture), from the texels of its texture's level 0: kept where they are the
// same (another colour depth's upload, the options'), else at a new place. None for a sprite of another size or shape,
// or with the atlas full: its draws are its texture's.
void VGLRenderer::UpdateHudCopy(RTexture* pTex, s32 width, s32 height, const u32* pData, RMipmaps mipmaps)
{
    s32 cls = -1;
    for (s32 c = 0; c < kHudClasses; c++)
    {
        cls = width == HudSize(c) ? c : cls;
    }
    if (cls < 0 || height != width || mipmaps == RMIP_NONE)
    {
        FreeHudCopy(pTex);
        return;
    }
    const uint64_t hash = HudHash(pData, width * height);
    if (pTex->mHudPlace >= 0 && pTex->mHudClass == cls && pTex->mHudHash == hash)
    {
        if (pTex->mHudAtlas == mAtlasNo && mpAtlasData)
        {
            return;
        }
        // A new atlas since (Shutdown): written again at its place
        if (AtlasReady())
        {
            WriteHudCopy(pTex->mHudPlace, cls, pData);
            pTex->mHudAtlas = mAtlasNo;
            return;
        }
        FreeHudCopy(pTex);
        return;
    }
    // The draws batched before and the frames in flight read the old place still.
    FreeHudCopy(pTex);
    if (!AtlasReady())
    {
        return;
    }
    const s32 place = TakeHudPlace(cls);
    if (place < 0)
    {
        return;
    }
    WriteHudCopy(place, cls, pData);
    const s32 cell = place >> kHudPlaceBits, index = place & ((1 << kHudPlaceBits) - 1);
    const s32 step = HudSize(cls) + 2, perRow = HudPerRow(cls);
    pTex->mHudPlace = place;
    pTex->mHudClass = cls;
    pTex->mHudU = (f32)((cell % kCellsAcross) * kCellSize + (index % perRow) * step + 1) / kAtlasSize;
    pTex->mHudV = (f32)((cell / kCellsAcross) * kCellSize + (index / perRow) * step + 1) / kAtlasSize;
    pTex->mHudScale = (f32)HudSize(cls) / kAtlasSize;
    pTex->mHudHash = hash;
    pTex->mHudAtlas = mAtlasNo;
    mStats.hudSprites++;
}

// The sprite's texels at its place in the atlas's level 0 with its edge texels once around them, as WriteCell writes a
// tile's.
void VGLRenderer::WriteHudCopy(s32 place, s32 cls, const u32* pData)
{
    const s32 size = HudSize(cls), step = size + 2, perRow = HudPerRow(cls);
    const s32 cell = place >> kHudPlaceBits, index = place & ((1 << kHudPlaceBits) - 1);
    const s32 x0 = (cell % kCellsAcross) * kCellSize + (index % perRow) * step;
    const s32 y0 = (cell / kCellsAcross) * kCellSize + (index / perRow) * step;
    for (s32 y = 0; y < step; y++)
    {
        const s32 sy = std::min(std::max(y - 1, 0), size - 1);
        const u32* pRow = pData + (size_t)sy * size;
        u8* pOut = mpAtlasData + ((size_t)(y0 + y) * kAtlasSize + x0) * 4;
        memcpy(pOut, &pRow[0], 4);
        memcpy(pOut + 4, pRow, (size_t)size * 4);
        memcpy(pOut + (size_t)(size + 1) * 4, &pRow[size - 1], 4);
    }
    // The texels written before a draw that reads them is queued.
    __sync_synchronize();
}

// A place of the class: one freed long enough ago, else the next of its cell, a new cell taken for it when full (up to
// kHudCellsMax). -1 for none.
s32 VGLRenderer::TakeHudPlace(s32 cls)
{
    std::vector<FreedCell>& freed = mHudFreed[cls];
    if (!freed.empty() && mFrameNo - freed.front().mFrame > kCellReuseScenes)
    {
        const s32 place = freed.front().mCell;
        freed.erase(freed.begin());
        return place;
    }
    if (mHudCell[cls] < 0 || mHudNext[cls] >= HudPerRow(cls) * HudPerRow(cls))
    {
        if (mStats.hudCells >= (unsigned long long)kHudCellsMax)
        {
            return -1;
        }
        const s32 cell = TakeCell();
        if (cell < 0)
        {
            return -1;
        }
        mHudCell[cls] = cell;
        mHudNext[cls] = 0;
        mStats.hudCells++;
    }
    return mHudCell[cls] << kHudPlaceBits | mHudNext[cls]++;
}

void VGLRenderer::FreeHudCopy(RTexture* pTex)
{
    if (pTex->mHudPlace < 0)
    {
        return;
    }
    mHudFreed[pTex->mHudClass].push_back({pTex->mHudPlace, mFrameNo});
    pTex->mHudPlace = -1;
    mStats.hudSprites--;
}

// The sprite atlas, created at its first sprite with all its mip levels, as the tile atlas.
bool VGLRenderer::SpriteAtlasReady()
{
    if (mSprAtlas.mId || mpSprData)
    {
        return mpSprData != 0;
    }
    GLTime time(kGlUpload);
    glGenTextures(1, &mSprAtlas.mId);
    glBindTexture(GL_TEXTURE_2D, mSprAtlas.mId);
    TextureParameters();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kAtlasSize, kAtlasSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenerateMipmap(GL_TEXTURE_2D);
    sceGxmTransferFinish();
    mpSprData = static_cast<u8*>(vglGetTexDataPointer(GL_TEXTURE_2D));
    mStateValid = false;
    if (!mpSprData)
    {
        SDL_Log("vitaGL renderer: no sprite atlas, its texture has no memory");
        return false;
    }
    // Below level 3 a region writes only the texels wholly its own: the others transparent
    memset(mpSprData + AtlasLevelOffset(4), 0, AtlasLevelOffset(kAtlasLevels) - AtlasLevelOffset(4));
    mSprAtlas.mWidth = mSprAtlas.mHeight = kAtlasSize;
    mSprAtlas.mLevels = mOptions.Mipmaps() ? kAtlasLevels : 1;
    mSprAtlas.mBytes = (u32)kAtlasSize * kAtlasSize * 4 * 4 / 3;
    mSprAtlas.mSlot = true; // the forecasts' one texture of the game's
    mStats.liveTextures++;
    mStats.liveBytes += mSprAtlas.mBytes;
    mStats.slotTextures++;
    mStats.slotBytes += mSprAtlas.mBytes;
    mStats.sprBlocksMax = kSprBlocks;
    SDL_Log("vitaGL renderer: sprite atlas %dx%d, %d blocks of %d texels", kAtlasSize, kAtlasSize, kSprBlocks, kSprBlock);
    return true;
}

// A game sprite's texels (level 0 as its texture's own would have them) into its copy: kept where they are the same,
// else written at a new region, the old one taken again only after kCellReuseScenes (the draws batched before and the
// frames in flight read it still). No flush: as for the tiles, the draws queued before read what they read. False: a
// texture of its own (not a size the atlas holds, drawn past its edges, no room).
bool VGLRenderer::UploadSprite(RTexture* pTex, s32 width, s32 height, const u32* pData, bool mips, RMipmaps mipmaps, bool* pSame)
{
    *pSame = false;
    s32 cls = -1;
    for (s32 c = 0; c < kSprClasses; c++)
    {
        cls = width == SprSlot(c) ? c : cls;
    }
    if (cls < 0 || height != width || mipmaps == RMIP_NONE || pTex->mSprOwn || !SpriteAtlasReady())
    {
        FreeSpriteRegion(pTex);
        RemoveWaiting(pTex);
        return false;
    }
    const uint64_t hash = HudHash(pData, width * height);
    if (pTex->mSpr >= 0 && pTex->mSprClass == cls && pTex->mSprHash == hash)
    {
        // The same texels (the options', another colour depth's that changed nothing): its mip levels written if they
        // were not, its level 0 the same
        if (mips && !pTex->mSprMips)
        {
            WriteSprite(pTex->mSpr, cls, pData, true);
            pTex->mSprMips = true;
        }
        pTex->mLevels = mips ? kAtlasLevels : 1;
        return true;
    }
    FreeSpriteRegion(pTex);
    pTex->mSprClass = cls;
    const s32 region = TakeSpriteRegion(cls);
    if (region < 0)
    {
        // Waiting (RetryWaiting found room, taken since): its texture of its own holds these texels already
        *pSame = pTex->mId && pTex->mSprWaiting >= 0 && pTex->mSprHash == hash && pTex->mSprMips == mips && pTex->mWidth == width &&
                 pTex->mHeight == height;
        pTex->mSprHash = hash;
        pTex->mSprMips = mips;
        AddWaiting(pTex);
        return false;
    }
    mUploads++;
    WriteSprite(region, cls, pData, mips);
    SprRegion& r = mSprRegions[(size_t)region];
    r.mpOwner = pTex;
    r.mUsed = mFrameNo; // drawn now: not the next upload's to take
    mSprBlocks[(size_t)(region / kSprPerBlockMax)].mOwned++;
    s32 x, y;
    SprRegionAt(region, cls, &x, &y);
    pTex->mSpr = region;
    pTex->mSprX = x + SprGutter(cls);
    pTex->mSprY = y + SprGutter(cls);
    pTex->mSprU = (f32)pTex->mSprX / kAtlasSize;
    pTex->mSprV = (f32)pTex->mSprY / kAtlasSize;
    pTex->mSprScale = (f32)width / kAtlasSize;
    pTex->mSprHash = hash;
    pTex->mSprMips = mips;
    pTex->mLevels = mips ? kAtlasLevels : 1;
    mStats.sprSprites++;
    mStats.sprWrites++;
    // A texture of its own it waited with goes
    RemoveWaiting(pTex);
    DropOwnTexture(pTex);
    return true;
}

// A region for a sprite of the class: one of its blocks' freed kCellReuseScenes ago; else a block never taken; else the
// one of its blocks' drawn longest ago, if not drawn for kSprEvictAge; else a block of another size none of whose copies
// were drawn for as long (the fewest copies lost first); else -1.
s32 VGLRenderer::TakeSpriteRegion(s32 cls)
{
    const s32 per = SprPerBlock(cls);
    s32 oldest = -1;
    u32 oldestAge = kSprEvictAge;
    for (s32 b = 0; b < kSprBlocks; b++)
    {
        if (mSprBlocks[(size_t)b].mClass != cls)
        {
            continue;
        }
        for (s32 i = 0; i < per; i++)
        {
            const s32 region = b * kSprPerBlockMax + i;
            const SprRegion& r = mSprRegions[(size_t)region];
            if (!r.mpOwner)
            {
                if (mFrameNo - r.mFreed > kCellReuseScenes)
                {
                    return region;
                }
            }
            else if (mFrameNo - r.mUsed > oldestAge)
            {
                oldest = region;
                oldestAge = mFrameNo - r.mUsed;
            }
        }
    }
    for (s32 b = 0; b < kSprBlocks; b++)
    {
        if (mSprBlocks[(size_t)b].mClass < 0)
        {
            GiveBlock(b, cls);
            return b * kSprPerBlockMax;
        }
    }
    if (oldest >= 0)
    {
        EvictSprite(oldest);
        return oldest;
    }
    if ((s32)(mFrameNo - mSprNoRoom[cls]) < 0)
    {
        return -1;
    }
    s32 best = -1;
    for (s32 b = 0; b < kSprBlocks; b++)
    {
        if (mSprBlocks[(size_t)b].mClass != cls && BlockIdle(b) &&
            (best < 0 || mSprBlocks[(size_t)b].mOwned < mSprBlocks[(size_t)best].mOwned))
        {
            best = b;
        }
    }
    if (best < 0)
    {
        mSprNoRoom[cls] = mFrameNo + kCellReuseScenes;
        return -1;
    }
    for (s32 i = 0; i < kSprPerBlockMax; i++)
    {
        EvictSprite(best * kSprPerBlockMax + i);
    }
    GiveBlock(best, cls);
    mStats.sprReclaimed++;
    return best * kSprPerBlockMax;
}

// Whether a block's texels are no frame's: its copies not drawn for kSprEvictAge, its free regions freed
// kCellReuseScenes ago
bool VGLRenderer::BlockIdle(s32 block) const
{
    const SprBlock& b = mSprBlocks[(size_t)block];
    if (b.mClass < 0)
    {
        return true;
    }
    const s32 per = SprPerBlock(b.mClass);
    for (s32 i = 0; i < per; i++)
    {
        const SprRegion& r = mSprRegions[(size_t)(block * kSprPerBlockMax + i)];
        if (r.mpOwner ? mFrameNo - r.mUsed <= kSprEvictAge : mFrameNo - r.mFreed <= kCellReuseScenes)
        {
            return false;
        }
    }
    return true;
}

// The regions a waiting sprite of the class could take now (TakeSpriteRegion's but for other sizes' blocks), up to most
s32 VGLRenderer::SpriteRoom(s32 cls, s32 most)
{
    const s32 per = SprPerBlock(cls);
    s32 room = 0;
    for (s32 b = 0; b < kSprBlocks && room < most; b++)
    {
        const s32 blockClass = mSprBlocks[(size_t)b].mClass;
        if (blockClass < 0)
        {
            room += per;
            continue;
        }
        if (blockClass != cls)
        {
            continue;
        }
        for (s32 i = 0; i < per; i++)
        {
            const SprRegion& r = mSprRegions[(size_t)(b * kSprPerBlockMax + i)];
            room += r.mpOwner ? mFrameNo - r.mUsed > kSprEvictAge : mFrameNo - r.mFreed > kCellReuseScenes;
        }
    }
    return room < most ? room : most;
}

// A block to the class, all its regions free at once (it is no frame's: never taken, or BlockIdle); its texels below
// level 3 cleared, its new regions writing only those wholly their own there.
void VGLRenderer::GiveBlock(s32 block, s32 cls)
{
    SprBlock& b = mSprBlocks[(size_t)block];
    if (b.mClass >= 0)
    {
        mStats.sprBlocksBySize[b.mClass]--;
    }
    else
    {
        mStats.sprBlocks++;
    }
    mStats.sprBlocksBySize[cls]++;
    b.mClass = cls;
    b.mOwned = 0;
    for (s32 i = 0; i < kSprPerBlockMax; i++)
    {
        SprRegion& r = mSprRegions[(size_t)(block * kSprPerBlockMax + i)];
        r.mpOwner = 0;
        r.mUsed = 0;
        r.mFreed = mFrameNo - kCellReuseScenes - 1;
    }
    const s32 bx = (block % kSprBlocksAcross) * kSprBlock, by = (block / kSprBlocksAcross) * kSprBlock;
    for (s32 l = 4; l < kAtlasLevels; l++)
    {
        const s32 step = 1 << l, stride = std::max(kAtlasSize >> l, 8);
        const s32 x0 = (bx + step - 1) / step, x1 = (bx + kSprBlock) / step;
        const s32 y0 = (by + step - 1) / step, y1 = (by + kSprBlock) / step;
        for (s32 y = y0; y < y1; y++)
        {
            memset(mpSprData + AtlasLevelOffset(l) + ((size_t)y * stride + x0) * 4, 0, (size_t)(x1 > x0 ? x1 - x0 : 0) * 4);
        }
    }
}

// The sprite with its edge texels repeated around it to fill its region, and with mips its levels averaged 2x2 at its
// place down to level 3; below, the texels of each level wholly inside the region, each the average of its level 3 ones.
void VGLRenderer::WriteSprite(s32 region, s32 cls, const u32* pData, bool mips)
{
    const s32 slot = SprSlot(cls), size = SprRegionSize(cls), gutter = SprGutter(cls);
    s32 x0, y0;
    SprRegionAt(region, cls, &x0, &y0);
    std::vector<u32>& level = mSprLevels[0];
    std::vector<u32>& next = mSprLevels[1];
    level.resize((size_t)size * size);
    for (s32 y = 0; y < size; y++)
    {
        const s32 sy = std::min(std::max(y - gutter, 0), slot - 1);
        const u32* pRow = pData + (size_t)sy * slot;
        u32* pOut = &level[(size_t)y * size];
        for (s32 x = 0; x < gutter; x++)
        {
            pOut[x] = pRow[0];
            pOut[size - 1 - x] = pRow[slot - 1];
        }
        memcpy(pOut + gutter, pRow, (size_t)slot * 4);
    }
    s32 n = size;
    const s32 last = mips ? 3 : 0;
    for (s32 l = 0; l <= last; l++)
    {
        const s32 stride = std::max(kAtlasSize >> l, 8);
        u8* pLevel = mpSprData + AtlasLevelOffset(l);
        for (s32 y = 0; y < n; y++)
        {
            memcpy(pLevel + ((size_t)((y0 >> l) + y) * stride + (x0 >> l)) * 4, &level[(size_t)y * n], (size_t)n * 4);
        }
        if (l == last)
        {
            break;
        }
        const s32 half = n / 2;
        next.resize((size_t)half * half);
        for (s32 y = 0; y < half; y++)
        {
            const u32* pA = &level[(size_t)(2 * y) * n];
            const u32* pB = pA + n;
            for (s32 x = 0; x < half; x++)
            {
                const u32 c[4] = {pA[2 * x], pA[2 * x + 1], pB[2 * x], pB[2 * x + 1]};
                u32 out = 0;
                for (s32 k = 0; k < 32; k += 8)
                {
                    const u32 sum = ((c[0] >> k) & 0xFF) + ((c[1] >> k) & 0xFF) + ((c[2] >> k) & 0xFF) + ((c[3] >> k) & 0xFF);
                    out |= ((sum + 2) >> 2) << k;
                }
                next[(size_t)y * half + x] = out;
            }
        }
        level.swap(next);
        n = half;
    }
    if (mips)
    {
        // level holds level 3: n texels a side from x0 / 8, y0 / 8
        const s32 x3 = x0 >> 3, y3 = y0 >> 3;
        for (s32 l = 4; l < kAtlasLevels; l++)
        {
            const s32 b = 1 << (l - 3);
            const s32 tx0 = (x3 + b - 1) / b, tx1 = (x3 + n) / b;
            const s32 ty0 = (y3 + b - 1) / b, ty1 = (y3 + n) / b;
            if (tx1 <= tx0 || ty1 <= ty0)
            {
                break;
            }
            const s32 stride = std::max(kAtlasSize >> l, 8);
            u8* pLevel = mpSprData + AtlasLevelOffset(l);
            for (s32 ty = ty0; ty < ty1; ty++)
            {
                for (s32 tx = tx0; tx < tx1; tx++)
                {
                    const u32 c = BoxAverage(&level[(size_t)(ty * b - y3) * n + (tx * b - x3)], n, b);
                    memcpy(pLevel + ((size_t)ty * stride + tx) * 4, &c, 4);
                }
            }
        }
    }
    // The texels written before a draw that reads them is queued.
    __sync_synchronize();
}

void VGLRenderer::FreeSpriteRegion(RTexture* pTex)
{
    if (pTex->mSpr < 0)
    {
        return;
    }
    SprRegion& r = mSprRegions[(size_t)pTex->mSpr];
    r.mpOwner = 0;
    r.mFreed = mFrameNo;
    mSprBlocks[(size_t)(pTex->mSpr / kSprPerBlockMax)].mOwned--;
    pTex->mSpr = -1;
    mStats.sprSprites--;
}

// A copy not drawn for kSprEvictAge gives way: its region free at once, its sprite lost (gbh_api uploads it again when it
// is drawn again, TextureLost).
void VGLRenderer::EvictSprite(s32 region)
{
    SprRegion& r = mSprRegions[(size_t)region];
    RTexture* pOwner = r.mpOwner;
    if (!pOwner)
    {
        return;
    }
    pOwner->mSpr = -1;
    pOwner->mSprLost = true;
    r.mpOwner = 0;
    r.mFreed = mFrameNo - kCellReuseScenes - 1;
    mSprBlocks[(size_t)(region / kSprPerBlockMax)].mOwned--;
    mStats.sprSprites--;
    mStats.sprEvicted++;
}

// A sprite's texture of its own deleted: its copy in the sprite atlas is its texels now.
void VGLRenderer::DropOwnTexture(RTexture* pTex)
{
    if (!pTex->mId)
    {
        return;
    }
    if (pTex == mBatchTex)
    {
        mFlushReason = PortProfile::kFlushUpload;
        Flush();
        mBatchTex = 0;
    }
    GLTime time(kGlUpload);
    glDeleteTextures(1, &pTex->mId);
    mStats.liveTextures--;
    mStats.liveBytes -= pTex->mBytes;
    if (pTex->mSlot)
    {
        mStats.slotTextures--;
        mStats.slotBytes -= pTex->mBytes;
    }
    pTex->mId = 0;
    pTex->mBytes = 0;
    pTex->mSlot = false;
    pTex->mWidth = pTex->mHeight = 0;
}

void VGLRenderer::AddWaiting(RTexture* pTex)
{
    if (pTex->mSprWaiting >= 0)
    {
        return;
    }
    pTex->mSprWaiting = (s32)mSprWaiting.size();
    mSprWaiting.push_back(pTex);
    mStats.sprWaiting++;
}

void VGLRenderer::RemoveWaiting(RTexture* pTex)
{
    const s32 i = pTex->mSprWaiting;
    if (i < 0)
    {
        return;
    }
    RTexture* pLast = mSprWaiting.back();
    mSprWaiting[(size_t)i] = pLast;
    pLast->mSprWaiting = i;
    mSprWaiting.pop_back();
    pTex->mSprWaiting = -1;
    mStats.sprWaiting--;
}

// Every kSprRetryScenes scenes, the sprites with a texture of their own for want of room lost, as many as there is room
// for now: gbh_api uploads them again when they are drawn, into the atlas (BeginScene, the DRAW QUEUE empty).
void VGLRenderer::RetryWaiting()
{
    if (mSprWaiting.empty() || mFrameNo % kSprRetryScenes)
    {
        return;
    }
    s32 room[kSprClasses];
    for (s32 c = 0; c < kSprClasses; c++)
    {
        room[c] = -1;
    }
    for (RTexture* pTex : mSprWaiting)
    {
        const s32 cls = pTex->mSprClass;
        if (room[cls] < 0)
        {
            room[cls] = SpriteRoom(cls, (s32)mSprWaiting.size());
        }
        if (room[cls] > 0 && !pTex->mSprLost)
        {
            room[cls]--;
            pTex->mSprLost = true;
        }
    }
}

// The sprite atlas gone (Shutdown): its sprites lost, uploaded again into the next one when drawn
void VGLRenderer::LoseSprites()
{
    for (SprRegion& r : mSprRegions)
    {
        if (r.mpOwner)
        {
            r.mpOwner->mSpr = -1;
            r.mpOwner->mSprLost = true;
        }
        r.mpOwner = 0;
        r.mUsed = r.mFreed = 0;
    }
    for (SprBlock& b : mSprBlocks)
    {
        b.mClass = -1;
        b.mOwned = 0;
    }
    mStats.sprSprites = mStats.sprBlocks = 0;
    for (s32 c = 0; c < kSprClasses; c++)
    {
        mStats.sprBlocksBySize[c] = 0;
        mSprNoRoom[c] = 0;
    }
}

void VGLRenderer::FreeTexture(RTexture* pTex)
{
    if (!pTex)
    {
        return;
    }
    FreeHudCopy(pTex);
    FreeSpriteRegion(pTex);
    RemoveWaiting(pTex);
    if (pTex->mCell >= 0)
    {
        mFreedCells.push_back({pTex->mCell, mFrameNo});
        mStats.atlasTiles--;
        delete pTex;
        return;
    }
    if (pTex == mBatchTex)
    {
        mFlushReason = PortProfile::kFlushUpload;
        Flush();
        mBatchTex = 0;
    }
    GLTime time(kGlUpload);
    if (mReady && pTex->mId)
    {
        glDeleteTextures(1, &pTex->mId);
        mStats.liveTextures--;
        mStats.liveBytes -= pTex->mBytes;
        if (pTex->mSlot)
        {
            mStats.slotTextures--;
            mStats.slotBytes -= pTex->mBytes;
        }
    }
    delete pTex;
}

void VGLRenderer::BeginScene()
{
    mStateValid = false;
    mFrameNo++;
    RetryWaiting();
}

void VGLRenderer::EndScene()
{
    Flush();
}

void VGLRenderer::SetClipRect(f32 left, f32 top, f32 right, f32 bottom)
{
    if (!mReady)
    {
        return;
    }
    Flush();
    GLTime time;
    mClipping = left > 0 || top > 0 || right < mLogicalW || bottom < mLogicalH;
    mClip[0] = left;
    mClip[1] = top;
    mClip[2] = right;
    mClip[3] = bottom;
    ApplyClip();
}

// The target is top row first, so the clip's top is the scissor's bottom, as in GLRenderer.
void VGLRenderer::ApplyClip()
{
    const f32 sx = (f32)mTargetW / mLogicalW;
    const f32 sy = (f32)mTargetH / mLogicalH;
    // Rounded outward, as GLRenderer::ApplyClip: every pixel the rectangle touches stays drawable.
    const GLint x0 = (GLint)floorf(mClip[0] * sx), y0 = (GLint)floorf(mClip[1] * sy);
    const GLint x1 = (GLint)ceilf(mClip[2] * sx), y1 = (GLint)ceilf(mClip[3] * sy);
    Scissor(mClipping, x0, y0, x1 - x0, y1 - y0);
}

// The blending keeps the scene's alpha as the bloom's mask: additive draws add their brightness to it, the others take it
// away where they cover, as GLRenderer's bloom target; a lamp's pool of light keeps it.
void VGLRenderer::ApplyState(u32 state, const SceneProgram* pProgram)
{
    if (mStateValid && state == mAppliedState && pProgram == mpApplied)
    {
        return;
    }
    if (pProgram != mpApplied || !mStateValid)
    {
        glUseProgram(pProgram->mId);
    }
    f32 alphaWritten = 0.0f;
    const s32 blend = (state & RS_BLEND_LIGHT) ? 3 : ((state & RS_BLEND_ADD) ? 2 : ((state & (RS_BLEND_ALPHA | RS_SHADOW)) ? 1 : 0));
    mBlendSwitches += blend != mAppliedBlend ? 1 : 0;
    mAppliedBlend = blend;
    if (state & RS_BLEND_LIGHT)
    {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_DST_COLOR, GL_ONE, GL_ZERO, GL_ONE);
        alphaWritten = 1.0f;
    }
    else if (state & RS_BLEND_ADD)
    {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ONE);
        alphaWritten = 2.0f;
    }
    else if (state & (RS_BLEND_ALPHA | RS_SHADOW))
    {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
        alphaWritten = 1.0f;
    }
    else
    {
        glDisable(GL_BLEND);
    }
    if (pProgram->mFlags >= 0)
    {
        glUniform4f(pProgram->mFlags, (state & RS_ALPHA_TEST) ? 1.0f : 0.0f, (state & RS_NO_TEXTURE) ? 0.0f : 1.0f,
                    alphaWritten, 0.0f);
    }
    glBindSampler(0, (state & kStateMipmap) ? mSamplerMip : ((state & RS_FILTER_LINEAR) ? mSamplerLinear : mSamplerNearest));
    const f32 offX = (state & RS_PIXEL_EXACT) ? 0.0f : mOffsetX;
    const f32 offY = (state & RS_PIXEL_EXACT) ? 0.0f : mOffsetY;
    glUniform4f(pProgram->mXform, 2.0f / mLogicalW, 2.0f / mLogicalH, offX, offY);
    mAppliedState = state;
    mpApplied = pProgram;
    mStateValid = true;
}

// What a draw goes into the batch with. A tile in the atlas: the atlas, its UVs moved to its cell. A game sprite with a copy
// in the SPRITE ATLAS: that atlas the same way, its region's last draw marked (Reserve), and where its UVs go past the
// copy's edges, a texture of its own from then on; as a soft shadow, where the copy starts and its size for kShadowFS
// instead. A HUD sprite drawn without filtering, not as a soft shadow: its HUD COPY in the atlas the same way. None (or
// none uploaded): RS_NO_TEXTURE. A soft shadow: in the batch of the alpha blended sprites with its texture (kShadowFS),
// its UVs moved kShadowU along. Runs on the workers' cores too (PackPolygon): reads only the textures' places, the
// atlases' and the options, which change at an upload, a texture freed or new options, never while the DRAW QUEUE holds
// primitives.
VGLRenderer::BatchKey VGLRenderer::KeyOf(RTexture* pTex, u32 state, const RVertex* pVerts, s32 count) const
{
    BatchKey k;
    k.mMoved = false;
    k.mOffU = k.mOffV = 0.0f;
    k.mScale = 1.0f;
    k.mColourAnd = ~0u;
    k.mColourOr = 0;
    k.mSprRegion = -1;
    k.mOutside = false;
    if (pTex && pTex->mCell >= 0)
    {
        k.mMoved = true;
        k.mOffU = pTex->mAtlasU;
        k.mOffV = pTex->mAtlasV;
        k.mScale = (f32)kTileTexels / kAtlasSize;
        pTex = const_cast<RTexture*>(&mAtlas);
    }
    else if (pTex && pTex->mSpr >= 0)
    {
        const s32 slot = SprSlot(pTex->mSprClass);
        k.mMoved = true;
        k.mSprRegion = pTex->mSpr;
        if ((state & RS_SHADOW) && mShadow.mId)
        {
            // Where the copy starts in the UVs' whole part (its texels a multiple of 4), its own UVs moved kShadowOwn in
            // the rest, its size in the green
            k.mOffU = kShadowU + (f32)pTex->mSprX + kShadowOwn;
            k.mOffV = (f32)pTex->mSprY + kShadowOwn;
            k.mColourAnd = 0xFFFF00FFu;
            k.mColourOr = (u32)slot << 8;
            k.mOutside = !UvsWithin(pVerts, count, -kShadowOwn + 0.05f, 4.0f - kShadowOwn - 0.05f);
        }
        else
        {
            k.mOffU = pTex->mSprU;
            k.mOffV = pTex->mSprV;
            k.mScale = pTex->mSprScale;
            k.mOutside = !UvsWithin(pVerts, count, -kSprMargin / slot, 1.0f + kSprMargin / slot);
        }
        pTex = const_cast<RTexture*>(&mSprAtlas);
    }
    else if (pTex && pTex->mHudPlace >= 0 && pTex->mHudAtlas == mAtlasNo && mpAtlasData && !(state & RS_SHADOW) && !Linear(state) &&
             HudUvsInside(pVerts, count, pTex))
    {
        k.mMoved = true;
        k.mOffU = pTex->mHudU;
        k.mOffV = pTex->mHudV;
        k.mScale = pTex->mHudScale;
        pTex = const_cast<RTexture*>(&mAtlas);
    }
    if (!pTex || !pTex->mId)
    {
        state |= RS_NO_TEXTURE;
        pTex = 0;
    }
    k.mpTex = pTex;
    k.mForecastState = state;
    k.mShadow = (state & RS_SHADOW) && pTex && mShadow.mId;
    if (k.mShadow)
    {
        state = (state & ~RS_SHADOW) | RS_BLEND_ALPHA;
        if (k.mSprRegion < 0)
        {
            k.mOffU += kShadowU;
            k.mMoved = true;
        }
    }
    k.mState = state;
    return k;
}

bool VGLRenderer::Linear(u32 state) const
{
    // PIXELATED: blocks of texels, but for the lamps' smooth pools of light and the menus' smooth edges (Flush)
    const bool pixelated = mOptions.mTextureFilter == 3 && !mSmoothMagnify && !(state & RS_BLEND_LIGHT);
    return (state & RS_FILTER_LINEAR) && !pixelated;
}

// Room for count more vertices in the batch, a draw call first where the key's texture or state is another (KeyOf's).
// NULL when nothing is drawn.
VGLRenderer::BatchVertex* VGLRenderer::Reserve(const BatchKey& k, s32 count)
{
    if (!mReady || count <= 0)
    {
        return NULL;
    }
    CountForecast(k.mpTex, k.mForecastState);
    if (k.mSprRegion >= 0)
    {
        SprRegion& r = mSprRegions[(size_t)k.mSprRegion];
        r.mUsed = mFrameNo;
        if (k.mOutside && r.mpOwner)
        {
            // Past the copy's edges: drawn so this time, a texture of its own from its next upload, at its next draw
            mStats.sprOutside++;
            r.mpOwner->mSprOwn = true;
            r.mpOwner->mSprLost = true;
        }
    }
    if (mBatchCount && (k.mpTex != mBatchTex || k.mState != mBatchState || mBatchCount + count > kMaxBatchVerts))
    {
        mFlushReason = mBatchCount + count > kMaxBatchVerts   ? PortProfile::kFlushFull
                       : k.mState == mBatchState              ? PortProfile::kFlushTexture
                       : (k.mState ^ mBatchState) == RS_SHADOW ? PortProfile::kFlushShadow
                                                              : PortProfile::kFlushState;
        Flush();
    }
    if (!mBatchCount)
    {
        mBatchKind = mDrawKind;
        mBatchShadows = false;
    }
    mBatchTex = k.mpTex;
    mBatchState = k.mState;
    mBatchShadows = mBatchShadows || k.mShadow;
    if ((size_t)(mBatchCount + count) > mBatch.size())
    {
        mBatch.resize((size_t)(mBatchCount + count));
    }
    BatchVertex* pOut = &mBatch[(size_t)mBatchCount];
    mBatchCount += count;
    return pOut;
}

void VGLRenderer::DrawTriangles(const RVertex* pVerts, s32 count, RTexture* pTex, u32 state)
{
    const BatchKey k = KeyOf(pTex, state, pVerts, count);
    BatchVertex* pOut = Reserve(k, count);
    if (!pOut)
    {
        return;
    }
    for (s32 i = 0; i < count; i++)
    {
        const RVertex& v = pVerts[i];
        pOut[i].x = v.x;
        pOut[i].y = v.y;
        pOut[i].rhw = v.rhw;
        pOut[i].rgba = (v.rgba & k.mColourAnd) | k.mColourOr;
        pOut[i].u = k.mMoved ? k.mOffU + v.u * k.mScale : v.u;
        pOut[i].v = k.mMoved ? k.mOffV + v.v * k.mScale : v.v;
    }
}

// A triangle's or a quad's corners as the batch takes them: the quad's as the triangles 0 1 2 and 0 2 3.
void VGLRenderer::PackCorners(const RVertex* pVerts, s32 count, const BatchKey& k, BatchVertex* pOut)
{
    // Written before they're read: not zeroed first (-ftrivial-auto-var-init)
    BatchVertex corners[4] __attribute__((uninitialized));
    for (s32 i = 0; i < count; i++)
    {
        const RVertex& v = pVerts[i];
        BatchVertex& c = corners[i];
        c.x = v.x;
        c.y = v.y;
        c.rhw = v.rhw;
        c.rgba = (v.rgba & k.mColourAnd) | k.mColourOr;
        c.u = k.mMoved ? k.mOffU + v.u * k.mScale : v.u;
        c.v = k.mMoved ? k.mOffV + v.v * k.mScale : v.v;
    }
    pOut[0] = corners[0];
    pOut[1] = corners[1];
    pOut[2] = corners[2];
    if (count == 4)
    {
        pOut[3] = corners[0];
        pOut[4] = corners[2];
        pOut[5] = corners[3];
    }
}

// The game's tiles and quads: their three or four corners straight into the batch.
void VGLRenderer::DrawPolygon(const RVertex* pVerts, s32 count, RTexture* pTex, u32 state)
{
    if (count != 3 && count != 4)
    {
        return;
    }
    const BatchKey k = KeyOf(pTex, state, pVerts, count);
    BatchVertex* pOut = Reserve(k, count == 4 ? 6 : 3);
    if (pOut)
    {
        PackCorners(pVerts, count, k, pOut);
    }
}

// DRAW QUEUE: a lit polygon made ready on the core that lit it, then copied into the batch on the main thread
// (gbh_api.cpp): the same vertices, key and draw calls as DrawPolygon then.
s32 VGLRenderer::PackedPolygonBytes() const
{
    static_assert(sizeof(Packed) <= (size_t)IRenderer::kPackedPolygonMax, "a packed polygon too big for the queue");
    return mReady ? (s32)sizeof(Packed) : 0;
}

void VGLRenderer::PackPolygon(const RVertex* pVerts, s32 count, RTexture* pTex, u32 state, void* pOut) const
{
    if (count != 3 && count != 4)
    {
        return;
    }
    Packed* p = static_cast<Packed*>(pOut);
    p->mKey = KeyOf(pTex, state, pVerts, count);
    PackCorners(pVerts, count, p->mKey, p->mVerts);
}

void VGLRenderer::DrawPacked(const void* pPacked, s32 count)
{
    if (count != 3 && count != 4)
    {
        return;
    }
    const Packed* p = static_cast<const Packed*>(pPacked);
    const s32 n = count == 4 ? 6 : 3;
    BatchVertex* pOut = Reserve(p->mKey, n);
    if (pOut)
    {
        memcpy(pOut, p->mVerts, sizeof(BatchVertex) * (size_t)n);
    }
}

void VGLRenderer::SetAttributes(const BatchVertex* p)
{
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), &p->x);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(BatchVertex), &p->rgba);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), &p->u);
}

// A draw call where the next draw's state or texture is another, as DrawTriangles; the game's sprites and tiles are all one
// texture, and in the second forecast a soft shadow's state is the sprite's. A clip or the scene's end ends both (Flush).
void VGLRenderer::CountForecast(const RTexture* pTex, u32 state)
{
    const RTexture* pKey = pTex && pTex->mSlot ? kOneTexture : pTex;
    for (int i = 0; i < 2; i++)
    {
        Forecast& f = mForecast[i];
        const u32 s = i ? state & ~RS_SHADOW : state;
        if (!f.mOpen || f.mState != s || f.mTex != pKey)
        {
            (i ? mStats.forecastAtlasShadows : mStats.forecastAtlas)++;
        }
        f.mOpen = true;
        f.mState = s;
        f.mTex = pKey;
    }
}

// PROFILER: the pixels of the target a batch's triangles cover, in the game's frame scaled to the target. Plain compares and
// no division: fminf and fmaxf are calls on the Vita (newlib's, two __fpclassifyf in each) and the Cortex-A9 divides in
// software, which made this some 300 ns a vertex, most of what log17 put down to vitaGL's draws (0.47 us a vertex).
unsigned long long VGLRenderer::CoveredPixels(const BatchVertex* pVerts, s32 count) const
{
    // Each triangle's part on the screen (the logical one, scaled to the target), as the GPU fills it: what is drawn out
    // of the view (the lamps round it) fills nothing
    const f32 w = (f32)mLogicalW, h = (f32)mLogicalH;
    f32 twice = 0.0f;
    for (s32 i = 0; i + 2 < count; i += 3)
    {
        const BatchVertex& a = pVerts[i];
        const BatchVertex& b = pVerts[i + 1];
        const BatchVertex& c = pVerts[i + 2];
        if (a.x >= 0.0f && b.x >= 0.0f && c.x >= 0.0f && a.y >= 0.0f && b.y >= 0.0f && c.y >= 0.0f && a.x <= w && b.x <= w &&
            c.x <= w && a.y <= h && b.y <= h && c.y <= h)
        {
            twice += fabsf((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y));
            continue;
        }
        if ((a.x <= 0.0f && b.x <= 0.0f && c.x <= 0.0f) || (a.y <= 0.0f && b.y <= 0.0f && c.y <= 0.0f) ||
            (a.x >= w && b.x >= w && c.x >= w) || (a.y >= h && b.y >= h && c.y >= h))
        {
            continue;
        }
        // Clipped by the screen's four edges in turn
        f32 poly[2][16][2];
        s32 n = 3, src = 0;
        poly[0][0][0] = a.x, poly[0][0][1] = a.y;
        poly[0][1][0] = b.x, poly[0][1][1] = b.y;
        poly[0][2][0] = c.x, poly[0][2][1] = c.y;
        for (s32 edge = 0; edge < 4 && n > 0; edge++)
        {
            const s32 axis = edge & 1;
            const f32 limit = edge < 2 ? 0.0f : (axis ? h : w);
            const f32 sign = edge < 2 ? 1.0f : -1.0f; // inside: (p - limit) * sign >= 0
            s32 m = 0;
            for (s32 k = 0; k < n; k++)
            {
                const f32* p = poly[src][k];
                const f32* q = poly[src][k + 1 < n ? k + 1 : 0];
                const f32 dp = (p[axis] - limit) * sign, dq = (q[axis] - limit) * sign;
                if (dp >= 0.0f)
                {
                    poly[src ^ 1][m][0] = p[0], poly[src ^ 1][m][1] = p[1], m++;
                }
                if ((dp >= 0.0f) != (dq >= 0.0f))
                {
                    const f32 t = dp / (dp - dq);
                    poly[src ^ 1][m][0] = p[0] + t * (q[0] - p[0]);
                    poly[src ^ 1][m][1] = p[1] + t * (q[1] - p[1]);
                    m++;
                }
            }
            n = m;
            src ^= 1;
        }
        f32 area = 0.0f;
        for (s32 k = 0; k < n; k++)
        {
            const f32* p = poly[src][k];
            const f32* q = poly[src][k + 1 < n ? k + 1 : 0];
            area += p[0] * q[1] - q[0] * p[1];
        }
        twice += fabsf(area);
    }
    const f32 scale = mLogicalW > 0 && mLogicalH > 0 ? (f32)mTargetW * mTargetH / ((f32)mLogicalW * mLogicalH) : 1.0f;
    return (unsigned long long)(twice * 0.5f * scale);
}

void VGLRenderer::Flush()
{
    const s32 reason = mFlushReason;
    mFlushReason = PortProfile::kFlushOther;
    if (reason == PortProfile::kFlushOther)
    {
        mForecast[0].mOpen = mForecast[1].mOpen = false;
    }
    if (!mBatchCount || !mReady)
    {
        mBatchCount = 0;
        return;
    }
    // PROFILER: the pixels counted 1 frame in kSampleEvery and scaled up, timed apart from vitaGL's draws
    if (PortProfile::gOn && mFrameNo % PortProfile::kSampleEvery == 0)
    {
        const SceUInt64 start = sceKernelGetProcessTimeWide();
        mStats.pixelsKind[mBatchKind] += CoveredPixels(&mBatch[0], mBatchCount) * PortProfile::kSampleEvery;
        mStats.pixelUs += sceKernelGetProcessTimeWide() - start;
    }
    GLTime time(kGlDraw);
    mStats.flush[reason]++;
    mStats.callsKind[mBatchKind]++;
    if (mBatchTex && mBatchTex->mFrameUsed != mFrameNo)
    {
        mBatchTex->mFrameUsed = mFrameNo;
        mStats.textures++;
    }
    if (!mStateValid)
    {
        BindTarget();
        glActiveTexture(GL_TEXTURE0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        for (int i = 0; i < 6; i++)
        {
            if (i < 3)
            {
                glEnableVertexAttribArray(i);
            }
            else
            {
                glDisableVertexAttribArray(i);
            }
        }
    }
    glBindTexture(GL_TEXTURE_2D, mBatchTex && !(mBatchState & RS_NO_TEXTURE) ? mBatchTex->mId : mWhiteTex);
    u32 state = Linear(mBatchState) ? mBatchState : mBatchState & ~RS_FILTER_LINEAR;
    if ((state & RS_FILTER_LINEAR) && mBatchTex && mBatchTex->mLevels > 1)
    {
        state |= kStateMipmap;
    }
    // Each draw with the lightest program for it: the shadows' where the batch has a soft shadow (with sprites or not).
    const bool shadow = (mBatchShadows || (state & RS_SHADOW)) && mShadow.mId && mBatchTex;
    const SceneProgram* pProgram = shadow ? &mShadow : (mOptions.mBloom > 0.0f && mGlow.mId ? &mGlow : &mFaithful);
    ApplyState(state, pProgram);
    if (shadow)
    {
        glUniform4f(mShadow.mTexSize, (f32)mBatchTex->mWidth, (f32)mBatchTex->mHeight, mBatchTex == &mSprAtlas ? 1.0f : 0.0f, 0.0f);
    }
    const s32 count = mBatchCount;
    SetAttributes(&mBatch[0]);
    glDrawArrays(GL_TRIANGLES, 0, count);
    mDrawCalls++;
    mVertices += (u32)count;
    mBatchCount = 0;
}

void VGLRenderer::DrawQuad(GLuint program, GLuint tex, f32 v0, f32 v1, bool blend, bool linear)
{
    const f32 quad[16] = {
        -1.0f, -1.0f, 0.0f, v0, //
        1.0f,  -1.0f, 1.0f, v0, //
        -1.0f, 1.0f,  0.0f, v1, //
        1.0f,  1.0f,  1.0f, v1,
    };
    glUseProgram(program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glBindSampler(0, linear ? mSamplerLinear : mSamplerNearest);
    if (blend)
    {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
    }
    else
    {
        glDisable(GL_BLEND);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    for (int i = 2; i < 6; i++)
    {
        glDisableVertexAttribArray(i);
    }
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(f32), quad);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(f32), quad + 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    mStateValid = false;
    mAppliedBlend = -1;
}

void VGLRenderer::CompositeSurface(const u16* pPixels, s32 pitchBytes, s32 width, s32 height, u16 key)
{
    if (!mReady || !pPixels)
    {
        return;
    }
    Flush();
    GLTime time;
    mSurfaceRgba.resize((size_t)width * height);
    for (s32 y = 0; y < height; y++)
    {
        const u16* row = (const u16*)((const u8*)pPixels + (size_t)y * pitchBytes);
        u32* out = &mSurfaceRgba[(size_t)y * width];
        for (s32 x = 0; x < width; x++)
        {
            const u16 p = row[x];
            if (p == key)
            {
                out[x] = 0;
                continue;
            }
            const u32 r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
            out[x] = ((r << 3) | (r >> 2)) | (((g << 2) | (g >> 4)) << 8) | (((b << 3) | (b >> 2)) << 16) | 0xFF000000u;
        }
    }
    UploadImage(mSurfaceTex, &mSurfaceW, &mSurfaceH, width, height, &mSurfaceRgba[0]);
    BindTarget();
    // The surface's top row on the target's first, as the scene's.
    DrawQuad(BlitProgram(false), mSurfaceTex, 0.0f, 1.0f, true, false);
}

void VGLRenderer::FinishFrame()
{
    if (!mReady)
    {
        return;
    }
    Flush();
    GLTime time(true);
    // A clip left set must not cut the next frame's clear, nor the bloom's passes.
    mClipping = false;
    ApplyClip();
    mBloomValid = false;
    if (mOptions.mBloom <= 0.0f || !mCompose)
    {
        return;
    }
    // Each texture as the scene's, its first row at v 0.
    if (PortProfile::gOn)
    {
        mStats.postPixels += 3ull * mBloomW * mBloomH; // down, blur across, blur down
    }
    glBindFramebuffer(GL_FRAMEBUFFER, mBloomFbo[0]);
    glViewport(0, 0, mBloomW, mBloomH);
    glUseProgram(mDown);
    glUniform4f(mUniDownTexel, 1.0f / mTargetW, 1.0f / mTargetH, 0.0f, 0.0f);
    DrawQuad(mDown, mFboTex, 0.0f, 1.0f, false, true);
    glBindFramebuffer(GL_FRAMEBUFFER, mBloomFbo[1]);
    glUseProgram(mBlur);
    glUniform4f(mUniBlurStep, 1.0f / mBloomW, 0.0f, 0.0f, 0.0f);
    DrawQuad(mBlur, mBloomTex[0], 0.0f, 1.0f, false, true);
    glBindFramebuffer(GL_FRAMEBUFFER, mBloomFbo[2]);
    glUniform4f(mUniBlurStep, 0.0f, 1.0f / mBloomH, 0.0f, 0.0f);
    DrawQuad(mBlur, mBloomTex[1], 0.0f, 1.0f, false, true);
    mBloomValid = true;
}

bool VGLRenderer::GammaIsOne() const
{
    return mGamma[0] == 1.0f && mGamma[1] == 1.0f && mGamma[2] == 1.0f;
}

GLuint VGLRenderer::BlitProgram(bool gamma)
{
    if (mCopy && (!gamma || GammaIsOne()))
    {
        return mCopy;
    }
    glUseProgram(mBlit);
    glUniform3f(mUniGamma, gamma ? mGamma[0] : 1.0f, gamma ? mGamma[1] : 1.0f, gamma ? mGamma[2] : 1.0f);
    return mBlit;
}

void VGLRenderer::SetGamma(f32 r, f32 g, f32 b)
{
    mGamma[0] = r > 0.05f ? r : 0.05f;
    mGamma[1] = g > 0.05f ? g : 0.05f;
    mGamma[2] = b > 0.05f ? b : 0.05f;
}

void VGLRenderer::Present(s32 drawableW, s32 drawableH)
{
    if (!mReady)
    {
        return;
    }
    Flush();
    GLTime time(true);
    Scissor(false, 0, 0, 0, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, drawableW, drawableH);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    s32 x, y, w, h;
    Letterbox(mLogicalW, mLogicalH, drawableW, drawableH, &x, &y, &w, &h);
    glViewport(x, y, w, h);
    const bool exact = (w == mTargetW && h == mTargetH) || (w % mTargetW == 0 && h % mTargetH == 0);
    if (PortProfile::gOn)
    {
        mStats.postPixels += (unsigned long long)w * h;
    }
    // The target's first row is the frame's top.
    if (mBloomValid && mOptions.mBloom > 0.0f)
    {
        const bool add = mAdd && GammaIsOne();
        glUseProgram(add ? mAdd : mCompose);
        glUniform4f(add ? mUniAddBloom : mUniComposeGamma, mGamma[0], mGamma[1], mGamma[2], mOptions.mBloom * 2.0f);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, mBloomTex[2]);
        glBindSampler(1, mSamplerLinear);
        DrawQuad(add ? mAdd : mCompose, mFboTex, 1.0f, 0.0f, false, !exact);
    }
    else
    {
        DrawQuad(BlitProgram(true), mFboTex, 1.0f, 0.0f, false, !exact);
    }
    ApplyClip();
    if (drawableW != mDrawableW || drawableH != mDrawableH)
    {
        mDrawableW = drawableW;
        mDrawableH = drawableH;
        UpdateTargetSize();
    }
}

void VGLRenderer::PresentImage(const u8* pRgba, s32 width, s32 height, s32 drawableW, s32 drawableH)
{
    if (!mReady || !pRgba || width <= 0 || height <= 0)
    {
        return;
    }
    Flush();
    UploadImage(mImageTex, &mImageW, &mImageH, width, height, pRgba);
    Scissor(false, 0, 0, 0, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, drawableW, drawableH);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    s32 x, y, w, h;
    Letterbox(width, height, drawableW, drawableH, &x, &y, &w, &h);
    glViewport(x, y, w, h);
    DrawQuad(BlitProgram(true), mImageTex, 1.0f, 0.0f, false, !(w % width == 0 && h % height == 0));
    ApplyClip();
}

void VGLRenderer::ReadPresented(std::vector<u8>& out, s32 drawableW, s32 drawableH)
{
    out.resize((size_t)drawableW * drawableH * 4);
    if (!mReady)
    {
        return;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glReadPixels(0, 0, drawableW, drawableH, GL_RGBA, GL_UNSIGNED_BYTE, &out[0]);
    const size_t row = (size_t)drawableW * 4;
    std::vector<u8> tmp(row);
    for (s32 y = 0; y < drawableH / 2; y++)
    {
        u8* a = &out[(size_t)y * row];
        u8* b = &out[(size_t)(drawableH - 1 - y) * row];
        memcpy(&tmp[0], a, row);
        memcpy(a, b, row);
        memcpy(b, &tmp[0], row);
    }
    mStateValid = false;
}

void VGLRenderer::ReadLogical(std::vector<u8>& out)
{
    out.resize((size_t)mTargetW * mTargetH * 4);
    if (!mReady)
    {
        return;
    }
    Flush();
    glBindFramebuffer(GL_FRAMEBUFFER, mFbo);
    glReadPixels(0, 0, mTargetW, mTargetH, GL_RGBA, GL_UNSIGNED_BYTE, &out[0]);
    mStateValid = false;
}
