// The PS Vita's renderer on vitaGL, which turns OpenGL ES 2 calls and GLSL 1.00 shaders into the console's GXM ones. The
// scene is drawn into a texture of the logical frame's shape at the screen's size, top row first as GLRenderer's, then
// put on the screen.
// Scene programs as light as GLRenderer's faithful one, each where it is needed: the faithful one; it with the bloom's
// mask in the scene's alpha (what additive draws add, cut by what is drawn over them: vitaGL has no multiple render
// targets); soft-edged shadows. True colour and trilinear filtering too. No per pixel lighting: with 16 lights a pixel
// it ran at 5 frames a second at night, and a whole scene drawn with one program of all the effects at 27 (the lamps are
// pools of light instead, port/src/lights.cpp). No ambient occlusion, MSAA, sharp bilinear or heat haze.
#pragma once

#include "../src/profiler.hpp" // PROFILER's counts
#include "renderer.hpp"
#include <vitaGL.h>
#include <vector>

struct RTexture
{
    GLuint mId;
    s32 mWidth;
    s32 mHeight;
    s32 mLevels;
    // PROFILER's: the frame it was last drawn with, its bytes with its mip levels, whether it is one of the game's
    // sprites or tiles (uploaded with mip levels to make: one texture for all of them could hold it)
    u32 mFrameUsed;
    u32 mBytes;
    bool mSlot;
    // A tile in the tile atlas (VGLRenderer's) instead of a texture of its own: its cell, -1 for none, and where its
    // texels start in the atlas (normalised)
    s32 mCell;
    f32 mAtlasU, mAtlasV;
    // A HUD sprite (first uploaded while the HUD draws) and its HUD COPY in the tile atlas (VGLRenderer's): its place, -1
    // for none, its size's class, where its texels start and their size there (normalised), a hash of them, and the atlas
    // it was written into
    bool mHud;
    s32 mHudPlace;
    s32 mHudClass;
    f32 mHudU, mHudV, mHudScale;
    uint64_t mHudHash;
    u32 mHudAtlas;
};

class VGLRenderer : public IRenderer
{
  public:
    VGLRenderer();
    ~VGLRenderer();

    // vitaGL is linked in: the loader of the platform context is not used.
    bool Init(void* (*loader)(const char* name), const char** ppError);
    void Shutdown();
    void RestoreTextures() {}

    void SetLogicalSize(s32 width, s32 height);
    void SetSmoothMagnify(bool smooth) { mSmoothMagnify = smooth; }
    s32 LogicalWidth() const { return mLogicalW; }
    s32 LogicalHeight() const { return mLogicalH; }
    s32 TargetWidth() const { return mTargetW; }
    s32 TargetHeight() const { return mTargetH; }

    void Clear(u8 r, u8 g, u8 b, s32 left, s32 top, s32 right, s32 bottom);
    void CompositeSurface(const u16* pPixels, s32 pitchBytes, s32 width, s32 height, u16 key);
    void FinishFrame();
    void Present(s32 drawableW, s32 drawableH);
    void PresentImage(const u8* pRgba, s32 width, s32 height, s32 drawableW, s32 drawableH);
    void ReadPresented(std::vector<u8>& out, s32 drawableW, s32 drawableH);
    void ThrottleFrames() {}
    void SetGamma(f32 r, f32 g, f32 b);
    void ReadLogical(std::vector<u8>& out);
    void SetVertexOffset(f32 x, f32 y)
    {
        mOffsetX = x;
        mOffsetY = y;
        mStateValid = false;
    }
    void SetSampleShift(f32) {}
    void SetOptions(const RenderOptions& options);
    s32 MaxSamples() const { return 0; }
    // The lights are the game's, per vertex: as many as it has.
    s32 MaxLights() const { return 256; }
    const char* LightsError() const { return ""; }
    bool MsaaInTileMemory() const { return false; }

    // IRenderer
    RTexture* CreateTexture();
    void UploadTexture(RTexture* pTex, s32 width, s32 height, const u32* pRgba, RMipmaps mipmaps);
    void FreeTexture(RTexture* pTex);
    void BeginScene();
    void EndScene();
    void DrawTriangles(const RVertex* pVerts, s32 count, RTexture* pTex, u32 state);
    void DrawPolygon(const RVertex* pVerts, s32 count, RTexture* pTex, u32 state);
    s32 PackedPolygonBytes() const;
    void PackPolygon(const RVertex* pVerts, s32 count, RTexture* pTex, u32 state, void* pOut) const;
    void DrawPacked(const void* pPacked, s32 count);
    void SetClipRect(f32 left, f32 top, f32 right, f32 bottom);
    void ApplyClip();
    u32 GetDrawCallCount() const { return mDrawCalls; }
    u32 GetUploadCount() const { return mUploads; }
    u32 GetVertexCount() const { return mVertices; }
    // Changes of the blending between draws: vitaGL patches the program's fragment shader again for each.
    u32 GetBlendSwitchCount() const { return mBlendSwitches; }
    // PROFILER: the counts so far (the swap's time is the context's)
    void ReadStats(PortProfile::RenderStats* pStats) const;
    void SetDrawKind(s32 kind) { mDrawKind = kind; }
    bool TextureMemoryLow() const;
    // SHOW FPS: whether to time the calls into vitaGL, and the microseconds spent in them so far: all, the bloom's and
    // the frame's last copy's (both in all too), the longest single call of the scene's since the last read.
    void SetTiming(bool on);
    void ReadTimes(unsigned long long* pGlUs, unsigned long long* pPostUs, unsigned long long* pMaxUs);
    const RenderOptions& Options() const { return mOptions; }
    void SetLights(const RLight*, s32, const f32*, f32) {}
    void SetOcclusion(const u8*, s32, s32, s32, f32) {}

  private:
    // A scene program and its uniforms (-1 where it has none).
    struct SceneProgram
    {
        GLuint mId;
        GLint mXform, mFlags, mTexSize;
    };

    void Flush();
    void BindTarget();
    // The batch's state with the scene program for it.
    void ApplyState(u32 state, const SceneProgram* pProgram);
    void CreateTarget();
    void CreateBloomTargets();
    void UpdateTargetSize();
    void Scissor(bool on, GLint x, GLint y, GLsizei w, GLsizei h);
    // A textured quad over the bound viewport with a program of kBlitVS's attributes; v0 at the viewport's bottom, v1 at its
    // top. Blending keeps the scene's alpha, the bloom's mask, under what covers it.
    void DrawQuad(GLuint program, GLuint tex, f32 v0, f32 v1, bool blend, bool linear);
    void UploadImage(GLuint tex, s32* pW, s32* pH, s32 width, s32 height, const void* pRgba);
    // What the scene programs read of an RVertex: vitaGL copies a batch's whole stride for each draw.
    struct BatchVertex
    {
        f32 x, y, rhw;
        u32 rgba;
        f32 u, v;
    };
    void SetAttributes(const BatchVertex* pVerts);
    // What a draw goes into the batch with (KeyOf): the texture and state the batch takes, the state CountForecast takes,
    // a soft shadow's, and how its UVs move (mOffU + u * mScale where mMoved).
    struct BatchKey
    {
        RTexture* mpTex; // NULL for none
        u32 mState;
        u32 mForecastState;
        f32 mOffU, mOffV, mScale;
        bool mMoved;
        bool mShadow;
    };
    // A polygon PackPolygon made ready: its key and its vertices as the batch takes them (the quad's 6)
    struct Packed
    {
        BatchKey mKey;
        BatchVertex mVerts[6];
    };
    BatchKey KeyOf(RTexture* pTex, u32 state, const RVertex* pVerts, s32 count) const;
    // Whether a draw of this state is filtered (RS_FILTER_LINEAR, but for PIXELATED's blocks of texels)
    bool Linear(u32 state) const;
    BatchVertex* Reserve(const BatchKey& key, s32 count);
    static void PackCorners(const RVertex* pVerts, s32 count, const BatchKey& key, BatchVertex* pOut);
    bool mBatchShadows; // a soft shadow among the batch's (Reserve)
    // The tile atlas: the game's tiles (64 texels square, mDrawKind kDrawTile at their first upload) in one texture, so
    // that a layer's tiles are a few draw calls instead of one each. Each in a cell with its edge texels repeated around it
    // (as CLAMP_TO_EDGE does), its mip levels made here and written into the texture's memory directly: vitaGL's
    // glTexSubImage2D copies the whole texture when the frames still in flight may read it. Full, a tile gets a texture
    // of its own as before. Created at its first tile, with all its mip levels.
    bool AtlasReady();
    bool UploadToAtlas(RTexture* pTex, const u32* pRgba, RMipmaps mipmaps);
    void WriteCell(s32 cell, const u32* pTile, bool mips);
    s32 TakeCell();
    RTexture mAtlas;
    u8* mpAtlasData;
    s32 mNextCell; // cells from here on never used
    // Cells freed and the frame they were: taken again only once the frames in flight are done with them
    struct FreedCell
    {
        s32 mCell;
        u32 mFrame;
    };
    std::vector<FreedCell> mFreedCells;
    std::vector<u32> mCellLevels[2]; // a cell's level being made, and the next
    u32 mAtlasNo; // the atlases made so far (a new one after Shutdown)
    // HUD COPIES: the HUD's small sprites also in the atlas, a few to a cell by their size (vgl_renderer.cpp)
    static const s32 kHudClasses = 4;
    void UpdateHudCopy(RTexture* pTex, s32 width, s32 height, const u32* pData, RMipmaps mipmaps);
    void WriteHudCopy(s32 place, s32 cls, const u32* pData);
    void FreeHudCopy(RTexture* pTex);
    s32 TakeHudPlace(s32 cls);
    s32 mHudCell[kHudClasses]; // the cell a class's copies go into, -1 for none
    s32 mHudNext[kHudClasses]; // its next place
    std::vector<FreedCell> mHudFreed[kHudClasses]; // places freed (FreedCell's mCell a place), taken again as cells are

    bool mReady;
    s32 mLogicalW, mLogicalH;
    s32 mTargetW, mTargetH;
    s32 mDrawableW, mDrawableH;
    bool mClipping;
    f32 mClip[4];
    bool mScissorOn;
    GLint mScissor[4];

    GLuint mFbo, mFboTex, mDepth;
    SceneProgram mFaithful;
    SceneProgram mGlow;   // the faithful one with the bloom's mask
    SceneProgram mShadow; // soft shadows
    const SceneProgram* mpApplied; // the one ApplyState set up
    GLuint mBlit;
    GLint mUniGamma;
    GLuint mCopy; // mBlit without the gamma, 0 if it did not compile
    // The program to show a texture with: the gamma's (pass false for none), mCopy where it is 1.
    GLuint BlitProgram(bool gamma);
    bool GammaIsOne() const;
    GLuint mSamplerNearest, mSamplerLinear, mSamplerMip;
    GLuint mWhiteTex;
    GLuint mSurfaceTex;
    s32 mSurfaceW, mSurfaceH;
    GLuint mImageTex;
    s32 mImageW, mImageH;
    std::vector<u32> mSurfaceRgba;
    std::vector<u32> mDilated; // an alpha texture's transparent texels with their neighbours' colour, for its mip levels

    // Bloom: the scene's mask times its colour at a quarter of its size, blurred across then down, added as it is shown.
    GLuint mDown, mBlur, mCompose;
    GLint mUniDownTexel, mUniBlurStep, mUniComposeGamma;
    GLuint mAdd; // mCompose without the gamma, 0 if it did not compile
    GLint mUniAddBloom;
    GLuint mBloomFbo[3], mBloomTex[3];
    s32 mBloomW, mBloomH;
    bool mBloomValid;

    std::vector<BatchVertex> mBatch; // its first mBatchCount
    s32 mBatchCount;
    RTexture* mBatchTex;
    u32 mBatchState;
    u32 mAppliedState;
    bool mStateValid;

    f32 mOffsetX, mOffsetY;
    bool mSmoothMagnify;
    RenderOptions mOptions;
    f32 mGamma[3];
    u32 mDrawCalls, mUploads, mVertices;
    s32 mAppliedBlend; // ApplyState's last blending, -1 unknown
    u32 mBlendSwitches;

    // PROFILER's counts: the draws' kind and the batch's, why the next Flush ends the batch, the frame (BeginScene's)
    PortProfile::RenderStats mStats;
    s32 mDrawKind, mBatchKind;
    s32 mFlushReason;
    u32 mFrameNo;
    // The batches there would be with the game's sprites and tiles in one texture, and also with the soft shadows in the
    // sprites' program: open, and the state and texture of the one open.
    struct Forecast
    {
        bool mOpen;
        u32 mState;
        const RTexture* mTex;
    };
    Forecast mForecast[2];
    void CountForecast(const RTexture* pTex, u32 state);
};
