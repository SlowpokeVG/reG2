// gbh_* render API on top of IRenderer. Logic ported from GTA2Hax d3ddll.cpp; portable C++.
#include "gbh_api.hpp"
#include "port_exports.hpp"
#include "cmdlog.hpp"
#include "renderer.hpp"
#include "../src/profiler.hpp" // PROFILER: what a draw is
#include "../src/settings.hpp" // MULTICORE
#include "../src/workers.hpp"  // the DRAW QUEUE's cores
#include <algorithm>
#include <atomic>
#include <float.h>
// A local the code writes before it reads, left out of -ftrivial-auto-var-init's zeroing
#if defined(__clang__)
#define PORT_UNINITIALIZED __attribute__((uninitialized))
#else
#define PORT_UNINITIALIZED
#endif
#include <math.h>
#include <new>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unordered_map>
#include <vector>

namespace
{
struct SGlobals
{
    u32 mNumPolysDrawn;
    u32 mNumTextureSwaps;
    u32 mNumBatchFlushes;
    u32 mSceneTime;
    u32 mCacheSizes[12];
    u32 mCacheSizes2[12];
    u32 mCacheHitRates[12];
    u32 mCacheUnknown[12];
    void* mCaches[12];
};

const u32 kSGlobalsValues[] = {10, 62, 62, 88, 1, 0, 110, 126, 126, 40, 10, 0};

// Texture variants, as the original keeps two palettes per palette id: opaque draws use the
// opaque texture format (RGB565 in the reference), draws with alpha flags the alpha format (ARGB4444).
enum
{
    kOpaque = 0,
    kAlpha = 1,
};

// field_18_pPaltData of a texture points at m565, the start of this struct.
struct PalEntry
{
    u16 m565[512];
    u32 mRgba[2][256];
    u32 mRaw[256]; // game palette colours, 0x00RRGGBB
};

// field_1C_ptr of a texture.
struct TexData
{
    RTexture* mTex[2];
    bool mDirty[2];
    bool mImage; // 16-bit TGA image, already converted to mPixels
    u32 mEpoch;  // gTextureEpoch of the last conversion
    std::vector<u32> mPixels;
    u32 mUsed;   // gTexFrame of its last draw
    s32 mListed; // its place in gUploaded, -1 when not in it
    // MOVED TEXTURES: the pixels of each variant's last conversion; once moved its textures are gMoved's
    const u8* mConverted[2];
    bool mMoved;
    u32 mMovedGen;
};

struct ImageEntry
{
    s32 mLoaded;
    u32 mWidth;
    u32 mHeight;
    STexture* mTexture;
};

struct LightInternal
{
    u32 mFlags;
    f32 mBrightness;
    f32 mRadius;
    f32 mRadiusSquared;
    f32 mInvRadius;
    f32 mX, mY, mZ;
    f32 mR, mG, mB;
    f32 mDx, mDy, mWidth, mBeam;
    f32 mCeiling; // the height its light fades out above (port_LampLight)
};

IRenderer* gRenderer;
// The heat of the quads being drawn (port_HeatLevel): above 0, flames that go into HEAT HAZE's heat mask.
f32 gHeatLevel;
SGlobals gGlobals;
PalEntry* gPals[16384];
std::vector<ImageEntry> gImages;
LightInternal gLights[256];
u32 gNumLights;
// Whether the last gbh_AddLight found room and kept the light, for port_LampLight.
bool gLightAdded;
// The blocks MapRenderer walks at layer 0, its widest (gbh_SetCamera): lights that reach none are left out.
f32 gLightArea[4];
bool gLightAreaSet;
// Red, green and blue; tinted only by port_SetAmbient.
f32 gAmbient[3] = {255.0f, 255.0f, 255.0f};
// The game's and the port's lights scaled by it (the DAY-NIGHT CYCLE's fade).
f32 gLightScale = 1.0f;
// Ambient occlusion (port_SetOcclusion): 0 when off.
f32 gAoStrength;
// The game's tile and sprite vertices (port_SetGameVerts): pVerts[4..7] are world positions, LIGHTING or not.
const void* gpGameVerts[2];
// The last blocks port_SetOcclusion gave, sent again to a new renderer (gbh_InitDLL) at its first scene.
const u8* gpAoCells;
s32 gAoSize[3];
bool gAoResend;
f32 gWindow[4];
// Added to the x of what is drawn, but the blits (port_SetDrawOffset).
f32 gDrawOffsetX;
s32 gScreenTable[1700];
u32 gTextureId;
u32 gSceneCount;
CmdLog gCmd;
const u32* gFlipCounter;

void LogCall(const char* func, u32 flags, STexture* t, u32 colour)
{
    if (!gCmd.Enabled())
    {
        return;
    }
    if (gFlipCounter)
    {
        gCmd.Update(*gFlipCounter);
    }
    gCmd.Call(func, flags, t ? t->field_0_id : 0, t ? t->field_E_width : 0, t ? t->field_10_height : 0, colour & 0xFF);
}

// Same fields as the reference log of the D3D calls: D3D render state values, texel units.
void LogPrim(const Vert* pVerts, s32 count, u32 state, STexture* t, bool blit)
{
    if (!gCmd.Active())
    {
        return;
    }
    u32 st[5] = {0, 0, 0, 2, 2};
    if (state & RS_BLEND_ADD)
    {
        st[0] = 1, st[1] = 2, st[2] = 2;
    }
    else if (state & RS_BLEND_ALPHA)
    {
        st[0] = 1, st[1] = 5, st[2] = 6;
    }
    if (!(state & RS_FILTER_LINEAR))
    {
        st[3] = st[4] = 1;
    }
    gCmd.Prim(blit ? "blit" : (count == 4 ? "fan" : "list"), count, st, t ? t->field_0_id : 0, t ? t->field_E_width : 0,
              t ? t->field_10_height : 0);
    for (s32 i = 0; i < count; i++)
    {
        gCmd.Vertex(pVerts[i].x, pVerts[i].y, pVerts[i].z, pVerts[i].w, pVerts[i].diff, pVerts[i].spec, pVerts[i].u, pVerts[i].v);
    }
}
u32 gTraceScene; // GTA2GL_TRACE=<scene>: logs the draw calls of that scene to stderr
bool gTrueColour;   // option: 8-bit palette channels instead of the original's 16-bit textures
bool gMipmaps;      // option: textures uploaded with mip levels
u32 gOptionsGeneration = ~0u;
u32 gTextureEpoch;  // bumped when every texture has to be converted again
// The textures with an upload of theirs (EvictTextures), and the scenes ended (gbh_EndScene)
std::vector<TexData*> gUploaded;
u32 gTexFrame;
bool gLightsDirty = true;
std::vector<u32> gConvertBuffer;

// The original keeps textures in square cache slots of 8..256 texels (0xe107e0), with the last column
// and row repeated once; UVs are normalised by the slot size. Same here, so UVs match bit for bit.
s32 SlotSize(s32 w, s32 h)
{
    const s32 m = w > h ? w : h;
    s32 slot = 8;
    while (slot < m && slot < 256)
    {
        slot <<= 1;
    }
    return slot < m ? m : slot;
}

const u32 FLAG_FIT_TO_TEXTURE = 0x10000;
const u32 FLAG_NO_FILTER = 0x20000;
const u32 FLAG_LIGHTING = 0x8000;
const u32 FLAG_TILE_UV = 0x4000;
const u32 FLAG_VERTEX_DIFFUSE = 0x2000;
const u32 FLAG_BLEND_ADD = 0x200;
const u32 FLAG_BLEND_ALPHA = 0x100;
const u32 FLAG_COLOUR_KEY = 0x80;

void InitGlobals()
{
    memset(&gGlobals, 0, sizeof(gGlobals));
    for (int i = 0; i < 12; i++)
    {
        gGlobals.mCacheUnknown[i] = kSGlobalsValues[i];
    }
}

u16 To565(u32 rgb)
{
    const u32 r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    return (u16)(((r * 31 / 255) << 11) | ((g * 63 / 255) << 5) | (b * 31 / 255));
}

TexData* Data(STexture* pTexture)
{
    return pTexture ? (TexData*)pTexture->field_1C_ptr : 0;
}

STexture* NewTexture(s32 width, s32 height, u8* pData)
{
    STexture* pTexture = (STexture*)malloc(sizeof(STexture));
    if (!pTexture)
    {
        return 0;
    }
    memset(pTexture, 0, sizeof(STexture));
    pTexture->field_0_id = (u16)gTextureId++;
    pTexture->field_E_width = (u16)width;
    pTexture->field_10_height = (u16)height;
    pTexture->field_14_original_pixel_data_ptr = pData;
    TexData* pData2 = new TexData();
    pData2->mTex[kOpaque] = 0;
    pData2->mTex[kAlpha] = 0;
    pData2->mDirty[kOpaque] = pData2->mDirty[kAlpha] = true;
    pData2->mImage = false;
    pData2->mEpoch = gTextureEpoch;
    pData2->mUsed = 0;
    pData2->mListed = -1;
    pData2->mConverted[kOpaque] = pData2->mConverted[kAlpha] = 0;
    pData2->mMoved = false;
    pData2->mMovedGen = 0;
    pTexture->field_1C_ptr = pData2;
    return pTexture;
}

void Unlist(TexData* pData);

// The texture's pixels in its palette's colours, uploaded into pTex. False with no pixels or palette yet.
bool Convert(STexture* pTexture, TexData* pData, RTexture* pTex, int variant)
{
    const s32 w = pTexture->field_E_width;
    const s32 h = pTexture->field_10_height;
    if (pData->mImage)
    {
        gRenderer->UploadTexture(pTex, w, h, &pData->mPixels[0], RMIP_NONE);
        return true;
    }
    if (!pTexture->field_14_original_pixel_data_ptr || !pTexture->field_18_pPaltData || w <= 0 || h <= 0)
    {
        return false;
    }
    const u32* pal = ((const PalEntry*)pTexture->field_18_pPaltData)->mRgba[variant];
    const s32 slot = SlotSize(w, h);
    gConvertBuffer.assign((size_t)slot * slot, 0);
    for (s32 y = 0; y < h; y++)
    {
        // Sprite and tile pages are 256 pixels wide.
        const u8* src = pTexture->field_14_original_pixel_data_ptr + (size_t)y * 256;
        u32* dst = &gConvertBuffer[(size_t)y * slot];
        for (s32 x = 0; x < w; x++)
        {
            dst[x] = pal[src[x]];
        }
        if (w < slot)
        {
            dst[w] = dst[w - 1];
        }
    }
    if (h < slot)
    {
        memcpy(&gConvertBuffer[(size_t)h * slot], &gConvertBuffer[(size_t)(h - 1) * slot], (size_t)slot * 4);
    }
    gRenderer->SetGameTexture(true);
    gRenderer->UploadTexture(pTex, slot, slot, &gConvertBuffer[0], variant == kAlpha ? RMIP_ALPHA : RMIP_OPAQUE);
    gRenderer->SetGameTexture(false);
    return true;
}

// MOVED TEXTURES: the HUD's rolling counters (the score, the clock) point their digits' textures at another row of the
// digits' strip at each step of a roll (TextureCache::GetDigitTexture), and a zoomed sprite points the shared texture at
// its pixels (SetSharedTextureData): each step was a conversion and an upload, with its mip levels, and on the Vita
// vitaGL copies a texture the frames in flight draw to new memory before writing it (1.3's log: 1 to 1.5 uploads a frame
// with the score rolling under x8 people, 0.6 to 1 ms a frame). A texture once pointed at other pixels than at its last
// conversion is converted once for each place, size, palette and variant, into a texture kept here and shared by every
// texture pointed there. The digits' strips and the sprites' pages never change: the textures whose pixels change where
// they are (a car's damage, the Kanji glyphs) never move. All given up (gMovedRetired, freed at the scene's end, the
// draws queued done with them) when the textures are converted again (gTextureEpoch), a palette is freed (its address
// another's next) or there are more than kMovedMax.
struct MovedKey
{
    const u8* mPixels;
    const void* mPal;
    s32 mW, mH, mVariant;
    bool operator==(const MovedKey& o) const
    {
        return mPixels == o.mPixels && mPal == o.mPal && mW == o.mW && mH == o.mH && mVariant == o.mVariant;
    }
};

struct MovedKeyHash
{
    size_t operator()(const MovedKey& k) const
    {
        size_t h = (size_t)(uintptr_t)k.mPixels * 0x9E3779B1u;
        h ^= (size_t)(uintptr_t)k.mPal + 0x7F4A7C15u + (h << 6) + (h >> 2);
        h ^= (size_t)(k.mW | k.mH << 10 | k.mVariant << 20) + (h << 6) + (h >> 2);
        return h;
    }
};

const size_t kMovedMax = 512;
std::unordered_map<MovedKey, RTexture*, MovedKeyHash> gMoved;
std::vector<RTexture*> gMovedRetired;
u32 gMovedGen = 1; // bumped when gMoved is given up: a moved texture's own pointers to it gone with it
u32 gMovedEpoch;

MovedKey KeyOf(const STexture* pTexture, int variant)
{
    return {pTexture->field_14_original_pixel_data_ptr, pTexture->field_18_pPaltData, pTexture->field_E_width,
            pTexture->field_10_height, variant};
}

void RetireMoved()
{
    for (const auto& e : gMoved)
    {
        gMovedRetired.push_back(e.second);
    }
    gMoved.clear();
    gMovedGen++;
}

// A moved texture's texture for the variant now, 0 when not converted yet (or given up)
RTexture* MovedFound(const STexture* pTexture, const TexData* pData, int variant)
{
    if (gMovedEpoch != gTextureEpoch)
    {
        return 0;
    }
    if (pData->mMovedGen == gMovedGen && pData->mTex[variant] && !pData->mDirty[variant])
    {
        return pData->mTex[variant];
    }
    const auto it = gMoved.find(KeyOf(pTexture, variant));
    return it == gMoved.end() ? 0 : it->second;
}

RTexture* ResolveMoved(STexture* pTexture, TexData* pData, int variant)
{
    if (gMovedEpoch != gTextureEpoch)
    {
        RetireMoved();
        gMovedEpoch = gTextureEpoch;
    }
    if (pData->mMovedGen != gMovedGen)
    {
        pData->mTex[kOpaque] = pData->mTex[kAlpha] = 0;
        pData->mDirty[kOpaque] = pData->mDirty[kAlpha] = true;
        pData->mMovedGen = gMovedGen;
    }
    RTexture* pTex = pData->mTex[variant];
    if (!pTex || pData->mDirty[variant])
    {
        const MovedKey key = KeyOf(pTexture, variant);
        if (!key.mPixels || !key.mPal || key.mW <= 0 || key.mH <= 0)
        {
            return 0;
        }
        RTexture*& found = gMoved[key];
        if (!found)
        {
            found = gRenderer->CreateTexture();
            Convert(pTexture, pData, found, variant);
            PortProfile::Count(PortProfile::kMovedConverted);
        }
        else
        {
            PortProfile::Count(PortProfile::kMovedReused);
        }
        pTex = found;
        pData->mTex[variant] = pTex;
        pData->mDirty[variant] = false;
    }
    // Its texels given up by the renderer (the Vita's sprite atlas full): converted again
    if (gRenderer->TextureLost(pTex))
    {
        Convert(pTexture, pData, pTex, variant);
    }
    return pTex;
}

// Converts on first use: the game registers textures whose pixels are only valid later (or never).
RTexture* Resolve(STexture* pTexture, int variant)
{
    TexData* pData = Data(pTexture);
    if (!pData || !gRenderer)
    {
        return 0;
    }
    if (pData->mImage)
    {
        variant = kOpaque;
    }
    pData->mUsed = gTexFrame;
    if (pData->mMoved)
    {
        return ResolveMoved(pTexture, pData, variant);
    }
    if (!pData->mTex[variant])
    {
        pData->mTex[variant] = gRenderer->CreateTexture();
        pData->mDirty[variant] = true;
        if (pData->mListed < 0)
        {
            pData->mListed = (s32)gUploaded.size();
            gUploaded.push_back(pData);
        }
    }
    if (pData->mEpoch != gTextureEpoch)
    {
        pData->mEpoch = gTextureEpoch;
        pData->mDirty[kOpaque] = pData->mDirty[kAlpha] = true;
    }
    // Its texels given up by the renderer (the Vita's sprite atlas full): converted again
    if (!pData->mDirty[variant] && gRenderer->TextureLost(pData->mTex[variant]))
    {
        pData->mDirty[variant] = true;
    }
    if (pData->mDirty[variant])
    {
        const u8* pixels = pTexture->field_14_original_pixel_data_ptr;
        // Pointed at other pixels since its last conversion: MOVED TEXTURES, its own textures given up
        if (!pData->mImage && pixels && pData->mConverted[variant] && pData->mConverted[variant] != pixels)
        {
            for (int v = 0; v < 2; v++)
            {
                if (pData->mTex[v])
                {
                    gMovedRetired.push_back(pData->mTex[v]);
                    pData->mTex[v] = 0;
                }
            }
            Unlist(pData);
            pData->mMoved = true;
            pData->mMovedGen = 0;
            return ResolveMoved(pTexture, pData, variant);
        }
        if (!Convert(pTexture, pData, pData->mTex[variant], variant))
        {
            return 0;
        }
        pData->mConverted[variant] = pixels;
        pData->mDirty[variant] = false;
    }
    return pData->mTex[variant];
}

void Unlist(TexData* pData)
{
    if (pData->mListed >= 0)
    {
        TexData* pLast = gUploaded.back();
        gUploaded[(size_t)pData->mListed] = pLast;
        pLast->mListed = pData->mListed;
        gUploaded.pop_back();
        pData->mListed = -1;
    }
}

// With the renderer's texture memory low (the Vita's video memory), the oldest half of the textures not drawn for
// kEvictAge scenes are freed, and converted again if drawn again (Resolve). The game registers every sprite in every
// remap, ~20 thousand, and each is uploaded at its first draw: on the Vita 35 MB after six minutes of a fight zoomed
// out, and still growing. Looked at every 64 scenes: vitaGL frees what the GPU may still read a few frames later.
const u32 kEvictAge = 600;

void EvictTextures()
{
    gTexFrame++;
    // MOVED TEXTURES given up, the scene's draws done with them
    if (gRenderer)
    {
        for (size_t i = 0; i < gMovedRetired.size(); i++)
        {
            gRenderer->FreeTexture(gMovedRetired[i]);
        }
        gMovedRetired.clear();
        if (gMoved.size() > kMovedMax)
        {
            RetireMoved();
        }
    }
    if ((gTexFrame & 63) || !gRenderer || !gRenderer->TextureMemoryLow())
    {
        return;
    }
    std::vector<TexData*> old;
    for (size_t i = 0; i < gUploaded.size(); i++)
    {
        if (gTexFrame - gUploaded[i]->mUsed > kEvictAge)
        {
            old.push_back(gUploaded[i]);
        }
    }
    std::sort(old.begin(), old.end(), [](const TexData* a, const TexData* b) { return a->mUsed < b->mUsed; });
    const size_t count = (old.size() + 1) / 2;
    for (size_t i = 0; i < count; i++)
    {
        TexData* pData = old[i];
        for (int v = 0; v < 2; v++)
        {
            if (pData->mTex[v])
            {
                gRenderer->FreeTexture(pData->mTex[v]);
                pData->mTex[v] = 0;
                pData->mDirty[v] = true;
            }
        }
        Unlist(pData);
    }
    PortProfile::Count(PortProfile::kTexturesFreed, (u32)count);
}

// ONE STATE FOR THE TILES (the Vita's): an opaque tile drawn alpha blended as the see-through ones, its texture's alpha
// (the opaque palettes' index 0 included) and its corners' all 1. The same colours (the texel times 1, what was under
// times 0) and the bloom's mask taken away where it covers, as before; with the tile atlas the map's tiles then go in one
// batch across the opaque and see-through ones it mixes, where each change of blending was a draw call.
#if defined(__vita__)
const bool kOneTileState = true;
#else
const bool kOneTileState = false;
#endif

void ConvertPalette(PalEntry* pPal)
{
    for (s32 i = 0; i < 256; i++)
    {
        const u32 c = pPal->mRaw[i];
        const u32 r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
        const u32 a = i == 0 ? 0 : 0xFF000000u;
        const u32 opaqueA = kOneTileState ? 0xFF000000u : a;
        if (gTrueColour)
        {
            pPal->mRgba[kOpaque][i] = r | (g << 8) | (b << 16) | opaqueA;
            pPal->mRgba[kAlpha][i] = r | (g << 8) | (b << 16) | a;
            continue;
        }
        // 16-bit textures: bits truncated, expanded by replication when sampled.
        pPal->mRgba[kOpaque][i] = ((r & 0xF8) | (r >> 5)) | (((g & 0xFC) | (g >> 6)) << 8) | (((b & 0xF8) | (b >> 5)) << 16) | opaqueA;
        pPal->mRgba[kAlpha][i] = ((r >> 4) * 17) | (((g >> 4) * 17) << 8) | (((b >> 4) * 17) << 16) | a;
    }
}

// Follows option changes (live toggle, ini edits): palettes and textures are converted again.
void SyncOptions()
{
    if (!gRenderer || gRenderer->Options().mGeneration == gOptionsGeneration)
    {
        return;
    }
    gOptionsGeneration = gRenderer->Options().mGeneration;
    const bool trueColour = gRenderer->Options().mTrueColour;
    if (trueColour != gTrueColour)
    {
        gTrueColour = trueColour;
        for (s32 i = 0; i < 16384; i++)
        {
            if (gPals[i])
            {
                ConvertPalette(gPals[i]);
            }
        }
        gTextureEpoch++;
    }
    const bool mipmaps = gRenderer->Options().Mipmaps();
    if (mipmaps != gMipmaps)
    {
        gMipmaps = mipmaps;
        gTextureEpoch++;
    }
    gLightsDirty = true;
}

void UploadLights()
{
    static RLight sLights[256];
    s32 n = 0;
    for (u32 j = 0; j < gNumLights; j++)
    {
        const LightInternal& l = gLights[j];
        if ((l.mFlags & 0x30000) != 0x10000)
        {
            continue;
        }
        RLight& o = sLights[n++];
        o.x = l.mX, o.y = l.mY, o.z = l.mZ;
        o.radius = l.mRadius;
        o.ceiling = l.mCeiling;
        o.r = l.mR * l.mBrightness, o.g = l.mG * l.mBrightness, o.b = l.mB * l.mBrightness;
        o.dx = l.mDx, o.dy = l.mDy, o.width = l.mWidth, o.beam = l.mBeam;
    }
    gRenderer->SetLights(sLights, n, gAmbient, 1.0f - gLightScale);
    gLightsDirty = false;
}

// The original's table driven square root (12 bit mantissa index, 4096 entries).
u32 gSqrtTable[4096];

void InitSqrtTable()
{
    for (u32 i = 0; i < 2048; i++)
    {
        union { u32 u; f32 f; } a, b;
        a.u = (i << 12) | 0x3F800000u; // [1, 2)
        b.u = (i << 12) | 0x40000000u; // [2, 4)
        a.f = (f32)sqrt((double)a.f);
        b.f = (f32)sqrt((double)b.f);
        gSqrtTable[i] = a.u & 0x7FFFFF;
        gSqrtTable[2048 + i] = b.u & 0x7FFFFF;
    }
}

f32 TableSqrt(f32 x)
{
    union { u32 u; f32 f; } v;
    v.f = x;
    u32 mant = v.u & 0x7FFFFF;
    u32 exp = (v.u & 0x7F800000u) >> 1;
    if (exp & 0x400000)
    {
        exp += 0x20000000u;
    }
    else
    {
        exp += 0x1F800000u;
        mant |= 0x800000;
    }
    v.u = gSqrtTable[mant >> 12] | (exp & 0x7F800000u);
    return v.f;
}

f32 SmoothStep(f32 t)
{
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return t * t * (3.0f - 2.0f * t);
}

// e^x for x at or under 0, within a few parts in a million of expf (a colour step is one in 255), without its call: 2^x
// split into a power of 2, put in the exponent's bits, and a polynomial for the rest.
f32 ExpNeg(f32 x)
{
    if (x < -80.0f)
    {
        return 0.0f;
    }
    const f32 t = x * 1.44269504f; // x / ln 2
    const s32 i = (s32)t;           // toward 0: f in (-1, 0]
    const f32 f = t - (f32)i;
    const f32 p = 0.99999994f + f * (0.69314218f + f * (0.24017160f + f * (0.055278141f + f * (0.0091868788f + f * 0.00093811681f))));
    union { f32 f; u32 u; } v;
    v.f = p;
    v.u += (u32)i << 23;
    return v.f;
}

// A beam's light at (dx, dy) from its lamp, 0 to 2: a glow on the lamp and a wide soft cone, gaussian
// across (sigma the light's width, opening about 60 degrees), fading fast along. Nothing behind the lamp.
f32 Beam(const LightInternal& light, f32 dx, f32 dy)
{
    const f32 r = light.mRadius;
    const f32 along = dx * light.mDx + dy * light.mDy;
    if (along <= -0.02f)
    {
        return 0.0f; // behind: the first SmoothStep's 0
    }
    const f32 ahead = along > 0.0f ? along : 0.0f;
    const f32 d2 = dx * dx + dy * dy;
    const f32 across2 = d2 - along * along;
    const f32 sigma = light.mWidth + 0.58f * ahead;
    // The cone's two gaussians in one exponential
    const f32 cone = ExpNeg(-(ahead / (0.33f * r) + across2 / (2.0f * sigma * sigma)));
    const f32 glow = ExpNeg(-d2 * (1.0f / (2.0f * 0.12f * 0.12f)));
    return SmoothStep((along + 0.02f) / 0.1f) * (1.0f - SmoothStep((along - 0.7f * r) / (0.3f * r))) * (cone + glow);
}

// The most the beams together add to a point (the port's headlights), so that a group of cars
// doesn't light a whole junction; the game's own lights add up freely.
const f32 kSpotCap = 0.6f;

f32 Cap(f32 v)
{
    return v > kSpotCap ? kSpotCap : v;
}

// A light is gone this far above its ceiling (also in the shader's LightSum).
const f32 kCeilingFade = 0.4f;
// The ceiling of a light for the smoke only (port_AddSmokeLight): far below anything, so the world gets none of it.
const f32 kSmokeOnly = -1e6f;

f32 BelowCeiling(const LightInternal& light, f32 z)
{
    // At or under the ceiling (the game's lights have none): SmoothStep of 0 or less is 0, without the division
    if (z <= light.mCeiling)
    {
        return 1.0f;
    }
    return 1.0f - SmoothStep((z - light.mCeiling) / kCeilingFade);
}

// The ambient light on a colour channel. As the lights fade out (the DAY-NIGHT CYCLE's day) it takes on the
// unlit colour, so that at full ambient it draws as unlit.
f32 Ambient(s32 i, u32 channel)
{
    return gAmbient[i] - (1.0f - gLightScale) * (255 - channel) * (gAmbient[i] / 255.0f);
}

// LightVertex's divisions worked out ahead: shade / 255, and Ambient of each channel's value, again when the ambient
// light or the lights' scale change (gAmbientGen). They were ~9 a vertex, ~15 cycles each on the Vita's CPU, the same
// for the tiles no light reaches (most of them at night).
f32 gShadeNorm[256];
f32 gAmbientTab[3][256];
u32 gAmbientGen = 1;
u32 gAmbientTabGen;

void InitShadeTable()
{
    for (u32 i = 0; i < 256; i++)
    {
        gShadeNorm[i] = i / 255.0f;
    }
}

void UpdateAmbientTab()
{
    gAmbientTabGen = gAmbientGen;
    for (s32 i = 0; i < 3; i++)
    {
        for (u32 c = 0; c < 256; c++)
        {
            gAmbientTab[i][c] = Ambient(i, c);
        }
    }
}

// LIGHT CACHE: LightSum at a tile's corner kept by its world position for the other tiles that share it (up to four on
// the ground, the walls and roofs along their edges). Exact: the lights NearLights leaves out of a primitive reach none
// of its corners, so a corner's sum is of the same lights in the same order whichever tile it is of, to the bit. Each
// entry of the lights' list it was summed with (gLightsGen); two places a position may take. One per core (LightCtx).
struct LightCacheEntry
{
    u32 mX, mY, mZ; // the position's bits
    u32 mGen;
    f32 mSum[3];
    u32 mPad;
};
const u32 kLightCacheSize = 4096;
LightCacheEntry gLightCache[kLightCacheSize]; // the main thread's

// What a core lights primitives with: the main thread's, and with the DRAW QUEUE each worker's, which light at the same
// time. Its counts only go up, each written by its core alone; the main thread adds what they gained to PROFILER's when
// the queue is empty (MergeLightCounts).
enum LightCount
{
    kCtxLitDraws,
    kCtxNearLights,
    kCtxLightTests,
    kCtxCornersLit,
    kCtxCornersCached,
    kCtxPrims, // the queue's primitives lit
    kCtxTimed, // of them, those timed for PROFILER
    kCtxCounts
};
struct alignas(64) LightCtx
{
    u16 mNear[256]; // NearLights: the lights that can reach the primitive being lit, in their order
    LightCacheEntry* mpCache;
    u32 mCounts[kCtxCounts];
    unsigned long long mTimedNs;
};
LightCtx gLightCtx[PortWorkers::kMaxParts]; // 0 the main thread's, 1 and 2 the workers'
// The main thread's: each core's counts at the last merge
u32 gMergedCounts[PortWorkers::kMaxParts][kCtxCounts];
unsigned long long gMergedNs[PortWorkers::kMaxParts];

// The lights binned by the cells of the map they can reach (a block, or more where they spread wider than 128), so that
// a primitive looks at those of its cells and not at all of them: a hundred lights at night, a thousand and more tiles a
// frame. Built again when the list changes (gLightsGen: reset, a light added or taken out), before the next primitive lit
// (PrepareLightTables).
// A light is in every cell its square of its radius (and NearLights' margin) touches, so it is among a primitive's if it
// can reach it at all; NearLights tests those as before and in the same order: the same lights, the same colours.
u32 gLightsGen = 1;
const u32 kFewLights = 12; // up to these all are tested: no grid
const s32 kGridMax = 128;  // cells across at most
struct NearGrid
{
    u32 mGen;
    f32 mX0, mY0, mInvCell;
    s32 mW, mH;
    std::vector<u32> mStart; // mW * mH + 1: each cell's first in mItems
    std::vector<u16> mItems; // the lights in each cell, in their order
    std::vector<s32> mSpan;  // each light's cells: x0, x1, y0, y1 (x0 > x1 for none)
};
NearGrid gNearGrid;

// A light's reach on each axis, a little past NearLights' test (sqrt 1.001 is 1.0005).
f32 GridReach(const LightInternal& light)
{
    return light.mRadius * 1.001f + 0.01f;
}

s32 GridCell(f32 v, f32 origin, f32 inv, s32 n)
{
    const f32 f = (v - origin) * inv;
    return f < 0.0f ? 0 : (f >= (f32)(n - 1) ? n - 1 : (s32)f);
}

void BuildNearGrid()
{
    NearGrid& g = gNearGrid;
    g.mGen = gLightsGen;
    PortProfile::Count(PortProfile::kLightGrids);
    f32 x0 = FLT_MAX, y0 = FLT_MAX, x1 = -FLT_MAX, y1 = -FLT_MAX;
    for (u32 j = 0; j < gNumLights; j++)
    {
        const LightInternal& light = gLights[j];
        if ((light.mFlags & 0x30000) != 0x10000)
        {
            continue;
        }
        const f32 r = GridReach(light);
        x0 = light.mX - r < x0 ? light.mX - r : x0;
        y0 = light.mY - r < y0 ? light.mY - r : y0;
        x1 = light.mX + r > x1 ? light.mX + r : x1;
        y1 = light.mY + r > y1 ? light.mY + r : y1;
    }
    if (x0 > x1)
    {
        g.mW = g.mH = 1;
        g.mX0 = g.mY0 = 0.0f;
        g.mInvCell = 1.0f;
        g.mStart.assign(2, 0);
        g.mItems.clear();
        return;
    }
    const f32 extent = (x1 - x0 > y1 - y0 ? x1 - x0 : y1 - y0);
    const f32 cell = extent > (f32)kGridMax ? extent / (f32)kGridMax : 1.0f;
    g.mX0 = x0, g.mY0 = y0;
    g.mInvCell = 1.0f / cell;
    g.mW = (s32)((x1 - x0) * g.mInvCell) + 1;
    g.mH = (s32)((y1 - y0) * g.mInvCell) + 1;
    g.mW = g.mW > kGridMax + 1 ? kGridMax + 1 : g.mW;
    g.mH = g.mH > kGridMax + 1 ? kGridMax + 1 : g.mH;
    const s32 cells = g.mW * g.mH;
    g.mStart.assign((size_t)cells + 1, 0);
    g.mSpan.resize((size_t)gNumLights * 4);
    for (u32 j = 0; j < gNumLights; j++)
    {
        const LightInternal& light = gLights[j];
        s32* pSpan = &g.mSpan[(size_t)j * 4];
        if ((light.mFlags & 0x30000) != 0x10000)
        {
            pSpan[0] = pSpan[2] = 1, pSpan[1] = pSpan[3] = 0;
            continue;
        }
        const f32 r = GridReach(light);
        pSpan[0] = GridCell(light.mX - r, g.mX0, g.mInvCell, g.mW);
        pSpan[1] = GridCell(light.mX + r, g.mX0, g.mInvCell, g.mW);
        pSpan[2] = GridCell(light.mY - r, g.mY0, g.mInvCell, g.mH);
        pSpan[3] = GridCell(light.mY + r, g.mY0, g.mInvCell, g.mH);
        for (s32 cy = pSpan[2]; cy <= pSpan[3]; cy++)
        {
            for (s32 cx = pSpan[0]; cx <= pSpan[1]; cx++)
            {
                g.mStart[(size_t)(cy * g.mW + cx) + 1]++;
            }
        }
    }
    for (s32 c = 0; c < cells; c++)
    {
        g.mStart[(size_t)c + 1] += g.mStart[(size_t)c];
    }
    g.mItems.resize(g.mStart[(size_t)cells]);
    std::vector<u32>& fill = g.mStart; // each cell's next free place, put back after
    for (u32 j = 0; j < gNumLights; j++)
    {
        const s32* pSpan = &g.mSpan[(size_t)j * 4];
        for (s32 cy = pSpan[2]; cy <= pSpan[3]; cy++)
        {
            for (s32 cx = pSpan[0]; cx <= pSpan[1]; cx++)
            {
                g.mItems[fill[(size_t)(cy * g.mW + cx)]++] = (u16)j;
            }
        }
    }
    // Each cell's start was moved to the next one's: shift back
    for (s32 c = cells; c > 0; c--)
    {
        fill[(size_t)c] = fill[(size_t)c - 1];
    }
    fill[0] = 0;
}

// The tables the lighting reads, brought up to date on the main thread before a primitive is lit there or handed to the
// queue: the queue's cores only read them, and nothing changes them while primitives wait (SyncDeferred first).
void PrepareLightTables()
{
    if (gNumLights > kFewLights && gNearGrid.mGen != gLightsGen)
    {
        BuildNearGrid();
    }
    if (gAmbientTabGen != gAmbientGen)
    {
        UpdateAmbientTab();
    }
}

// A corner's world position (pVerts[4..7] as RenderVerts is given them): all the lights and the occlusion read of it.
struct WorldPos
{
    f32 x, y, z;
};

// The lights that can reach a primitive, in their order, into ctx.mNear: those LightVertex skips at every corner are
// left out.
u32 NearLights(LightCtx& ctx, const WorldPos* pWorld, s32 count)
{
    f32 x0 = pWorld[0].x, x1 = x0, y0 = pWorld[0].y, y1 = y0, z0 = pWorld[0].z, z1 = z0;
    for (s32 i = 1; i < count; i++)
    {
        x0 = pWorld[i].x < x0 ? pWorld[i].x : x0;
        x1 = pWorld[i].x > x1 ? pWorld[i].x : x1;
        y0 = pWorld[i].y < y0 ? pWorld[i].y : y0;
        y1 = pWorld[i].y > y1 ? pWorld[i].y : y1;
        z0 = pWorld[i].z < z0 ? pWorld[i].z : z0;
        z1 = pWorld[i].z > z1 ? pWorld[i].z : z1;
    }
    // The lights to test, as bits: all, or those of the primitive's cells
    u32 bits[8] PORT_UNINITIALIZED;
    const u32 words = (gNumLights + 31) / 32;
    if (gNumLights <= kFewLights)
    {
        for (u32 w = 0; w < words; w++)
        {
            bits[w] = gNumLights - w * 32 >= 32 ? 0xFFFFFFFFu : (1u << (gNumLights - w * 32)) - 1;
        }
    }
    else
    {
        const NearGrid& g = gNearGrid; // up to date (PrepareLightTables)
        for (u32 w = 0; w < words; w++)
        {
            bits[w] = 0;
        }
        const s32 cx0 = GridCell(x0, g.mX0, g.mInvCell, g.mW), cx1 = GridCell(x1, g.mX0, g.mInvCell, g.mW);
        const s32 cy0 = GridCell(y0, g.mY0, g.mInvCell, g.mH), cy1 = GridCell(y1, g.mY0, g.mInvCell, g.mH);
        for (s32 cy = cy0; cy <= cy1; cy++)
        {
            for (s32 cx = cx0; cx <= cx1; cx++)
            {
                const size_t c = (size_t)(cy * g.mW + cx);
                for (u32 k = g.mStart[c]; k < g.mStart[c + 1]; k++)
                {
                    const u32 j = g.mItems[k];
                    bits[j >> 5] |= 1u << (j & 31);
                }
            }
        }
    }
    u32 n = 0;
    u32 tests = 0;
    for (u32 w = 0; w < words; w++)
    {
        for (u32 m = bits[w]; m; m &= m - 1)
        {
            const u32 j = w * 32 + (u32)__builtin_ctz(m);
            const LightInternal& light = gLights[j];
            if ((light.mFlags & 0x30000) != 0x10000)
            {
                continue;
            }
            tests++;
            // No corner is nearer on any axis; the margin covers rounding against LightVertex's own distance.
            const f32 dx = light.mX < x0 ? x0 - light.mX : (light.mX > x1 ? light.mX - x1 : 0.0f);
            const f32 dy = light.mY < y0 ? y0 - light.mY : (light.mY > y1 ? light.mY - y1 : 0.0f);
            const f32 dz = light.mZ < z0 ? z0 - light.mZ : (light.mZ > z1 ? light.mZ - z1 : 0.0f);
            if (dx * dx + dy * dy + dz * dz > light.mRadiusSquared * 1.001f)
            {
                continue;
            }
            ctx.mNear[n++] = (u16)j;
        }
    }
    ctx.mCounts[kCtxLightTests] += tests;
    return n;
}

// The share of a lit colour that ambient occlusion darkens: all of the ambient light and a little of the lights'.
const f32 kAoOfLights = 0.25f;

f32 AoShare(f32 ambient, f32 total)
{
    return total > 1.0f ? (ambient + kAoOfLights * (total - ambient)) / total : 1.0f;
}

// The lights' sum at a vertex, red, green and blue, the beams' capped: of the primitive's NearLights (numNear of them),
// each light that reaches it in their order.
void LightSum(const LightCtx& ctx, const WorldPos& vert, u32 numNear, bool smoke, f32* pSum)
{
    f32 lr = 0.0f, lg = 0.0f, lb = 0.0f;
    f32 sr = 0.0f, sg = 0.0f, sb = 0.0f;
    for (u32 k = 0; k < numNear; k++)
    {
        const LightInternal& light = gLights[ctx.mNear[k]];
        if ((light.mFlags & 0x30000) != 0x10000)
        {
            continue;
        }
        const f32 dx = vert.x - light.mX;
        const f32 dy = vert.y - light.mY;
        const f32 dz = vert.z - light.mZ;
        const f32 d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > light.mRadiusSquared)
        {
            continue;
        }
        const f32 dist = TableSqrt(d2);
        const f32 att = (light.mRadius - dist) * light.mInvRadius;
        if (att > 0.0f)
        {
            const bool spot = light.mBeam > 0.0f;
            const f32 k = light.mBrightness * (spot ? Beam(light, dx, dy) : att) * (smoke ? 1.0f : BelowCeiling(light, vert.z));
            (spot ? sr : lr) += light.mR * k;
            (spot ? sg : lg) += light.mG * k;
            (spot ? sb : lb) += light.mB * k;
        }
    }
    pSum[0] = lr + Cap(sr);
    pSum[1] = lg + Cap(sg);
    pSum[2] = lb + Cap(sb);
}

u32 Bits(f32 v)
{
    union { f32 f; u32 u; } b;
    b.f = v;
    return b.u;
}

void CachedLightSum(LightCtx& ctx, const WorldPos& vert, u32 numNear, f32* pSum)
{
    const u32 x = Bits(vert.x), y = Bits(vert.y), z = Bits(vert.z);
    u32 h = x * 0x9E3779B1u ^ y * 0x85EBCA77u ^ z * 0xC2B2AE3Du;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 13;
    LightCacheEntry* pFirst = &ctx.mpCache[h & (kLightCacheSize - 1)];
    LightCacheEntry* pOther = &ctx.mpCache[(h & (kLightCacheSize - 1)) ^ 1];
    for (LightCacheEntry* pEntry : {pFirst, pOther})
    {
        if (pEntry->mGen == gLightsGen && pEntry->mX == x && pEntry->mY == y && pEntry->mZ == z)
        {
            ctx.mCounts[kCtxCornersCached]++;
            pSum[0] = pEntry->mSum[0], pSum[1] = pEntry->mSum[1], pSum[2] = pEntry->mSum[2];
            return;
        }
    }
    LightSum(ctx, vert, numNear, false, pSum);
    // The first place unless it holds a sum of these lights and the other doesn't
    LightCacheEntry* pEntry = pFirst->mGen == gLightsGen && pOther->mGen != gLightsGen ? pOther : pFirst;
    pEntry->mX = x, pEntry->mY = y, pEntry->mZ = z;
    pEntry->mGen = gLightsGen;
    pEntry->mSum[0] = pSum[0], pEntry->mSum[1] = pSum[1], pEntry->mSum[2] = pSum[2];
}

// numNear: the primitive's NearLights. pAoShare, when given: AoShare of the result. smoke: a particle (FLAG_TINTED),
// which floats above the lights' ceilings and gets the smoke's own lights. cache: a tile's corner (LIGHT CACHE).
u32 LightVertex(LightCtx& ctx, const WorldPos& vert, u8 shade, u32 colour, u32 numNear, f32* pAoShare = NULL, bool smoke = false,
                bool cache = false)
{
    f32 sum[3] = {0.0f, 0.0f, 0.0f};
    if (numNear)
    {
        ctx.mCounts[kCtxCornersLit]++;
        if (cache && !smoke)
        {
            CachedLightSum(ctx, vert, numNear, sum);
        }
        else
        {
            LightSum(ctx, vert, numNear, smoke, sum);
        }
    }
    const f32 lr = sum[0], lg = sum[1], lb = sum[2];
    const f32 n = gShadeNorm[shade];
    const u32 cr = (colour >> 16) & 0xFF, cg = (colour >> 8) & 0xFF, cb = colour & 0xFF;
    // Rounded while the lights fade, so that it meets the unlit colour.
    const f32 round = gLightScale < 1.0f ? 0.5f : 0.0f;
    f32 r = n * cr * lr + gAmbientTab[0][cr] + round;
    f32 g = n * cg * lg + gAmbientTab[1][cg] + round;
    f32 b = n * cb * lb + gAmbientTab[2][cb] + round;
    const u32 ri = r > 255.0f ? 255 : (u32)r;
    const u32 gi = g > 255.0f ? 255 : (u32)g;
    const u32 bi = b > 255.0f ? 255 : (u32)b;
    if (pAoShare)
    {
        const f32 ambient = gAmbientTab[0][cr] + gAmbientTab[1][cg] + gAmbientTab[2][cb];
        const f32 total = (f32)(ri + gi + bi);
        *pAoShare = AoShare(ambient < total ? ambient : total, total);
    }
    return (colour & 0xFF000000u) | (ri << 16) | (gi << 8) | bi;
}

// D3D ARGB to the renderer's RGBA byte order.
u32 ArgbToRgba(u32 c)
{
    return ((c >> 16) & 0xFF) | (c & 0xFF00) | ((c & 0xFF) << 16) | (c & 0xFF000000u);
}

void Trace(const char* what, u32 flags, STexture* pTexture, const Vert* pVerts, s32 count, u32 colour)
{
    fprintf(stderr, "%s f=%05x tex=%u(%ux%u) c=%u", what, flags, pTexture ? pTexture->field_0_id : 0,
            pTexture ? pTexture->field_E_width : 0, pTexture ? pTexture->field_10_height : 0, colour);
    for (s32 i = 0; i < count; i++)
    {
        fprintf(stderr, " [%.3f %.3f %.6f d=%08x uv=%.3f %.3f]", pVerts[i].x, pVerts[i].y, pVerts[i].z, pVerts[i].diff,
                pVerts[i].u, pVerts[i].v);
    }
    fprintf(stderr, "\n");
}

const u32 FLAG_INTERNAL_BLIT = 0x80000000u;
// The port's sprite shadow (port/src/shadows.cpp): a quad with world positions in pVerts[4..7] and its blur
// radius in the red channel (texels * 32), drawn soft when the option is on.
const u32 FLAG_SOFT_SHADOW = 0x40000000u;
// The port's particles (port_DrawParticles), lit as the world's sprites but in their own colour: the vertex colour
// is a tint that the light, ambient included, multiplies, where the game's sprites take theirs from the texture.
const u32 FLAG_TINTED = 0x10000000u;

// Grows a sprite quad (corners in the order of increasing u, then v) by its blur radius plus a texel.
void ExpandShadow(Vert* pVerts)
{
    const f32 du = pVerts[1].u - pVerts[0].u;
    const f32 dv = pVerts[3].v - pVerts[0].v;
    if (du <= 0.0f || dv <= 0.0f)
    {
        return;
    }
    const f32 e = ((pVerts[0].diff >> 16) & 0xFF) / 32.0f + 1.0f;
    for (s32 k = 0; k < 8; k += 4)
    {
        const f32 ux = (pVerts[k + 1].x - pVerts[k].x) / du, uy = (pVerts[k + 1].y - pVerts[k].y) / du;
        const f32 vx = (pVerts[k + 3].x - pVerts[k].x) / dv, vy = (pVerts[k + 3].y - pVerts[k].y) / dv;
        for (s32 i = 0; i < 4; i++)
        {
            const f32 su = i == 1 || i == 2 ? e : -e;
            const f32 sv = i >= 2 ? e : -e;
            pVerts[k + i].x += su * ux + sv * vx;
            pVerts[k + i].y += su * uy + sv * vy;
        }
    }
    for (s32 i = 0; i < 4; i++)
    {
        pVerts[i].u += i == 1 || i == 2 ? e : -e;
        pVerts[i].v += i >= 2 ? e : -e;
    }
}

// What RenderVerts draws for PROFILER's counts: the game's entries set it while they draw.
s32 gDrawKind = PortProfile::kDrawOther;
// The HUD drawing (port_HudDraw): its quads are kDrawHud
bool gHudDrawing;

struct DrawKindScope
{
    explicit DrawKindScope(s32 kind) { gDrawKind = kind; }
    ~DrawKindScope() { gDrawKind = PortProfile::kDrawOther; }
};

// PROFILER: this tile's parts timed (DrawTileImpl)
bool gTileParts;

// A primitive between RenderVerts' parts: what its lighting (LightCorners) and its corners for the renderer (MakeCorners)
// need. Drawn at once on the main thread, or handed to the DRAW QUEUE, where the main thread alone writes it: the core
// that lights it only reads it, and writes its PrimOut.
struct Prim
{
    Vert* mpVerts; // its corners as RenderVerts leaves them: pVerts, or mVerts in the queue
    RTexture* mpTex;
    u32 mFlags;
    u32 mState;
    u32 mAlphaOne;
    f32 mScaleU, mScaleV;
    f32 mHeat; // gHeatLevel when it was given
    s32 mKind; // what it is, for the renderer
    s32 mCount;
    u8 mShade;
    bool mLit, mShadowLit, mPerPixel, mOccluded;
    bool mCache; // a tile's: its corners' sums from the LIGHT CACHE
    bool mTimed; // the queue's: its lighting timed for PROFILER
    bool mSubmitTimed; // the queue's: a tile whose parts PROFILER times, its batching too
    bool mPack; // the queue's: made ready for the batch by the core that lit it (the renderer's PackPolygon), not mOut
    Vert mVerts[4]; // the queue's copy of the corners
    WorldPos mWorld[4]; // their world positions, where lit, shadow lit or occluded (pVerts[4..7])
};

// What a primitive goes to the renderer as: its corners (MakeCorners), or made ready for the batch (PackPolygon)
union PrimOut
{
    RVertex mOut[4];
    alignas(8) unsigned char mPacked[IRenderer::kPackedPolygonMax];
};

// What LightCorners finds that MakeCorners needs
struct CornerLight
{
    u32 mDiff[4];  // the corners' colours with the lights
    u32 mUnlit[4]; // the colours before the lights (per pixel lighting)
    f32 mAo[4];    // the occlusion's shares
};

// The lights' colours at a primitive's corners (or a shadow's alpha by them), into out's diffuse colours: most of a lit
// tile's time, the work the queue's cores share. Reads the lights and their tables, which nothing changes while the queue
// holds primitives, and the primitive; writes to ctx and out alone.
void LightCorners(const Prim& p, LightCtx& ctx, CornerLight& out)
{
    const Vert* pVerts = p.mpVerts;
    const s32 count = p.mCount;
    const u8 shade = p.mShade;
    for (s32 i = 0; i < 4; i++)
    {
        out.mAo[i] = 1.0f;
    }
    for (s32 i = 0; i < count; i++)
    {
        out.mDiff[i] = pVerts[i].diff;
    }
    const bool near = p.mLit || (p.mShadowLit && !p.mPerPixel);
    const u32 numNear = near ? NearLights(ctx, p.mWorld, count) : 0;
    if (near)
    {
        ctx.mCounts[kCtxLitDraws]++;
        ctx.mCounts[kCtxNearLights] += numNear;
    }
    if (p.mLit)
    {
        for (s32 i = 0; i < count; i++)
        {
            out.mUnlit[i] = out.mDiff[i];
            if (p.mFlags & FLAG_TINTED)
            {
                const u32 light = LightVertex(ctx, p.mWorld[i], shade, 0xFFFFFFu, numNear, p.mOccluded ? &out.mAo[i] : NULL, true);
                u32 tinted = out.mUnlit[i] & 0xFF000000u;
                for (s32 k = 0; k < 24; k += 8)
                {
                    tinted |= (((out.mUnlit[i] >> k) & 0xFF) * ((light >> k) & 0xFF) / 255) << k;
                }
                out.mDiff[i] = tinted;
            }
            else
            {
                out.mDiff[i] =
                    LightVertex(ctx, p.mWorld[i], shade, out.mDiff[i], numNear, p.mOccluded ? &out.mAo[i] : NULL, false, p.mCache);
            }
        }
    }
    else if (p.mShadowLit)
    {
        // A shadow takes away the ambient light and half of the lights', so it fades in a lit pool but not in
        // the dark (per pixel in the shader).
        for (s32 i = 0; i < count; i++)
        {
            out.mUnlit[i] = 0xFFFFFFFFu;
            if (!p.mPerPixel)
            {
                const u32 l = LightVertex(ctx, p.mWorld[i], 255, 0xFFFFFFu, numNear);
                const f32 sum = (f32)(((l >> 16) & 0xFF) + ((l >> 8) & 0xFF) + (l & 0xFF));
                const f32 ratio = (gAmbient[0] + gAmbient[1] + gAmbient[2]) / (sum > 1.0f ? sum : 1.0f);
                const u32 a = (u32)((out.mDiff[i] >> 24) * (0.5f + 0.5f * (ratio < 1.0f ? ratio : 1.0f)));
                out.mDiff[i] = (out.mDiff[i] & 0xFFFFFFu) | (a << 24);
            }
        }
    }
}

// The renderer's corners of a primitive LightCorners lit, into pOut
void MakeCorners(const Prim& p, const CornerLight& light, RVertex* pOut)
{
    const Vert* pVerts = p.mpVerts;
    for (s32 i = 0; i < p.mCount; i++)
    {
        RVertex& rv = pOut[i];
        rv.x = pVerts[i].x;
        rv.y = pVerts[i].y;
        rv.rhw = pVerts[i].z;
        rv.rgba = ArgbToRgba(light.mDiff[i]) | p.mAlphaOne;
        rv.u = pVerts[i].u * p.mScaleU;
        rv.v = pVerts[i].v * p.mScaleV;
        if (p.mPerPixel)
        {
            rv.unlit = ArgbToRgba(light.mUnlit[i]);
            rv.shade = p.mShade / 255.0f;
            rv.lit = (p.mFlags & FLAG_TINTED) ? 2.0f : 1.0f;
        }
        else
        {
            rv.unlit = 0;
            rv.shade = 0.0f;
            rv.lit = 0.0f;
        }
        if (p.mPerPixel || p.mOccluded)
        {
            rv.wx = p.mWorld[i].x;
            rv.wy = p.mWorld[i].y;
            rv.wz = p.mWorld[i].z;
        }
        else
        {
            rv.wx = rv.wy = rv.wz = 0.0f;
        }
        rv.ao = p.mOccluded ? light.mAo[i] : 0.0f;
    }
}

// A primitive to the renderer: on the main thread, in the game's order.
void SubmitPrim(const Prim& p, const PrimOut& out)
{
    gRenderer->SetDrawKind(p.mKind);
    if (p.mPack)
    {
        // Packed only without heat (RenderVerts): no corners kept for AddHeat
        gRenderer->DrawPacked(out.mPacked, p.mCount);
    }
    else
    {
        gRenderer->DrawPolygon(out.mOut, p.mCount, p.mpTex, p.mState);
        if (p.mHeat > 0.0f)
        {
            RVertex tris[6] PORT_UNINITIALIZED;
            tris[0] = out.mOut[0], tris[1] = out.mOut[1], tris[2] = out.mOut[2];
            if (p.mCount == 4)
            {
                tris[3] = out.mOut[0], tris[4] = out.mOut[2], tris[5] = out.mOut[3];
            }
            gRenderer->AddHeat(tris, p.mCount == 4 ? 6 : 3, p.mpTex, p.mHeat);
        }
    }
    // The port's own draws and uploads after it (pictures, the minimap, the lamps) are none of the game's kinds.
    gRenderer->SetDrawKind(PortProfile::kDrawOther);
    gGlobals.mNumPolysDrawn += p.mCount - 2;
}

inline void CpuRelax()
{
#if defined(__arm__) || defined(__aarch64__)
    __asm__ __volatile__("yield");
#elif defined(__i386__) || defined(__x86_64__)
    __builtin_ia32_pause();
#endif
}

// DRAW QUEUE (MULTICORE): the map's tiles, sprites and shadows lit on three cores while the game goes on. A primitive is
// set up on the main thread as before, its texture uploaded if it has to be, and handed to the queue; the workers (and the
// main thread when it would wait) take the waiting ones in turn and light them (LightCorners and MakeCorners, most of a
// lit tile's time) and make them ready for the renderer's batch (its PackPolygon, where it has one), and the main thread
// hands the lit ones to the renderer in the game's order as they come (DrawPacked: the ready vertices copied in). Only between
// port_DrawQueueOpen and port_DrawQueueClose (the map's draw, port/src/draw_queue.hpp), and never past what reads or
// changes what the waiting ones need: before a draw of another kind, an upload, a texture freed, a change of the lights,
// the ambient or the occlusion, the queue is emptied (SyncDeferred). The game's vertices get what RenderVerts always left
// in them but the lit colours, which it doesn't read back. The same colours, order and draw calls as drawn at once.
// A slot's cache lines are written by one core each: its Prim by the main thread (4 lines with world positions, 3
// without), read by the core that lights it; then its mDone and PrimOut by that core (3 lines for a packed polygon), read
// by the main thread. kQueueSize slots, ~72 KB, so that the main thread finds a slot's lines in the caches when it comes
// round to it again, not in memory as after a lap of 1024 (~590 KB, about a frame's primitives). The cores keep up
// with the main thread (1.2's log: it waited 0.01 to 0.1 ms a frame for them), so few slots are ever taken.
const u32 kQueueSize = 128; // a power of 2
// The main thread hands the renderer a primitive kSubmitLag primitives after it handed it over (SubmitReady): by then a
// core has lit it, where a look at the last one's mDone would find it unlit and take its line from the core lighting it,
// which takes it back to write it (the queue emptied hands them all, SyncDeferred).
const u32 kSubmitLag = 2;

struct alignas(64) QueueSlot
{
    Prim mPrim;                         // the main thread's
    alignas(64) std::atomic<u32> mDone; // the core's: its sequence number + 1 once lit, its output in the same lines
    PrimOut mOut;
};
static_assert(sizeof(Prim) <= 256, "a queued primitive in 4 cache lines");

struct DrawQueue
{
    alignas(64) std::atomic<u32> mRecorded; // primitives handed to the queue, sequence numbers from 0 (wrapping)
    alignas(64) std::atomic<u32> mClaimed;  // of them, taken by a core to light
    alignas(64) QueueSlot* mpRing;          // kQueueSize, sequence number n in n % kQueueSize
    u32 mRecordedLocal; // the main thread's own copy of mRecorded
    u32 mSubmitted;     // handed to the renderer
    s32 mDepth;         // windows open
    bool mOn;           // MULTICORE, at the scene's start
    bool mPack;         // the renderer packs polygons (PackPolygon), at the scene's start
    bool mTried, mReady;
    u32 mTimeTurn;
    unsigned long long mWaitUs; // the main thread's wait for the cores since the last merge

    bool Ready();
    Prim& BeginRecord();
    void Publish();
    void SubmitReady(u32 lag);
    bool PullOne(LightCtx& ctx);
    void Sync();
};
DrawQueue gQueue;

bool Deferring()
{
    return gQueue.mDepth > 0 && gQueue.mOn;
}

// The ring and the workers' light caches, made at the first scene with MULTICORE on, and the workers started
bool DrawQueue::Ready()
{
    if (mReady || mTried)
    {
        return mReady;
    }
    mTried = true;
    if (PortWorkers::Count() < 1)
    {
        return false;
    }
    void* pRaw = malloc(sizeof(QueueSlot) * kQueueSize + 63);
    LightCacheEntry* pCaches = (LightCacheEntry*)calloc((size_t)kLightCacheSize * (PortWorkers::kMaxParts - 1), sizeof(LightCacheEntry));
    if (!pRaw || !pCaches)
    {
        free(pRaw);
        free(pCaches);
        return false;
    }
    mpRing = (QueueSlot*)(((uintptr_t)pRaw + 63) & ~(uintptr_t)63);
    for (u32 i = 0; i < kQueueSize; i++)
    {
        new (&mpRing[i]) QueueSlot();
        mpRing[i].mDone.store(0, std::memory_order_relaxed);
    }
    for (s32 c = 1; c < PortWorkers::kMaxParts; c++)
    {
        gLightCtx[c].mpCache = pCaches + (size_t)(c - 1) * kLightCacheSize;
    }
    mReady = true;
    return true;
}

// The place of the next primitive to hand over. The queue full (the cores behind, or one held up): what is lit goes to
// the renderer, the main thread lighting or waiting until a place frees.
Prim& DrawQueue::BeginRecord()
{
    if (mRecordedLocal - mSubmitted >= kQueueSize)
    {
        unsigned long long start = 0;
        for (;;)
        {
            SubmitReady(0);
            if (mRecordedLocal - mSubmitted < kQueueSize)
            {
                break;
            }
            if (!PullOne(gLightCtx[0]))
            {
                start = start ? start : PortWorkers::NowUs();
                CpuRelax();
            }
        }
        if (start)
        {
            mWaitUs += PortWorkers::NowUs() - start;
        }
    }
    return mpRing[mRecordedLocal & (kQueueSize - 1)].mPrim;
}

// The primitive filled at BeginRecord's place handed to the cores (then SubmitReady)
void DrawQueue::Publish()
{
    mRecordedLocal++;
    mRecorded.store(mRecordedLocal, std::memory_order_release);
    PortWorkers::Wake();
}

// What is lit by now to the renderer, in order, but for the last lag handed over
void DrawQueue::SubmitReady(u32 lag)
{
    while (mRecordedLocal - mSubmitted > lag)
    {
        QueueSlot& slot = mpRing[mSubmitted & (kQueueSize - 1)];
        if (slot.mDone.load(std::memory_order_acquire) != mSubmitted + 1)
        {
            return;
        }
        if (slot.mPrim.mSubmitTimed)
        {
            PortProfile::SampleScope sample(PortProfile::kSampledQueueSubmit, true);
            SubmitPrim(slot.mPrim, slot.mOut);
        }
        else
        {
            SubmitPrim(slot.mPrim, slot.mOut);
        }
        mSubmitted++;
    }
}

void LightQueued(const Prim& p, PrimOut& out, LightCtx& ctx)
{
    const unsigned long long start = p.mTimed ? PortWorkers::NowUs() : 0;
    CornerLight light PORT_UNINITIALIZED;
    LightCorners(p, ctx, light);
    if (p.mPack)
    {
        RVertex corners[4] PORT_UNINITIALIZED;
        MakeCorners(p, light, corners);
        gRenderer->PackPolygon(corners, p.mCount, p.mpTex, p.mState, out.mPacked);
    }
    else
    {
        MakeCorners(p, light, out.mOut);
    }
    ctx.mCounts[kCtxPrims]++;
    if (p.mTimed)
    {
        ctx.mTimedNs += (PortWorkers::NowUs() - start) * 1000;
        ctx.mCounts[kCtxTimed]++;
    }
}

// The next primitive no core has taken lit with ctx, by any core: whether there was one. The main thread's stores of it
// are seen once mRecorded is read past it; the renderer's thread sees the core's at mDone.
bool DrawQueue::PullOne(LightCtx& ctx)
{
    u32 seq = mClaimed.load(std::memory_order_relaxed);
    do
    {
        if (seq == mRecorded.load(std::memory_order_acquire))
        {
            return false;
        }
    } while (!mClaimed.compare_exchange_weak(seq, seq + 1, std::memory_order_relaxed, std::memory_order_relaxed));
    QueueSlot& slot = mpRing[seq & (kQueueSize - 1)];
    LightQueued(slot.mPrim, slot.mOut, ctx);
    slot.mDone.store(seq + 1, std::memory_order_release);
    return true;
}

// Every primitive waiting lit and handed to the renderer: the main thread lights those no core has taken, then waits for
// the cores' last ones.
void DrawQueue::Sync()
{
    while (PullOne(gLightCtx[0]))
    {
        SubmitReady(0);
    }
    SubmitReady(0);
    if (mSubmitted == mRecordedLocal)
    {
        return;
    }
    const unsigned long long start = PortWorkers::NowUs();
    do
    {
        CpuRelax();
        SubmitReady(0);
    } while (mSubmitted != mRecordedLocal);
    mWaitUs += PortWorkers::NowUs() - start;
}

// What waits in the queue drawn now: before anything that would come before it otherwise, or change what it needs.
inline void SyncDeferred()
{
    if (gQueue.mSubmitted != gQueue.mRecordedLocal)
    {
        gQueue.Sync();
    }
}

// The cores' counts gained since the last merge into PROFILER's, with the queue empty (its cores write none then).
void MergeLightCounts()
{
    for (s32 c = 0; c < PortWorkers::kMaxParts; c++)
    {
        const LightCtx& ctx = gLightCtx[c];
        u32 d[kCtxCounts];
        for (s32 i = 0; i < kCtxCounts; i++)
        {
            d[i] = ctx.mCounts[i] - gMergedCounts[c][i];
            gMergedCounts[c][i] = ctx.mCounts[i];
        }
        const unsigned long long ns = ctx.mTimedNs - gMergedNs[c];
        gMergedNs[c] = ctx.mTimedNs;
        PortProfile::Count(PortProfile::kLitDraws, d[kCtxLitDraws]);
        PortProfile::Count(PortProfile::kNearLights, d[kCtxNearLights]);
        PortProfile::Count(PortProfile::kLightTests, d[kCtxLightTests]);
        PortProfile::Count(PortProfile::kCornersLit, d[kCtxCornersLit]);
        PortProfile::Count(PortProfile::kCornersCached, d[kCtxCornersCached]);
        if (d[kCtxPrims])
        {
            PortProfile::QueueLit(c, d[kCtxPrims], ns, d[kCtxTimed]);
        }
    }
    if (gQueue.mWaitUs)
    {
        PortProfile::QueueWait(gQueue.mWaitUs * 1000);
        gQueue.mWaitUs = 0;
    }
}

// The workers' pull (PortWorkers::StartPulling)
bool QueuePull(void* pQueue, s32 worker)
{
    return static_cast<DrawQueue*>(pQueue)->PullOne(gLightCtx[worker]);
}

// Whether a draw with this texture would upload it (Resolve): the queue is emptied before, so that the upload comes after
// the draws before it, as drawn at once.
bool WouldUpload(STexture* pTexture, s32 variant)
{
    const TexData* pData = Data(pTexture);
    if (!pData)
    {
        return false;
    }
    if (pData->mImage)
    {
        variant = kOpaque;
    }
    if (pData->mMoved)
    {
        const RTexture* pFound = MovedFound(pTexture, pData, variant);
        return !pFound || gRenderer->TextureLost(pFound);
    }
    return !pData->mTex[variant] || pData->mEpoch != gTextureEpoch || pData->mDirty[variant] || gRenderer->TextureLost(pData->mTex[variant]);
}

// pOwn: a texture of the port's own instead of pTexture, its UVs normalised.
void RenderVerts(u32 flags, STexture* pTexture, Vert* pVerts, s32 count, u32 baseColour, RTexture* pOwn = NULL)
{
    // MAIN MENU's NEW frontend: its pages, drawn for 640 across, moved into the wider frame (port_SetDrawOffset): on a
    // copy, the caller's vertices may be drawn again.
    Vert moved[4];
    if (gDrawOffsetX != 0.0f && !(flags & FLAG_INTERNAL_BLIT) && count >= 3 && count <= 4)
    {
        for (s32 i = 0; i < count; i++)
        {
            moved[i] = pVerts[i];
            moved[i].x += gDrawOffsetX;
        }
        pVerts = moved;
    }
    const bool trace = gTraceScene && gSceneCount == gTraceScene;
    // DRAW QUEUE: the game's tiles, sprites and shadows; the port's own draws and the blits at once
    bool queue = Deferring() && !pOwn && !(flags & FLAG_INTERNAL_BLIT) &&
                 (gDrawKind == PortProfile::kDrawTile || gDrawKind == PortProfile::kDrawQuad) && !trace && !gCmd.Enabled();
    PortProfile::SampleSplit parts(gTileParts);
    parts.Next(queue ? PortProfile::kSampledQueueSetup : PortProfile::kSampledTileSetup);
    if (trace)
    {
        Trace("draw", flags, pTexture, pVerts, count, baseColour);
    }
    if (count < 3 || count > 4 || pVerts[0].z <= 0.0f || !gRenderer)
    {
        return;
    }
    const bool softShadow = (flags & FLAG_SOFT_SHADOW) && count == 4 && gRenderer->Options().mSoftShadows;
    if (softShadow)
    {
        ExpandShadow(pVerts);
    }
    // As the original: skip primitives entirely outside the gbh_SetWindow rectangle.
    f32 minX = pVerts[0].x, maxX = minX, minY = pVerts[0].y, maxY = minY;
    for (s32 i = 1; i < count; i++)
    {
        minX = pVerts[i].x < minX ? pVerts[i].x : minX;
        maxX = pVerts[i].x > maxX ? pVerts[i].x : maxX;
        minY = pVerts[i].y < minY ? pVerts[i].y : minY;
        maxY = pVerts[i].y > maxY ? pVerts[i].y : maxY;
    }
    if (!(flags & FLAG_INTERNAL_BLIT) && (minX > gWindow[2] || maxX < gWindow[0] || minY > gWindow[3] || maxY < gWindow[1]))
    {
        return;
    }
    if (flags & FLAG_FIT_TO_TEXTURE)
    {
        flags |= FLAG_NO_FILTER;
    }
    const bool fullAmbient = gAmbient[0] == 255.0f && gAmbient[1] == 255.0f && gAmbient[2] == 255.0f;
    // Particles take the lights even at full ambient, where the smoke's own are the only ones (port_AddSmokeLight).
    const bool lit = (flags & FLAG_LIGHTING) && (!fullAmbient || ((flags & FLAG_TINTED) && gNumLights));
    const bool shadowLit = softShadow && !fullAmbient;
    const bool perPixel = (lit || shadowLit) && gRenderer->Options().mPerPixelLighting;
    // Ambient occlusion needs world positions: those of FLAG_LIGHTING draws, and the game's tiles and sprites at NOON.
    const bool occluded = gAoStrength > 0.0f && ((flags & FLAG_LIGHTING) || pVerts == gpGameVerts[0] || pVerts == gpGameVerts[1]) &&
                          !softShadow && !(flags & FLAG_INTERNAL_BLIT);
    // Per pixel lighting takes the renderer's lights as they are when drawn: at once.
    queue = queue && !perPixel;
    if (!queue)
    {
        SyncDeferred();
    }
    Prim local PORT_UNINITIALIZED;
    Prim& p = queue ? gQueue.BeginRecord() : local;
    p.mKind = softShadow ? PortProfile::kDrawShadow : gDrawKind;
    const s32 variant = (flags & (FLAG_BLEND_ADD | FLAG_BLEND_ALPHA | FLAG_COLOUR_KEY)) ? kAlpha : kOpaque;
    if (queue && !pOwn && pTexture && WouldUpload(pTexture, variant))
    {
        SyncDeferred();
    }

    // What is drawn, before the texture's first upload: the Vita puts the tiles' in its atlas.
    gRenderer->SetDrawKind(p.mKind);
    RTexture* pTex = pOwn;
    if (!pTex && pTexture)
    {
        pTex = Resolve(pTexture, variant);
    }
    const f32 texW = pTexture && pTexture->field_E_width ? (f32)pTexture->field_E_width : 1.0f;
    const f32 texH = pTexture && pTexture->field_10_height ? (f32)pTexture->field_10_height : 1.0f;
    const bool image = pOwn || (pTexture && Data(pTexture) && Data(pTexture)->mImage);
    const f32 slotScale = image ? 1.0f : 1.0f / (f32)SlotSize((s32)texW, (s32)texH);
    const f32 scaleU = image ? 1.0f / texW : slotScale;
    const f32 scaleV = image ? 1.0f / texH : slotScale;

    if (flags & FLAG_FIT_TO_TEXTURE)
    {
        // The original's quad: (x0, y0) .. (x0 + w - 0.001, y0 + h - 0.001), UVs 0 .. w - 0.001.
        const f32 x1 = pVerts[0].x + texW - 0.001f;
        const f32 y1 = pVerts[0].y + texH - 0.001f;
        const f32 u1 = texW - 0.001f;
        const f32 v1 = texH - 0.001f;
        pVerts[1].x = x1;
        pVerts[1].y = pVerts[0].y;
        pVerts[2].x = x1;
        pVerts[2].y = y1;
        pVerts[3].x = pVerts[0].x;
        pVerts[3].y = y1;
        pVerts[1].z = pVerts[2].z = pVerts[3].z = pVerts[0].z;
        pVerts[0].u = 0.0f;
        pVerts[0].v = 0.0f;
        pVerts[1].u = u1;
        pVerts[1].v = 0.0f;
        pVerts[2].u = u1;
        pVerts[2].v = v1;
        pVerts[3].u = 0.0f;
        pVerts[3].v = v1;
    }
    for (s32 i = 0; i < count; i++)
    {
        pVerts[i].w = pVerts[i].z;
        pVerts[i].spec = 0;
    }

    const u8 shade = (u8)baseColour;
    if (!(flags & FLAG_VERTEX_DIFFUSE))
    {
        const u32 diffuse = shade | (shade << 8) | (shade << 16) | 0xFF000000u;
        for (s32 i = 0; i < count; i++)
        {
            pVerts[i].diff = diffuse;
        }
    }
    if (lit || (shadowLit && !perPixel))
    {
        PrepareLightTables();
    }
    if (perPixel && gLightsDirty)
    {
        UploadLights();
    }

    // As the original: additive is ONE/ONE, the colour key and alpha flags both use alpha blending
    // with the (filtered) texture alpha times the vertex alpha. No alpha test.
    u32 state = 0;
    if (flags & FLAG_BLEND_ADD)
    {
        state |= RS_BLEND_ADD;
    }
    else if (flags & (FLAG_BLEND_ALPHA | FLAG_COLOUR_KEY))
    {
        state |= RS_BLEND_ALPHA;
    }
    if (!(flags & FLAG_NO_FILTER))
    {
        state |= RS_FILTER_LINEAR;
    }
    if (flags & FLAG_INTERNAL_BLIT)
    {
        state |= RS_PIXEL_EXACT;
    }
    if (softShadow)
    {
        state |= RS_SHADOW;
    }
    // ONE STATE FOR THE TILES
    const bool blendOpaque = kOneTileState && gDrawKind == PortProfile::kDrawTile && !pOwn && !softShadow &&
                             !(flags & (FLAG_BLEND_ADD | FLAG_BLEND_ALPHA | FLAG_COLOUR_KEY | FLAG_INTERNAL_BLIT));
    if (blendOpaque)
    {
        state |= RS_BLEND_ALPHA;
    }

    p.mpVerts = pVerts;
    p.mpTex = pTex;
    p.mFlags = flags;
    p.mState = state;
    p.mAlphaOne = blendOpaque ? 0xFF000000u : 0u;
    p.mScaleU = scaleU;
    p.mScaleV = scaleV;
    p.mHeat = gHeatLevel;
    p.mCount = count;
    p.mShade = shade;
    p.mLit = lit;
    p.mShadowLit = shadowLit;
    p.mPerPixel = perPixel;
    p.mOccluded = occluded;
    p.mCache = gDrawKind == PortProfile::kDrawTile;
    p.mSubmitTimed = false;
    p.mPack = false;
    if (lit || shadowLit || occluded)
    {
        for (s32 i = 0; i < count; i++)
        {
            p.mWorld[i].x = pVerts[i + 4].x;
            p.mWorld[i].y = pVerts[i + 4].y;
            p.mWorld[i].z = pVerts[i + 4].z;
        }
    }
    if (queue)
    {
        parts.Next(PortProfile::kSampledQueueHandOver);
        // The corners copied: the game fills its arrays again for the next draw
        memcpy(p.mVerts, pVerts, sizeof(Vert) * count);
        p.mpVerts = p.mVerts;
        p.mTimed = PortProfile::gOn && ++gQueue.mTimeTurn % PortProfile::kSampleEvery == 0;
        p.mSubmitTimed = gTileParts;
        // Heat goes to the renderer with the corners themselves (SubmitPrim's AddHeat)
        p.mPack = gQueue.mPack && p.mHeat <= 0.0f;
        gRenderer->SetDrawKind(PortProfile::kDrawOther);
        gQueue.Publish();
        parts.Stop();
        gQueue.SubmitReady(kSubmitLag);
        return;
    }

    parts.Next(PortProfile::kSampledTileLights);
    CornerLight light PORT_UNINITIALIZED;
    LightCorners(p, gLightCtx[0], light);
    // Drawn at once: the game's vertices with their lit colours, as ever (LogPrim, the trace)
    for (s32 i = 0; i < count; i++)
    {
        pVerts[i].diff = light.mDiff[i];
    }
    parts.Next(PortProfile::kSampledTileSubmit);
    LogPrim(pVerts, count, state, pTexture, (flags & FLAG_INTERNAL_BLIT) != 0);
    PrimOut out PORT_UNINITIALIZED;
    MakeCorners(p, light, out.mOut);
    if (trace)
    {
        fprintf(stderr, "  -> amb=%.1f lights=%u state=%x diff=%08x %08x %08x %08x\n", gAmbient[0], gNumLights, state, pVerts[0].diff,
                pVerts[1].diff, pVerts[2].diff, count > 3 ? pVerts[3].diff : 0);
    }
    SubmitPrim(p, out);
}

void DrawColouredQuad(f32 l, f32 t, f32 r, f32 b, u32 argb)
{
    if (!gRenderer)
    {
        return;
    }
    SyncDeferred();
    RVertex v[6];
    l += gDrawOffsetX;
    r += gDrawOffsetX;
    const f32 xs[6] = {l, r, r, l, r, l};
    const f32 ys[6] = {t, t, b, t, b, b};
    for (int i = 0; i < 6; i++)
    {
        v[i].x = xs[i];
        v[i].y = ys[i];
        v[i].rhw = 1.0f;
        v[i].rgba = ArgbToRgba(argb);
        v[i].u = v[i].v = 0.0f;
        v[i].wx = v[i].wy = v[i].wz = 0.0f;
        v[i].unlit = 0;
        v[i].shade = 0.0f;
        v[i].lit = 0.0f;
        v[i].ao = 0.0f;
    }
    gRenderer->DrawTriangles(v, 6, 0, 0);
}
} // namespace

GBH_EXPORT void GTA2_CC ConvertColourBank(void*)
{
}

GBH_EXPORT s32 GTA2_CC DrawLine(s32, s32 a2, s32, s32 a4, s32)
{
    return abs(a4 - a2);
}

GBH_EXPORT void GTA2_CC SetShadeTableA(s32, s32, s32, s32, s32)
{
}

GBH_EXPORT s32* GTA2_CC MakeScreenTable(s32 value, s32 elementSize, u32 size)
{
    if (size > sizeof(gScreenTable) / sizeof(gScreenTable[0]))
    {
        size = sizeof(gScreenTable) / sizeof(gScreenTable[0]);
    }
    s32* p = gScreenTable;
    for (u32 i = 0; i < size; i++)
    {
        *p++ = value;
        value += elementSize;
    }
    return p;
}

GBH_EXPORT u32 GTA2_CC gbh_InitDLL(SVideo* pVideo)
{
    InitGlobals();
    InitSqrtTable();
    InitShadeTable();
    gLightCtx[0].mpCache = gLightCache;
#if defined(__i386__) || defined(_M_IX86)
    // As DMA's d3ddll: x87 single precision, rounding down, for the whole process (game code included).
    const char* pFpu = getenv("GTA2GL_KEEP_FPU");
    if (!pFpu || !atoi(pFpu))
    {
        unsigned short cw;
        __asm__ __volatile__("fnstcw %0" : "=m"(cw));
        cw = (unsigned short)((cw & ~0x0F00) | 0x0400);
        __asm__ __volatile__("fldcw %0" : : "m"(cw));
    }
#endif
    const char* pTrace = getenv("GTA2GL_TRACE");
    gTraceScene = pTrace ? (u32)atoi(pTrace) : 0;
    GLVideoHeader* pHeader = (GLVideoHeader*)pVideo;
    if (!pHeader || pHeader->mMagic != kGLVideoMagic)
    {
        gRenderer = 0;
        return 0;
    }
    gRenderer = pHeader->mRenderer;
    gFlipCounter = pHeader->mFlipCounter;
    gAoResend = gpAoCells != NULL;
    gCmd.Init("gl");
    return 1;
}

// The renderer was made again on a new context: the occlusion grid it had goes to it again.
void port_GbhContextRestored()
{
    gAoResend = gpAoCells != NULL;
}

GBH_EXPORT void GTA2_CC gbh_CloseDLL()
{
}

GBH_EXPORT s32 GTA2_CC gbh_Init(s32)
{
    return 0;
}

GBH_EXPORT void GTA2_CC gbh_CloseScreen(SVideo*)
{
}

GBH_EXPORT void GTA2_CC gbh_BeginLevel()
{
}

GBH_EXPORT void GTA2_CC gbh_EndLevel()
{
}

GBH_EXPORT void GTA2_CC gbh_SetBeginSceneCB(void*)
{
}

GBH_EXPORT void GTA2_CC gbh_BeginScene()
{
    SyncDeferred();
    gGlobals.mNumPolysDrawn = 0;
    gSceneCount++;
    SyncOptions();
    // MULTICORE, for the whole scene. Not with per pixel lighting, whose lit draws are drawn at once (the renderer's lights
    // as they are then): each would empty the queue.
    gQueue.mOn = PortSettings::Multicore() && !(gRenderer && gRenderer->Options().mPerPixelLighting) && gQueue.Ready();
    // The cores make the lit primitives ready for the renderer's batch too, where it can (PackPolygon)
    const s32 packBytes = gRenderer ? gRenderer->PackedPolygonBytes() : 0;
    gQueue.mPack = packBytes > 0 && packBytes <= IRenderer::kPackedPolygonMax;
#if defined(__i386__)
    if (gTraceScene && gSceneCount == gTraceScene)
    {
        unsigned short cw;
        __asm__ __volatile__("fnstcw %0" : "=m"(cw));
        fprintf(stderr, "scene %u fpu cw %04x\n", gSceneCount, cw);
    }
#endif
    if (gRenderer)
    {
        if (gAoResend)
        {
            gAoResend = false;
            gRenderer->SetOcclusion(gpAoCells, gAoSize[0], gAoSize[1], gAoSize[2], gAoStrength);
        }
        gRenderer->BeginScene();
    }
}

void (*gPortSceneOverlay)();

GBH_EXPORT void GTA2_CC gbh_EndScene()
{
    SyncDeferred();
    if (gRenderer)
    {
        if (gPortSceneOverlay)
        {
            gPortSceneOverlay(); // the touch controls, over the frontend's frames and the game's
        }
        gRenderer->EndScene();
        gGlobals.mNumBatchFlushes = gRenderer->GetDrawCallCount();
        PortProfile::Count(PortProfile::kLights, gNumLights);
        EvictTextures();
    }
    MergeLightCounts();
}

// DRAW QUEUE: from the first Open to the last Close (the map's draw, port/src/draw_queue.hpp) the game's tiles, sprites and
// shadows may wait in the queue, all drawn by the end.
void port_DrawQueueOpen()
{
    if (gQueue.mDepth++ == 0 && gQueue.mOn)
    {
        PortWorkers::StartPulling(QueuePull, &gQueue);
    }
}

void port_DrawQueueClose()
{
    if (gQueue.mDepth > 0 && --gQueue.mDepth == 0)
    {
        SyncDeferred();
        MergeLightCounts();
    }
}

// The HUD drawn (Hud::DrawGui): its quads are kDrawHud, for PROFILER's counts and the Vita's HUD COPIES
void port_HudDraw(bool on)
{
    gHudDrawing = on;
}

GBH_EXPORT u32* GTA2_CC gbh_GetGlobals()
{
    return (u32*)&gGlobals;
}

GBH_EXPORT s32 GTA2_CC gbh_GetUsedCache(s32)
{
    return 0;
}

GBH_EXPORT s32 GTA2_CC gbh_SetColourDepth()
{
    return 1;
}

GBH_EXPORT s32 GTA2_CC gbh_SetCamera(f32 minX, f32 minY, f32 maxX, f32 maxY)
{
    gLightArea[0] = minX, gLightArea[1] = minY, gLightArea[2] = maxX + 1.0f, gLightArea[3] = maxY + 1.0f;
    gLightAreaSet = true;
    return 0;
}

// What is drawn from now on, but the blits, dx further right: MAIN MENU's NEW frontend pages, laid out for 640
// across, in the middle of a wider frame (port/src/frontend_art.cpp). 0 for none.
void port_SetDrawOffset(f32 dx)
{
    gDrawOffsetX = dx;
}

GBH_EXPORT void GTA2_CC gbh_SetWindow(f32 left, f32 top, f32 right, f32 bottom)
{
    gWindow[0] = left;
    gWindow[1] = top;
    gWindow[2] = right;
    gWindow[3] = bottom;
}

GBH_EXPORT u32 GTA2_CC gbh_ConvertColour(u8 r, u8 g, u8 b)
{
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
}

GBH_EXPORT u32 GTA2_CC gbh_Convert16BitGraphic(s32, u32, u16*, s32)
{
    return 0;
}

GBH_EXPORT u32 GTA2_CC gbh_RegisterPalette(s32 palId, u32* pData)
{
    if (palId < 0 || palId >= 16384 || !pData)
    {
        return 0;
    }
    // Entries are stored in columns: entry i of a palette is 64 dwords after entry i - 1.
    u32* p = pData;
    for (s32 i = 0; i < 256; i++, p += 64)
    {
        if (i == 0)
        {
            *p = 0;
        }
        else if (*p == 0)
        {
            *p = 0x10000;
        }
    }
    PalEntry* pPal = gPals[palId];
    if (!pPal)
    {
        pPal = new PalEntry();
        gPals[palId] = pPal;
    }
    p = pData;
    for (s32 i = 0; i < 256; i++, p += 64)
    {
        pPal->mRaw[i] = *p & 0xFFFFFF;
        pPal->m565[i] = To565(*p);
        pPal->m565[i + 256] = pPal->m565[i];
    }
    ConvertPalette(pPal);
    return palId;
}

GBH_EXPORT void GTA2_CC gbh_FreePalette(s32 palId)
{
    // MOVED TEXTURES keyed by its address, another palette's next
    if (!gMoved.empty() && palId >= 0 && palId < 16384 && gPals[palId])
    {
        RetireMoved();
    }
    if (palId >= 0 && palId < 16384)
    {
        delete gPals[palId];
        gPals[palId] = 0;
    }
}

GBH_EXPORT STexture* GTA2_CC gbh_LockTexture(STexture* pTexture)
{
    pTexture->field_8_locked_pixels_ptr = pTexture->field_14_original_pixel_data_ptr;
    pTexture->field_13_flags |= 1;
    pTexture->field_6_pal_size = 256;
    return pTexture;
}

GBH_EXPORT STexture* GTA2_CC gbh_UnlockTexture(STexture* pTexture)
{
    pTexture->field_6_pal_size = 0;
    pTexture->field_8_locked_pixels_ptr = 0;
    pTexture->field_13_flags &= 0xFE;
    TexData* pData = Data(pTexture);
    if (pData)
    {
        pData->mDirty[kOpaque] = pData->mDirty[kAlpha] = true;
    }
    return pTexture;
}

GBH_EXPORT void GTA2_CC gbh_AssignPalette(STexture* pTexture, s32 palId)
{
    const bool needUnlock = !(pTexture->field_13_flags & 1);
    if (needUnlock)
    {
        gbh_LockTexture(pTexture);
    }
    PalEntry* pPal = (palId >= 0 && palId < 16384) ? gPals[palId] : 0;
    pTexture->field_18_pPaltData = pPal ? pPal->m565 : 0;
    pTexture->field_12_bPalIsValid = pPal ? 1 : 0;
    if (needUnlock)
    {
        gbh_UnlockTexture(pTexture);
    }
}

GBH_EXPORT STexture* GTA2_CC gbh_RegisterTexture(s32 width, s32 height, u8* pData, s32 palId, char)
{
    STexture* pTexture = NewTexture(width, height, pData);
    if (pTexture)
    {
        PalEntry* pPal = (palId >= 0 && palId < 16384) ? gPals[palId] : 0;
        pTexture->field_18_pPaltData = pPal ? pPal->m565 : 0;
        pTexture->field_12_bPalIsValid = pPal ? 1 : 0;
    }
    return pTexture;
}

GBH_EXPORT void GTA2_CC gbh_FreeTexture(STexture* pTexture)
{
    if (!pTexture)
    {
        return;
    }
    SyncDeferred();
    TexData* pData = Data(pTexture);
    if (pData)
    {
        for (int v = 0; v < 2; v++)
        {
            // A moved texture's are MOVED TEXTURES' own
            if (gRenderer && pData->mTex[v] && !pData->mMoved)
            {
                gRenderer->FreeTexture(pData->mTex[v]);
            }
        }
        Unlist(pData);
        delete pData;
    }
    free(pTexture);
}

GBH_EXPORT void GTA2_CC gbh_ResetLights()
{
    SyncDeferred();
    gNumLights = 0;
    gLightsDirty = true;
    gLightsGen++;
}

GBH_EXPORT s32 GTA2_CC gbh_AddLight(SLight* pLight)
{
    SyncDeferred();
    gLightAdded = gNumLights < 256;
    if (!gLightAdded)
    {
        return 0;
    }
    const u32 idx = gNumLights++;
    gLightsDirty = true;
    gLightsGen++;
    LightInternal& l = gLights[idx];
    const f32 k = 1.0f / 255.0f;
    l.mFlags = pLight->field_0;
    l.mBrightness = (pLight->field_0 & 0xFF) * k * gLightScale;
    l.mX = pLight->field_4_x;
    l.mY = pLight->field_8_y;
    l.mZ = pLight->field_C_z;
    l.mR = ((pLight->field_10_colour >> 16) & 0xFF) * k;
    l.mG = ((pLight->field_10_colour >> 8) & 0xFF) * k;
    l.mB = (pLight->field_10_colour & 0xFF) * k;
    l.mRadius = ((pLight->field_0 >> 8) & 0xFF) * k * 8.0f;
    l.mRadiusSquared = l.mRadius * l.mRadius;
    l.mInvRadius = l.mRadius > 0.0f ? 1.0f / l.mRadius : 0.0f;
    l.mDx = l.mDy = l.mWidth = l.mBeam = 0.0f;
    l.mCeiling = 1e6f;
    // The game submits the lights of 8 to 12 blocks around the walk; a sprite may stick out of it by a block or two.
    const f32 kMargin = 2.0f;
    const f32 dx = l.mX < gLightArea[0] ? gLightArea[0] - l.mX : (l.mX > gLightArea[2] ? l.mX - gLightArea[2] : 0.0f);
    const f32 dy = l.mY < gLightArea[1] ? gLightArea[1] - l.mY : (l.mY > gLightArea[3] ? l.mY - gLightArea[3] : 0.0f);
    const f32 reach = l.mRadius + kMargin;
    if (gLightAreaSet && dx * dx + dy * dy > reach * reach)
    {
        gNumLights--;
        gLightAdded = false;
        return 0;
    }
    return idx * 0x2C;
}

// The port's lamps, near the ground: the last light added lights little more than half a block above it (not
// a bridge over a car), and becomes a beam along (dx, dy) when width > 0, its range the light's radius.
void port_LampLight(f32 dx, f32 dy, f32 width)
{
    SyncDeferred();
    if (gLightAdded)
    {
        LightInternal& l = gLights[gNumLights - 1];
        l.mCeiling = l.mZ + 0.5f;
        if (width > 0.0f)
        {
            l.mDx = dx, l.mDy = dy, l.mWidth = width, l.mBeam = 1.0f;
        }
        gLightsGen++; // the light changed
    }
}

GBH_EXPORT void GTA2_CC gbh_SetAmbient(f32 ambient)
{
    SyncDeferred();
    gAmbient[0] = gAmbient[1] = gAmbient[2] = ambient * 255.0f;
    gLightsDirty = true;
    gAmbientGen++;
}

// The map's solid blocks (port/src/ambient_occlusion.cpp), width x height x depth bytes, x fastest, 255 solid;
// strength is how much of the ambient light the most occluded surfaces lose. NULL blocks only set the strength.
void port_SetOcclusion(const u8* pCells, s32 width, s32 height, s32 depth, f32 strength)
{
    SyncDeferred();
    gAoStrength = strength;
    if (pCells)
    {
        gpAoCells = pCells;
        gAoSize[0] = width, gAoSize[1] = height, gAoSize[2] = depth;
    }
    if (gRenderer)
    {
        gRenderer->SetOcclusion(pCells, width, height, depth, strength);
    }
}

// The game's tile and sprite vertex arrays, for ambient occlusion without LIGHTING's flag.
void port_SetGameVerts(const void* pTileVerts, const void* pSpriteVerts)
{
    gpGameVerts[0] = pTileVerts;
    gpGameVerts[1] = pSpriteVerts;
}

// The level's ambient light in colour, and the scale of the lights added after it.
void port_SetAmbient(f32 r, f32 g, f32 b, f32 lights)
{
    SyncDeferred();
    gAmbient[0] = r * 255.0f;
    gAmbient[1] = g * 255.0f;
    gAmbient[2] = b * 255.0f;
    gLightScale = lights;
    gLightsDirty = true;
    gAmbientGen++;
}

// The heat of the sprite about to be drawn (port/src/heat_haze.cpp): above 0, flames that go into the heat mask.
void port_HeatLevel(f32 level)
{
    gHeatLevel = level;
}

// Whether lit draws take their light per pixel (FIRE SMOKE trims its particles' quads only then).
bool port_PerPixelLighting()
{
    return gRenderer && gRenderer->Options().mPerPixelLighting;
}

// FIRE SMOKE's lights (port/src/lights.cpp's SmokeLights), for the particles only: kept at their brightness
// whatever the DAY-NIGHT CYCLE's fade of the lights, and with a ceiling no world surface is under.
void port_AddSmokeLight(SLight* pLight)
{
    gbh_AddLight(pLight);
    if (gLightAdded)
    {
        LightInternal& l = gLights[gNumLights - 1];
        l.mBrightness = (pLight->field_0 & 0xFF) / 255.0f;
        l.mCeiling = kSmokeOnly;
        gLightsGen++; // the light changed
    }
}

// The last frame's smoke lights out of the list (the game resets its own only when it has LIGHTING).
void port_ClearSmokeLights()
{
    // Most calls find none: the queue goes on
    bool any = false;
    for (u32 i = 0; i < gNumLights && !any; i++)
    {
        any = gLights[i].mCeiling == kSmokeOnly;
    }
    if (!any)
    {
        return;
    }
    SyncDeferred();
    u32 kept = 0;
    for (u32 i = 0; i < gNumLights; i++)
    {
        if (gLights[i].mCeiling != kSmokeOnly)
        {
            gLights[kept++] = gLights[i];
        }
    }
    gLightsDirty = gLightsDirty || kept != gNumLights;
    gLightsGen += kept != gNumLights ? 1 : 0;
    gNumLights = kept;
}

// HEAT HAZE (port/src/heat_haze.cpp) over the flames drawn so far.
void port_Haze(f32 texel, f32 worldX, f32 worldY, f32 time, f32 amplitude, f32 ripple, f32 speed, f32 rise)
{
    SyncDeferred();
    if (gRenderer)
    {
        const RHazeParams params = {texel, worldX, worldY, time, amplitude, ripple, speed, rise};
        gRenderer->DrawHaze(params);
    }
}

// TWIN STICK's reticle (port/src/twin_stick.cpp): an aged bronze ring round a red lamp, shaded as the HUD's sprites
// (lit from the top left), size pixels wide at (x, y).
void port_DrawReticle(f32 x, f32 y, f32 size, f32 alpha)
{
    static RTexture* spTex;
    static IRenderer* spOwner;
    if (!gRenderer)
    {
        return;
    }
    SyncDeferred();
    const s32 n = 32;
    if (spOwner != gRenderer)
    {
        u32 pixels[n * n];
        const f32 lx = -0.55f, ly = -0.55f, lz = 0.63f; // the light
        for (s32 i = 0; i < n * n; i++)
        {
            const f32 dx = i % n + 0.5f - n / 2, dy = i / n + 0.5f - n / 2;
            const f32 r = sqrtf(dx * dx + dy * dy) + 1e-4f;
            const bool lamp = r < 6.0f;
            // Half round profiles: the lamp's radius 2.2, the ring's 1.4 about radius 11; t the normal's tilt.
            const f32 t = lamp ? r / 2.2f : (r - 11.0f) / 1.4f;
            const f32 a = 0.85f * fminf(fmaxf((lamp ? 2.2f - r : 1.4f - fabsf(r - 11.0f)) + 0.5f, 0.0f), 1.0f);
            const f32 tc = fminf(fabsf(t), 1.0f) * (t < 0 ? -1.0f : 1.0f);
            const f32 nx = dx / r * tc, ny = dy / r * tc, nz = sqrtf(1.0f - tc * tc);
            const f32 diffuse = fmaxf(nx * lx + ny * ly + nz * lz, 0.0f);
            const f32 spec = powf(fmaxf((nx * lx + ny * ly + nz * (lz + 1.0f)) / sqrtf(lx * lx + ly * ly + (lz + 1) * (lz + 1)), 0.0f), 24.0f);
            const f32 base[3] = {lamp ? 230.0f : 105.0f, lamp ? 40.0f : 78.0f, lamp ? 25.0f : 45.0f};
            u32 c = static_cast<u32>(a * 255.0f) << 24;
            for (s32 k = 0; k < 3; k++)
            {
                c |= static_cast<u32>(fminf(base[k] * (0.25f + 0.85f * diffuse) + 200.0f * spec, 255.0f)) << (8 * k);
            }
            pixels[i] = c;
        }
        spTex = gRenderer->CreateTexture();
        gRenderer->UploadTexture(spTex, n, n, pixels, RMIP_ALPHA);
        spOwner = gRenderer;
    }
    const u32 rgba = 0xFFFFFFu | (static_cast<u32>(fminf(fmaxf(alpha, 0.0f), 1.0f) * 255.0f) << 24);
    const f32 h = size / 2;
    const f32 corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    RVertex v[4] = {};
    for (s32 i = 0; i < 4; i++)
    {
        v[i].x = x + h * corners[i][0];
        v[i].y = y + h * corners[i][1];
        v[i].rhw = 1.0f;
        v[i].rgba = rgba;
        v[i].u = corners[i][0] > 0 ? 1.0f : 0.0f;
        v[i].v = corners[i][1] > 0 ? 1.0f : 0.0f;
    }
    const RVertex tris[6] = {v[0], v[1], v[2], v[0], v[2], v[3]};
    gRenderer->DrawTriangles(tris, 6, spTex, RS_BLEND_ALPHA | RS_FILTER_LINEAR);
}

// Triangles from x, y, u, v in pXyuv and a colour (bytes r, g, b, a) per vertex, in batches of whole triangles.
static void DrawXyuv(RTexture* pTex, u32 state, const f32* pXyuv, const u32* pColours, s32 count)
{
    const s32 kBatch = 96;
    RVertex v[kBatch];
    for (s32 start = 0; start < count; start += kBatch)
    {
        const s32 n = count - start < kBatch ? count - start : kBatch;
        memset(v, 0, sizeof(v[0]) * n);
        for (s32 i = 0; i < n; i++)
        {
            const f32* p = &pXyuv[(start + i) * 4];
            v[i].x = p[0] + gDrawOffsetX;
            v[i].y = p[1];
            v[i].u = p[2];
            v[i].v = p[3];
            v[i].rhw = 1.0f;
            v[i].rgba = pColours[start + i];
        }
        gRenderer->DrawTriangles(v, n, pTex, state);
    }
}

namespace
{
// The port's own pictures: first those of port/src/welcome.cpp, port/src/prompts.cpp and port/src/touch_controls.cpp
// (port_DrawPicture), then MAIN MENU's NEW frontend's (port/src/frontend_art.cpp, freed apart: port_FreeMenuPictures),
// then the MINIMAP's (port_DrawMinimap, two per PortMinimap slot, one per scale). A texture is uploaded from its
// pixels the first time and again when their version changes.
const s32 kNumPictures = 7;
const s32 kNumMenuPictures = 24;
const s32 kNumMinimapTextures = 80;
const s32 kFirstMinimapTexture = kNumPictures + kNumMenuPictures;
RTexture* gPictures[kFirstMinimapTexture + kNumMinimapTextures];
u32 gPictureVersions[kFirstMinimapTexture + kNumMinimapTextures];
IRenderer* gPicturesOwner;

RTexture* Picture(s32 i, s32 width, s32 height, const u32* pRgba, u32 version)
{
    if (gPicturesOwner != gRenderer)
    {
        memset(gPictures, 0, sizeof(gPictures));
        gPicturesOwner = gRenderer;
    }
    if (pRgba && (!gPictures[i] || gPictureVersions[i] != version))
    {
        if (!gPictures[i])
        {
            gPictures[i] = gRenderer->CreateTexture();
        }
        gRenderer->UploadTexture(gPictures[i], width, height, pRgba, RMIP_ALPHA);
        gPictureVersions[i] = version;
    }
    return gPictures[i];
}
} // namespace

// Triangles with a colour (bytes r, g, b, a) per vertex and x, y, u, v from pXyuv, of a picture uploaded from
// pRgba (RGBA8, top row first) the first time, or with no texture for slot -1; none without pixels. Nearest: texels
// copied as they are, for a picture at a whole multiple of its size on whole pixels.
void port_DrawPicture(s32 slot, s32 width, s32 height, const u32* pRgba, const f32* pXyuv, const u32* pColours, s32 count, bool nearest)
{
    if (!gRenderer || slot >= kFirstMinimapTexture)
    {
        return;
    }
    SyncDeferred();
    RTexture* pTex = slot >= 0 ? Picture(slot, width, height, pRgba, 0) : NULL;
    if (slot < 0 || pTex)
    {
        DrawXyuv(pTex, RS_BLEND_ALPHA | (nearest ? RS_PIXEL_EXACT | RS_TEXELS : RS_FILTER_LINEAR), pXyuv, pColours, count);
    }
}

static void FreePictures(s32 first, s32 end)
{
    SyncDeferred();
    for (s32 i = first; i < end && gRenderer == gPicturesOwner && gRenderer; i++)
    {
        if (gPictures[i])
        {
            gRenderer->FreeTexture(gPictures[i]);
        }
        gPictures[i] = NULL;
    }
}

void port_FreePictures()
{
    FreePictures(0, kNumPictures);
}

void port_FreeMenuPictures()
{
    FreePictures(kNumPictures, kFirstMinimapTexture);
}

// Whether port_DrawPicture has the slot's texture: false before its first upload, and after the renderer lost it.
bool port_HasPicture(s32 slot)
{
    return slot >= 0 && slot < kFirstMinimapTexture && gRenderer && gPicturesOwner == gRenderer && gPictures[slot] &&
           !gRenderer->TextureLost(gPictures[slot]);
}

static bool gMinimapAdd;

// Triangles as port_DrawPicture's, of a minimap texture uploaded again when its version changes.
void port_DrawMinimap(s32 slot, s32 width, s32 height, const u32* pRgba, u32 version, const f32* pXyuv, const u32* pColours, s32 count)
{
    if (!gRenderer || slot >= kNumMinimapTextures || count <= 0)
    {
        return;
    }
    SyncDeferred();
    RTexture* pTex = slot >= 0 ? Picture(kFirstMinimapTexture + slot, width, height, pRgba, version) : NULL;
    if (slot < 0 || pTex)
    {
        DrawXyuv(pTex, (gMinimapAdd ? RS_BLEND_ADD : RS_BLEND_ALPHA) | RS_FILTER_LINEAR, pXyuv, pColours, count);
    }
}

// A minimap texture uploaded ahead of its first drawing, with nothing drawn.
void port_ReadyMinimap(s32 slot, s32 width, s32 height, const u32* pRgba, u32 version)
{
    if (!gRenderer || slot < 0 || slot >= kNumMinimapTextures)
    {
        return;
    }
    SyncDeferred();
    Picture(kFirstMinimapTexture + slot, width, height, pRgba, version);
}

// What the minimap draws next adds to the screen (glows) instead of covering it.
void port_AddMinimap(bool add)
{
    gMinimapAdd = add;
}

// What the minimap draws next is clipped to that rectangle (left, top, right, bottom), or with NULL not at all.
void port_ClipMinimap(const f32* pRect)
{
    SyncDeferred();
    if (gRenderer)
    {
        if (pRect)
        {
            gRenderer->SetClipRect(pRect[0], pRect[1], pRect[2], pRect[3]);
        }
        else
        {
            gRenderer->SetClipRect(0, 0, FLT_MAX, FLT_MAX);
        }
    }
}

namespace
{
// The port's particle textures (port/src/fire_smoke.cpp's smoke and embers, port/src/gun_fx.cpp's casings), by slot.
const s32 kNumParticleTextures = 3;
RTexture* gParticleTextures[kNumParticleTextures];
u32 gParticleVersions[kNumParticleTextures];
IRenderer* gParticleTexturesOwner;
} // namespace

// Quads of a particle texture uploaded from pRgba (RGBA8, top row first) the first time and again when its version
// changes: per quad, four corners of
// x, y (screen), u, v and the world position x, y, z in blocks; a colour (ARGB) each. Alpha blended in that colour,
// lit as the world's sprites are (FLAG_TINTED), or additive and unlit.
void port_DrawParticles(s32 slot, s32 width, s32 height, const u32* pRgba, u32 version, const f32* pCorners, const u32* pColours,
                        s32 count, bool additive)
{
    if (!gRenderer || slot < 0 || slot >= kNumParticleTextures)
    {
        return;
    }
    SyncDeferred();
    if (gParticleTexturesOwner != gRenderer)
    {
        memset(gParticleTextures, 0, sizeof(gParticleTextures));
        gParticleTexturesOwner = gRenderer;
    }
    if (!gParticleTextures[slot] || gParticleVersions[slot] != version)
    {
        if (!gParticleTextures[slot])
        {
            gParticleTextures[slot] = gRenderer->CreateTexture();
        }
        gRenderer->UploadTexture(gParticleTextures[slot], width, height, pRgba, RMIP_ALPHA);
        gParticleVersions[slot] = version;
    }
    const u32 flags = FLAG_VERTEX_DIFFUSE | (additive ? FLAG_BLEND_ADD : FLAG_BLEND_ALPHA | FLAG_LIGHTING | FLAG_TINTED);
    DrawKindScope kind(PortProfile::kDrawSmoke);
    for (s32 q = 0; q < count; q++)
    {
        Vert v[8] = {};
        for (s32 i = 0; i < 4; i++)
        {
            const f32* c = &pCorners[(q * 4 + i) * 7];
            v[i].x = c[0];
            v[i].y = c[1];
            v[i].z = 1.0f;
            v[i].diff = pColours[q];
            v[i].u = c[2];
            v[i].v = c[3];
            v[i + 4].x = c[4];
            v[i + 4].y = c[5];
            v[i + 4].z = c[6];
        }
        RenderVerts(flags, NULL, v, 4, 255, gParticleTextures[slot]);
    }
}

namespace
{
// A lamp pool's texture: a headlight's Beam (range 1.2 blocks, width 0.06, brightness 110), capped at kSpotCap and
// over it, along u from 0.2 blocks behind the lamp to its range ahead, across v 1.1 blocks either side.
const s32 kLampTexSize = 64;
const f32 kLampRange = 1.2f;
const f32 kLampBehind = 0.2f;
const f32 kLampSide = 1.1f;
const f32 kLampBrightness = 110.0f / 255.0f;
// A car's two headlights are one pool at their middle (port/src/lights.cpp): their beams summed and capped at kSpotCap,
// as the per pixel lighting adds them, over a quad as much wider each side as half their distance apart. Some 60% of two
// pools' pixels. The traffic's headlights are 10 to 30 of a sprite's 64 pixels a block apart (a trace of Downtown's, the
// lamps always side by side): kLampPairs shapes 6 pixels apart from 12, the nearest's lamps 1.5 pixels off at most.
const s32 kLampPairs = 4;
const f32 kLampPairFirst = 12.0f / 64;
const f32 kLampPairStep = 6.0f / 64;
const s32 kLampShapes = 1 + kLampPairs;
// The pool drawn as the octagon round the texture's lit texels (and the one each side that filtering reaches), not its
// whole quad: its edges the lines of 8 directions, 45 degrees apart, touching them. A quarter less to fill, the same
// pixels lit (1.3's log: the pools up to 2 million pixels a frame of the frame's 4.9 at night with x8 people).
const s32 kLampHullSides = 8;
// A pool's shape: 0 one lamp's, then the pairs'
struct LampShape
{
    RTexture* mTexture;
    f32 mSpacing; // the lamps' distance apart, 0 for one
    f32 mSide;    // the quad's half width, in a headlight's frame (port_LampPoolCorners scales it to the lamp's range)
    f32 mHull[kLampHullSides][2];
};
LampShape gLampShapes[kLampShapes];
IRenderer* gLampTextureOwner;

void MakeLampTexture(LampShape& shape)
{
    LightInternal light = {};
    light.mRadius = kLampRange;
    light.mDx = 1.0f;
    light.mWidth = 0.06f;
    const f32 half = shape.mSpacing * 0.5f;
    std::vector<u32> pixels((size_t)kLampTexSize * kLampTexSize);
    for (s32 y = 0; y < kLampTexSize; y++)
    {
        for (s32 x = 0; x < kLampTexSize; x++)
        {
            const f32 along = -kLampBehind + (kLampRange + kLampBehind) * (x + 0.5f) / kLampTexSize;
            const f32 across = shape.mSide * (2.0f * (y + 0.5f) / kLampTexSize - 1.0f);
            const bool edge = x == 0 || y == 0 || x == kLampTexSize - 1 || y == kLampTexSize - 1;
            f32 beams = 0.0f;
            if (!edge)
            {
                beams = half > 0.0f ? Beam(light, along, across - half) + Beam(light, along, across + half) : Beam(light, along, across);
            }
            const f32 value = Cap(kLampBrightness * beams) / kSpotCap;
            const u32 grey = (u32)(value * 255.0f + 0.5f);
            pixels[(size_t)y * kLampTexSize + x] = grey | grey << 8 | grey << 16 | 0xFF000000u;
        }
    }
    gRenderer->UploadTexture(shape.mTexture, kLampTexSize, kLampTexSize, &pixels[0], RMIP_NONE);
    // Each direction's farthest corner of a lit texel grown by one, in UVs: its edge's line
    f32 reach[kLampHullSides];
    f32 dir[kLampHullSides][2];
    for (s32 k = 0; k < kLampHullSides; k++)
    {
        const f32 a = 6.2831853f * k / kLampHullSides;
        dir[k][0] = cosf(a);
        dir[k][1] = sinf(a);
        reach[k] = -1e9f;
    }
    for (s32 y = 0; y < kLampTexSize; y++)
    {
        for (s32 x = 0; x < kLampTexSize; x++)
        {
            if (!(pixels[(size_t)y * kLampTexSize + x] & 0xFF))
            {
                continue;
            }
            for (s32 cy = y - 1; cy <= y + 2; cy += 3)
            {
                for (s32 cx = x - 1; cx <= x + 2; cx += 3)
                {
                    const f32 u = (f32)(cx < 0 ? 0 : (cx > kLampTexSize ? kLampTexSize : cx)) / kLampTexSize;
                    const f32 v = (f32)(cy < 0 ? 0 : (cy > kLampTexSize ? kLampTexSize : cy)) / kLampTexSize;
                    for (s32 k = 0; k < kLampHullSides; k++)
                    {
                        const f32 d = u * dir[k][0] + v * dir[k][1];
                        reach[k] = d > reach[k] ? d : reach[k];
                    }
                }
            }
        }
    }
    // The corners: each two neighbouring lines' meeting, on the quad's edges or inside
    for (s32 k = 0; k < kLampHullSides; k++)
    {
        const s32 n = (k + 1) % kLampHullSides;
        const f32 det = dir[k][0] * dir[n][1] - dir[k][1] * dir[n][0];
        f32 u = (reach[k] * dir[n][1] - reach[n] * dir[k][1]) / det;
        f32 v = (dir[k][0] * reach[n] - dir[n][0] * reach[k]) / det;
        shape.mHull[k][0] = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
        shape.mHull[k][1] = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }
}

// The shapes' spacings and sides, before any texture (port_LampPoolCorners needs them first)
struct LampShapesInit
{
    LampShapesInit()
    {
        for (s32 i = 0; i < kLampShapes; i++)
        {
            gLampShapes[i].mSpacing = i ? kLampPairFirst + kLampPairStep * (i - 1) : 0.0f;
            gLampShapes[i].mSide = kLampSide + gLampShapes[i].mSpacing * 0.5f;
        }
    }
} gLampShapesInit;
} // namespace

// The pool shape (port_LampPoolCorners, port_DrawLampPool) of a lamp, 0, or of two side by side, spacing blocks apart in
// a headlight's frame (a lamp of range r: its distance apart times 1.2 / r).
s32 port_LampShape(f32 spacing)
{
    if (spacing <= 0.0f)
    {
        return 0;
    }
    const s32 i = (s32)((spacing - kLampPairFirst) / kLampPairStep + 0.5f);
    return 1 + (i < 0 ? 0 : (i >= kLampPairs ? kLampPairs - 1 : i));
}

// A lamp's pool of light on what is drawn under it, for lamps without per pixel lighting (the Vita's CAR HEADLIGHTS and
// brake lights, port/src/lights.cpp): pXyw, the corners of LampPoolCorners as the screen's x, y and 1 / depth; the
// lamp's colour times its brightness over a headlight's; its shape (port_LampShape). What is drawn is lit as the ambient
// light and this lamp's would light it (LightVertex), the more so the darker the ambient, in one pass or two of
// RS_BLEND_LIGHT.
void port_DrawLampPool(const f32* pXyw, f32 r, f32 g, f32 b, s32 shapeIdx)
{
    if (!gRenderer || (gAmbient[0] == 255.0f && gAmbient[1] == 255.0f && gAmbient[2] == 255.0f))
    {
        return;
    }
    SyncDeferred();
    if (gLampTextureOwner != gRenderer)
    {
        gLampTextureOwner = gRenderer;
        for (s32 i = 0; i < kLampShapes; i++)
        {
            gLampShapes[i].mTexture = gRenderer->CreateTexture();
            MakeLampTexture(gLampShapes[i]);
        }
    }
    const LampShape& shape = gLampShapes[shapeIdx < 0 || shapeIdx >= kLampShapes ? 0 : shapeIdx];
    // At the texture's brightest: the ambient light a times 1 + light / a.
    const f32 colour[3] = {r, g, b};
    f32 more[3];
    f32 most = 0.0f;
    for (s32 c = 0; c < 3; c++)
    {
        const f32 a = (gAmbient[c] > 8.0f ? gAmbient[c] : 8.0f) / 255.0f;
        more[c] = kSpotCap * colour[c] * gLightScale / a;
        most = more[c] > most ? more[c] : most;
    }
    if (most < 1.0f / 255.0f)
    {
        return;
    }
    // Two passes for more than twice: (1 + s)^2 = 1 + more.
    const s32 passes = most > 1.0f ? 2 : 1;
    u32 rgba = 0xFF000000u;
    for (s32 c = 0; c < 3; c++)
    {
        f32 s = passes == 1 ? more[c] : sqrtf(1.0f + more[c]) - 1.0f;
        s = s > 1.0f ? 1.0f : s;
        rgba |= (u32)(s * 255.0f + 0.5f) << (8 * c);
    }
    // A hull corner's place: the quad's corners' (behind left 0, ahead left 1, ahead right 2, behind right 3) at its UVs,
    // x, y and 1 / depth each a sum of theirs (the quad a parallelogram, all of it at its lamp's depth)
    RVertex hull[kLampHullSides];
    for (s32 k = 0; k < kLampHullSides; k++)
    {
        const f32 u = shape.mHull[k][0], v = shape.mHull[k][1];
        RVertex& h = hull[k];
        memset(&h, 0, sizeof(h));
        f32 pOut3[3];
        for (s32 c = 0; c < 3; c++)
        {
            pOut3[c] = pXyw[c] + u * (pXyw[3 + c] - pXyw[c]) + v * (pXyw[9 + c] - pXyw[c]);
        }
        h.x = pOut3[0];
        h.y = pOut3[1];
        h.rhw = pOut3[2];
        h.rgba = rgba;
        h.u = u;
        h.v = v;
    }
    const s32 fan = (kLampHullSides - 2) * 3;
    RVertex tris[(kLampHullSides - 2) * 3 * 2];
    for (s32 i = 0; i < fan; i++)
    {
        const s32 t = i / 3, j = i % 3;
        tris[i] = hull[j == 0 ? 0 : t + j];
    }
    if (passes == 2)
    {
        memcpy(&tris[fan], &tris[0], sizeof(RVertex) * fan);
    }
    gRenderer->SetDrawKind(PortProfile::kDrawLamp);
    gRenderer->DrawTriangles(tris, fan * passes, shape.mTexture, RS_BLEND_LIGHT | RS_FILTER_LINEAR);
    gRenderer->SetDrawKind(PortProfile::kDrawOther);
}

// The world corners of a lamp's pool (port_DrawLampPool) at (x, y), shining along (dx, dy) for range blocks, of its shape
// (port_LampShape): x, y each, behind it on the left, ahead on the left, ahead on the right, behind on the right.
void port_LampPoolCorners(f32 x, f32 y, f32 dx, f32 dy, f32 range, s32 shapeIdx, f32* pCorners)
{
    const f32 k = range / kLampRange;
    const f32 side = gLampShapes[shapeIdx < 0 || shapeIdx >= kLampShapes ? 0 : shapeIdx].mSide;
    const f32 along[4] = {-kLampBehind, kLampRange, kLampRange, -kLampBehind};
    const f32 across[4] = {-side, -side, side, side};
    for (s32 i = 0; i < 4; i++)
    {
        pCorners[i * 2] = x + k * (along[i] * dx - across[i] * dy);
        pCorners[i * 2 + 1] = y + k * (along[i] * dy + across[i] * dx);
    }
}

GBH_EXPORT void GTA2_CC gbh_DrawQuad(s32 flags, STexture* pTexture, Vert* pVerts, s32 baseColour)
{
    LogCall("DrawQuad", flags, pTexture, baseColour);
    PORT_PROFILE_SAMPLED(kQuads);
    DrawKindScope kind(gHudDrawing ? PortProfile::kDrawHud : PortProfile::kDrawQuad);
    RenderVerts((u32)flags, pTexture, pVerts, 4, (u32)baseColour & 0xFF);
}

GBH_EXPORT void GTA2_CC gbh_DrawTriangle(s32 flags, STexture* pTexture, Vert* pVerts, s32 diffuseColour)
{
    LogCall("DrawTriangle", flags, pTexture, diffuseColour);
    PORT_PROFILE_SAMPLED(kQuads);
    DrawKindScope kind(gHudDrawing ? PortProfile::kDrawHud : PortProfile::kDrawQuad);
    RenderVerts((u32)flags, pTexture, pVerts, 3, (u32)diffuseColour & 0xFF);
}

static s32 DrawTileImpl(u32 flags, STexture* pTexture, Vert* pData, s32 diffuseColour);

GBH_EXPORT s32 GTA2_CC gbh_DrawTilePart(u32 flags, STexture* pTexture, Vert* pData, s32 diffuseColour)
{
    LogCall("DrawTilePart", flags, pTexture, diffuseColour);
    return DrawTileImpl(flags, pTexture, pData, diffuseColour);
}

static s32 DrawTileImpl(u32 flags, STexture* pTexture, Vert* pData, s32 diffuseColour)
{
    // PROFILER: one tile in 8 timed whole, and another its parts (RenderVerts)
    static u32 sTileTurn;
    const u32 turn = ++sTileTurn % PortProfile::kSampleEvery;
    PortProfile::SampleScope sample(PortProfile::kSampledTiles, turn == 0);
    gTileParts = PortProfile::gOn && turn == PortProfile::kSampleEvery / 2;
    u32 drawFlags = flags;
    if (!(flags & FLAG_TILE_UV))
    {
        // Half texel inset against bleeding at the tile edges.
        pData[0].u = 0.5f;
        pData[0].v = 0.5f;
        pData[1].u = 63.499901f;
        pData[1].v = 0.5f;
        pData[2].u = 63.499901f;
        pData[2].v = 63.499901f;
        pData[3].u = 0.5f;
        pData[3].v = 63.499901f;
    }

    // Rotation in 90 degree steps (0x40 is a 180 degree turn, done as two flips), then the flips (8: u, 0x10: v):
    // corner i takes the UVs of corner pRot[i ^ flip].
    static const u8 kRot[4][4] = {{0, 1, 2, 3}, {3, 0, 1, 2}, {0, 1, 2, 3}, {1, 2, 3, 0}};
    const u8* pRot = kRot[(flags & 0x60) >> 5];
    if ((flags & 0x60) == 0x40)
    {
        drawFlags = flags ^ 0x18;
    }
    const u32 flip = (drawFlags & 8 ? 1 : 0) ^ (drawFlags & 0x10 ? 3 : 0);
    const f32 us[4] = {pData[0].u, pData[1].u, pData[2].u, pData[3].u};
    const f32 vs[4] = {pData[0].v, pData[1].v, pData[2].v, pData[3].v};
    for (int i = 0; i < 4; i++)
    {
        const u32 k = pRot[i ^ flip];
        pData[i].u = us[k];
        pData[i].v = vs[k];
    }

    DrawKindScope kind(PortProfile::kDrawTile);
    RenderVerts(drawFlags, pTexture, pData, 4, (u32)diffuseColour & 0xFF);
    gTileParts = false;
    return 0;
}

GBH_EXPORT void GTA2_CC gbh_DrawQuadClipped(s32, s32, s32, s32, s32)
{
}

GBH_EXPORT s32 GTA2_CC gbh_DrawFlatRect(Vert* pVerts, s32 colour)
{
    LogCall("DrawFlatRect", 0, 0, colour);
    if (!pVerts)
    {
        return 0;
    }
    // As the original: untextured, no blending, colour as given.
    DrawColouredQuad(pVerts[0].x, pVerts[0].y, pVerts[2].x, pVerts[2].y, (u32)colour);
    return 0;
}

// A no-op in DMA's d3ddll.dll as well.
GBH_EXPORT void GTA2_CC gbh_Plot(f32, f32, s32, s32)
{
}

GBH_EXPORT s32 GTA2_CC gbh_PrintBitmap(s32, s32)
{
    return 0;
}

GBH_EXPORT s32 GTA2_CC gbh_BlitBuffer(s32, s32, s32, s32, s32, s32)
{
    return 0;
}

GBH_EXPORT s32 GTA2_CC gbh_InitImageTable(s32 tableSize)
{
    if (tableSize < 0)
    {
        return -1;
    }
    gImages.assign(tableSize, ImageEntry());
    for (size_t i = 0; i < gImages.size(); i++)
    {
        memset(&gImages[i], 0, sizeof(ImageEntry));
    }
    return 0;
}

GBH_EXPORT s32 GTA2_CC gbh_FreeImageTable()
{
    for (size_t i = 0; i < gImages.size(); i++)
    {
        if (gImages[i].mLoaded)
        {
            gbh_FreeTexture(gImages[i].mTexture);
        }
    }
    gImages.clear();
    return 0;
}

// The buffer is a whole TGA file (type 2, 16 bpp X1R5G5B5); the game frees it right after the call.
GBH_EXPORT s32 GTA2_CC gbh_LoadImage(SImage* pImage)
{
    s32 slot = -1;
    for (size_t i = 0; i < gImages.size(); i++)
    {
        if (!gImages[i].mLoaded)
        {
            slot = (s32)i;
            break;
        }
    }
    if (slot < 0)
    {
        return -1;
    }
    if (!pImage || pImage->field_1_cmap_type || pImage->field_2_image_type != 2 || pImage->field_10_bpp != 16)
    {
        return -2;
    }
    const s32 w = pImage->field_C_width;
    const s32 h = pImage->field_E_height;
    STexture* pTexture = NewTexture(w, h, 0);
    if (!pTexture)
    {
        return -3;
    }
    TexData* pData = Data(pTexture);
    pData->mImage = true;
    pData->mPixels.resize((size_t)w * h);
    const u16* src = (const u16*)((const u8*)pImage + offsetof(SImage, field_12) + pImage->field_0_id_len);
    const bool topDown = (pImage->field_11_descriptor & 0x20) != 0;
    for (s32 y = 0; y < h; y++)
    {
        const u16* row = src + (size_t)(topDown ? y : (h - 1 - y)) * w;
        u32* dst = &pData->mPixels[(size_t)y * w];
        for (s32 x = 0; x < w; x++)
        {
            const u32 p = row[x];
            // Green goes 5 -> 6 bits by a shift, as the original's 555 to 565 conversion.
            const u32 r = (p >> 10) & 31, g = ((p >> 5) & 31) << 1, b = p & 31;
            dst[x] = ((r << 3) | (r >> 2)) | (((g << 2) | (g >> 4)) << 8) | (((b << 3) | (b >> 2)) << 16) | 0xFF000000u;
        }
    }
    gImages[slot].mLoaded = 1;
    gImages[slot].mWidth = w;
    gImages[slot].mHeight = h;
    gImages[slot].mTexture = pTexture;
    return slot;
}

GBH_EXPORT s32 GTA2_CC gbh_BlitImage(s32 imageIndex, s32 srcLeft, s32 srcTop, s32 srcRight, s32 srcBottom, s32 dstX, s32 dstY)
{
    LogCall("BlitImage", imageIndex, 0, 0);
    if (imageIndex < 0 || imageIndex >= (s32)gImages.size() || !gImages[imageIndex].mLoaded)
    {
        return -1;
    }
    const ImageEntry& img = gImages[imageIndex];
    if (srcLeft < 0 || srcTop < 0 || srcRight <= srcLeft || srcBottom <= srcTop || srcRight > (s32)img.mWidth ||
        srcBottom > (s32)img.mHeight)
    {
        return -2;
    }
    Vert verts[4];
    memset(verts, 0, sizeof(verts));
    const f32 w = (f32)(srcRight - srcLeft);
    const f32 h = (f32)(srcBottom - srcTop);
    const f32 xs[4] = {0, w, w, 0};
    const f32 ys[4] = {0, 0, h, h};
    for (int i = 0; i < 4; i++)
    {
        verts[i].x = dstX + xs[i];
        verts[i].y = dstY + ys[i];
        verts[i].z = 1.0f;
        verts[i].w = 1.0f;
        verts[i].u = srcLeft + xs[i];
        verts[i].v = srcTop + ys[i];
    }
    // The original does a DirectDraw Blt here: an exact copy.
    RenderVerts(FLAG_NO_FILTER | FLAG_INTERNAL_BLIT, img.mTexture, verts, 4, 255);
    return 0;
}

GBH_EXPORT s32 GTA2_CC gbh_DrawTile(u32 flags, STexture* pTexture, Vert* pData, s32 diffuseColour)
{
    LogCall("DrawTile", flags, pTexture, diffuseColour);
    return DrawTileImpl(flags, pTexture, pData, diffuseColour);
}

// The render DLL's export table, which the game reaches through LoadLibrary/GetProcAddress.
const PortExport kGbhExports[] = {
    {"ConvertColourBank", reinterpret_cast<void*>(&ConvertColourBank)},
    {"DrawLine", reinterpret_cast<void*>(&DrawLine)},
    {"SetShadeTableA", reinterpret_cast<void*>(&SetShadeTableA)},
    {"MakeScreenTable", reinterpret_cast<void*>(&MakeScreenTable)},
    {"gbh_InitDLL", reinterpret_cast<void*>(&gbh_InitDLL)},
    {"gbh_CloseDLL", reinterpret_cast<void*>(&gbh_CloseDLL)},
    {"gbh_Init", reinterpret_cast<void*>(&gbh_Init)},
    {"gbh_CloseScreen", reinterpret_cast<void*>(&gbh_CloseScreen)},
    {"gbh_BeginLevel", reinterpret_cast<void*>(&gbh_BeginLevel)},
    {"gbh_EndLevel", reinterpret_cast<void*>(&gbh_EndLevel)},
    {"gbh_SetBeginSceneCB", reinterpret_cast<void*>(&gbh_SetBeginSceneCB)},
    {"gbh_BeginScene", reinterpret_cast<void*>(&gbh_BeginScene)},
    {"gbh_EndScene", reinterpret_cast<void*>(&gbh_EndScene)},
    {"gbh_GetGlobals", reinterpret_cast<void*>(&gbh_GetGlobals)},
    {"gbh_GetUsedCache", reinterpret_cast<void*>(&gbh_GetUsedCache)},
    {"gbh_SetColourDepth", reinterpret_cast<void*>(&gbh_SetColourDepth)},
    {"gbh_SetCamera", reinterpret_cast<void*>(&gbh_SetCamera)},
    {"gbh_SetWindow", reinterpret_cast<void*>(&gbh_SetWindow)},
    {"gbh_ConvertColour", reinterpret_cast<void*>(&gbh_ConvertColour)},
    {"gbh_Convert16BitGraphic", reinterpret_cast<void*>(&gbh_Convert16BitGraphic)},
    {"gbh_RegisterPalette", reinterpret_cast<void*>(&gbh_RegisterPalette)},
    {"gbh_FreePalette", reinterpret_cast<void*>(&gbh_FreePalette)},
    {"gbh_LockTexture", reinterpret_cast<void*>(&gbh_LockTexture)},
    {"gbh_UnlockTexture", reinterpret_cast<void*>(&gbh_UnlockTexture)},
    {"gbh_AssignPalette", reinterpret_cast<void*>(&gbh_AssignPalette)},
    {"gbh_RegisterTexture", reinterpret_cast<void*>(&gbh_RegisterTexture)},
    {"gbh_FreeTexture", reinterpret_cast<void*>(&gbh_FreeTexture)},
    {"gbh_ResetLights", reinterpret_cast<void*>(&gbh_ResetLights)},
    {"gbh_AddLight", reinterpret_cast<void*>(&gbh_AddLight)},
    {"gbh_SetAmbient", reinterpret_cast<void*>(&gbh_SetAmbient)},
    {"gbh_DrawQuad", reinterpret_cast<void*>(&gbh_DrawQuad)},
    {"gbh_DrawTriangle", reinterpret_cast<void*>(&gbh_DrawTriangle)},
    {"gbh_DrawTilePart", reinterpret_cast<void*>(&gbh_DrawTilePart)},
    {"gbh_DrawQuadClipped", reinterpret_cast<void*>(&gbh_DrawQuadClipped)},
    {"gbh_DrawFlatRect", reinterpret_cast<void*>(&gbh_DrawFlatRect)},
    {"gbh_Plot", reinterpret_cast<void*>(&gbh_Plot)},
    {"gbh_PrintBitmap", reinterpret_cast<void*>(&gbh_PrintBitmap)},
    {"gbh_BlitBuffer", reinterpret_cast<void*>(&gbh_BlitBuffer)},
    {"gbh_InitImageTable", reinterpret_cast<void*>(&gbh_InitImageTable)},
    {"gbh_FreeImageTable", reinterpret_cast<void*>(&gbh_FreeImageTable)},
    {"gbh_LoadImage", reinterpret_cast<void*>(&gbh_LoadImage)},
    {"gbh_BlitImage", reinterpret_cast<void*>(&gbh_BlitImage)},
    {"gbh_DrawTile", reinterpret_cast<void*>(&gbh_DrawTile)},
};
const int kGbhExportCount = sizeof(kGbhExports) / sizeof(kGbhExports[0]);
