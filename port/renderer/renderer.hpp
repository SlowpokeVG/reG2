// Backend interface between the gbh_* layer (render DLL) and the OpenGL core (video DLL).
// Both sides are built by the same compiler, so a plain virtual interface is safe across the DLLs.
#pragma once

#include "gta2_api.hpp"

struct RVertex
{
    f32 x, y;  // logical screen pixels
    f32 rhw;   // 1/w, used for perspective correct interpolation
    u32 rgba;  // bytes in memory: r, g, b, a
    f32 u, v;  // normalised texture coordinates
    // Per pixel lighting only (lit != 0): world position (also for ao), colour before lighting, shade 0..1.
    f32 wx, wy, wz;
    u32 unlit;
    f32 shade;
    f32 lit;
    // Ambient occlusion (SetOcclusion) at the world position, wx, wy, wz: the share of the colour it darkens,
    // 0 for none. With per pixel lighting, any value above 0 lets the shader split the light itself.
    f32 ao;
};

// Optional enhancements; all off is the faithful renderer.
struct RenderOptions
{
    bool mTrueColour = false;       // 8-bit palette colours and an RGBA8 target
    f32 mBloom = 0.0f;              // 0..1, glow from additive draws
    bool mPerPixelLighting = false; // gbh_AddLight lights evaluated per fragment
    s32 mTextureFilter = 0;         // 0 bilinear, 1 trilinear, 2 anisotropic, 3 nearest (pixelated), 4 sharp bilinear
    s32 mMsaa = 0;                  // samples per pixel of the render target, 0 or 1 for none
    bool mSoftShadows = false;      // sprite shadows with soft edges, overlaps darkened once
    u32 mGeneration = 0;            // bumped on every change
    bool Mipmaps() const { return mTextureFilter == 1 || mTextureFilter == 2; }
};

// A light as the original's LightVertex uses it (already filtered to active lights).
struct RLight
{
    f32 x, y, z;
    f32 radius;
    f32 ceiling; // the height its light fades out above
    f32 r, g, b; // colour times brightness
    f32 dx, dy;              // a beam's direction on the ground
    f32 width, beam;         // a beam's gaussian sigma at the lamp, and 1 for a beam, 0 for a point light
};

enum RenderStateBits
{
    RS_ALPHA_TEST = 1 << 0,   // discard texels with alpha < 0.5 (palette index 0)
    RS_BLEND_ALPHA = 1 << 1,  // src_alpha, 1 - src_alpha
    RS_BLEND_ADD = 1 << 2,    // additive
    RS_FILTER_LINEAR = 1 << 3,
    RS_NO_TEXTURE = 1 << 4,
    RS_PIXEL_EXACT = 1 << 5,  // no D3D pixel centre offset: integer quads copy texels 1:1 (DirectDraw blits)
    // Soft shadow (mSoftShadows): texture alpha blurred by the vertex red channel (texels * 32), times the vertex
    // alpha, into a shadow mask that FinishFrame applies; what is drawn later over it lightens the mask.
    RS_SHADOW = 1 << 6,
    RS_TEXELS = 1 << 7, // magnified as blocks of texels, without the menus' smooth edges
    // A lamp's pool of light (port_DrawLampPool, the Vita's only): what is drawn times 1 + the texture times the vertex
    // colour, its alpha kept.
    RS_BLEND_LIGHT = 1 << 8,
};

// Mip levels to build for a texture: none, or averaged with or without regard to transparent texels.
enum RMipmaps
{
    RMIP_NONE,
    RMIP_OPAQUE, // drawn without blending: every texel counts
    RMIP_ALPHA,  // blended: transparent texels lend no colour
};

// HEAT HAZE over the flames drawn with AddHeat: the ground's texel grid in logical pixels (a texel's size and the
// world texel at the screen's top left), seconds, the offset's amplitude and the ripples' size in ground texels,
// how often they change (Hz), and how far the heat rises above the flames (blocks).
struct RHazeParams
{
    f32 texel, worldX, worldY;
    f32 time, amplitude, ripple, speed, rise;
};

struct RTexture;

class IRenderer
{
  public:
    virtual ~IRenderer() {}

    // Texture contents are given as RGBA8, top row first. The backend may defer GL work.
    virtual RTexture* CreateTexture() = 0;
    virtual void UploadTexture(RTexture* pTex, s32 width, s32 height, const u32* pRgba, RMipmaps mipmaps) = 0;
    virtual void FreeTexture(RTexture* pTex) = 0;

    virtual void BeginScene() = 0;
    virtual void EndScene() = 0;

    // Triangles (count multiple of 3).
    virtual void DrawTriangles(const RVertex* pVerts, s32 count, RTexture* pTex, u32 state) = 0;
    // A triangle or a quad (count 3 or 4), the quad as the triangles 0 1 2 and 0 2 3: as DrawTriangles; a backend may take
    // it without the triangles' copy.
    virtual void DrawPolygon(const RVertex* pVerts, s32 count, RTexture* pTex, u32 state)
    {
        RVertex tris[6];
        tris[0] = pVerts[0], tris[1] = pVerts[1], tris[2] = pVerts[2];
        if (count == 4)
        {
            tris[3] = pVerts[0], tris[4] = pVerts[2], tris[5] = pVerts[3];
        }
        DrawTriangles(tris, count == 4 ? 6 : 3, pTex, state);
    }

    // Later draws only inside that rectangle (screen pixels, right and bottom excluded); none for one covering the frame.
    virtual void SetClipRect(f32 left, f32 top, f32 right, f32 bottom) = 0;

    virtual const RenderOptions& Options() const = 0;
    // Lights for per pixel lighting; ambient red, green and blue in 0..255 units as gbh_SetAmbient stores it,
    // and how far it takes on the unlit colour (gbh_api.cpp's Ambient).
    virtual void SetLights(const RLight* pLights, s32 count, const f32* pAmbient, f32 unlitAmbient) = 0;
    // Ambient occlusion: the map's blocks, width x height x depth bytes (x fastest, 255 solid) of one world
    // unit each, and how much of the ambient light the most occluded surfaces lose (0 off; NULL cells keep the last).
    virtual void SetOcclusion(const u8* pCells, s32 width, s32 height, s32 depth, f32 strength) = 0;

    // Stats exposed through gbh_GetGlobals.
    virtual u32 GetDrawCallCount() const = 0;

    // Heat haze over what is drawn so far (RHazeParams); a backend without it draws nothing.
    virtual void DrawHaze(const RHazeParams&) {}
    // Triangles just drawn that are hot (flames), level 0..1: their texture's bright, opaque texels go into the heat
    // mask DrawHaze distorts over.
    virtual void AddHeat(const RVertex*, s32, RTexture*, f32) {}
    // What the next draws are (PortProfile::DrawKind): PROFILER's counts of the draw calls, and where the Vita keeps a
    // texture uploaded for them.
    virtual void SetDrawKind(s32) {}
    // DRAW QUEUE (gbh_api.cpp): a triangle or a quad (count 3 or 4) made ready for the batch on a worker's core by
    // PackPolygon, into PackedPolygonBytes bytes (0: a backend without it; kPackedPolygonMax at most), and drawn on the
    // main thread by DrawPacked as DrawPolygon would have drawn it then. PackPolygon reads only what nothing changes while
    // the queue holds primitives (the queue is emptied before an upload, a texture freed, the options changed).
    static constexpr s32 kPackedPolygonMax = 256;
    virtual s32 PackedPolygonBytes() const { return 0; }
    virtual void PackPolygon(const RVertex*, s32, RTexture*, u32, void*) const {}
    virtual void DrawPacked(const void*, s32) {}
    // Texture memory running out: gbh_api frees the textures not drawn for a while (EvictTextures)
    virtual bool TextureMemoryLow() const { return false; }
    // The uploads between SetGameTexture(true) and (false) are the game's textures that gbh_api converts from its own
    // data and uploads again whenever TextureLost says a texture lost its texels: a backend may keep those somewhere it
    // can take back (the Vita's sprite atlas). Neither is called while the DRAW QUEUE holds primitives.
    virtual void SetGameTexture(bool) {}
    virtual bool TextureLost(const RTexture*) const { return false; }
};

// Lets the render DLL find the backend from the SVideo pointer the game hands to gbh_InitDLL.
static const u32 kGLVideoMagic = 0x4C47324Cu; // "L2GL"

struct GLVideoHeader
{
    SVideo mVideo; // must stay first: the game only sees an SVideo*
    u32 mMagic;
    IRenderer* mRenderer;
    const u32* mFlipCounter; // number of Vid_FlipBuffers calls so far
};
