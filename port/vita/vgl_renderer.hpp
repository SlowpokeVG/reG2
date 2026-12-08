// The PS Vita's renderer: the original's look (GLRenderer's faithful path) on vitaGL, which turns OpenGL ES 2 calls
// and GLSL 1.00 shaders into the console's GXM ones. The scene is drawn into a texture of the logical frame's shape at
// the screen's size, top row first as GLRenderer's, then put on the screen. None of the enhanced options (bloom, per
// pixel lighting, soft shadows, MSAA, ambient occlusion, heat haze): the IRenderer calls for them draw nothing.
#pragma once

#include "renderer.hpp"
#include <vitaGL.h>
#include <vector>

struct RTexture
{
    GLuint mId;
    s32 mWidth;
    s32 mHeight;
    s32 mLevels;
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
    s32 MaxLights() const { return 0; }
    const char* LightsError() const { return "the Vita renderer has the original's look only"; }
    bool MsaaInTileMemory() const { return false; }

    // IRenderer
    RTexture* CreateTexture();
    void UploadTexture(RTexture* pTex, s32 width, s32 height, const u32* pRgba, RMipmaps mipmaps);
    void FreeTexture(RTexture* pTex);
    void BeginScene();
    void EndScene();
    void DrawTriangles(const RVertex* pVerts, s32 count, RTexture* pTex, u32 state);
    void SetClipRect(f32 left, f32 top, f32 right, f32 bottom);
    void ApplyClip();
    u32 GetDrawCallCount() const { return mDrawCalls; }
    u32 GetUploadCount() const { return mUploads; }
    u32 GetVertexCount() const { return mVertices; }
    const RenderOptions& Options() const { return mOptions; }
    void SetLights(const RLight*, s32, const f32*, f32) {}
    void SetOcclusion(const u8*, s32, s32, s32, f32) {}

  private:
    // What a batch's vertex holds for the shader: RVertex's first 24 bytes.
    struct Vertex
    {
        f32 x, y, rhw;
        u32 rgba;
        f32 u, v;
    };

    void Flush();
    void BindTarget();
    void ApplyState(u32 state);
    void CreateTarget();
    void UpdateTargetSize();
    void Scissor(bool on, GLint x, GLint y, GLsizei w, GLsizei h);
    // A textured quad over the bound viewport with the blit program; v0 at the viewport's bottom, v1 at its top.
    void DrawQuad(GLuint tex, f32 v0, f32 v1, bool blend, bool linear);
    void UploadImage(GLuint tex, s32* pW, s32* pH, s32 width, s32 height, const void* pRgba);

    bool mReady;
    s32 mLogicalW, mLogicalH;
    s32 mTargetW, mTargetH;
    s32 mDrawableW, mDrawableH;
    bool mClipping;
    f32 mClip[4];
    bool mScissorOn;
    GLint mScissor[4];

    GLuint mFbo, mFboTex, mDepth;
    GLuint mScene, mBlit;
    GLint mUniXform, mUniFlags, mUniGamma;
    GLuint mSamplerNearest, mSamplerLinear;
    GLuint mWhiteTex;
    GLuint mSurfaceTex;
    s32 mSurfaceW, mSurfaceH;
    GLuint mImageTex;
    s32 mImageW, mImageH;
    std::vector<u32> mSurfaceRgba;

    std::vector<Vertex> mBatch;
    RTexture* mBatchTex;
    u32 mBatchState;
    u32 mAppliedState;
    bool mStateValid;
    f32 mXform[4];

    f32 mOffsetX, mOffsetY;
    bool mSmoothMagnify;
    RenderOptions mOptions;
    f32 mGamma[3];
    u32 mDrawCalls, mUploads, mVertices;
};
