// The PS Vita's renderer on vitaGL, which turns OpenGL ES 2 calls and GLSL 1.00 shaders into the console's GXM ones. The
// scene is drawn into a texture of the logical frame's shape at the screen's size, top row first as GLRenderer's, then
// put on the screen.
// Two scene programs: GLRenderer's faithful one, and an enhanced one within what vitaGL has (no multiple render targets,
// no 3D textures): per pixel lighting with the lights near each batch (kShaderLights at most), soft-edged shadows, and
// the bloom's mask in the scene's alpha (what additive draws add, cut by what is drawn over them). True colour and
// trilinear filtering too; no ambient occlusion, MSAA, sharp bilinear or heat haze.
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
    // Every light: each batch takes those near it.
    s32 MaxLights() const { return mLit.mId ? 256 : 0; }
    const char* LightsError() const { return mLitError; }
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
    void SetLights(const RLight* pLights, s32 count, const f32* pAmbient, f32 unlitAmbient);
    void SetOcclusion(const u8*, s32, s32, s32, f32) {}

    // The lights the enhanced scene program takes for one draw.
    static const s32 kShaderLights = 16;

  private:
    // A scene program and its uniforms (-1 where it has none).
    struct SceneProgram
    {
        GLuint mId;
        GLint mXform, mFlags, mTexSize, mAmbient, mLightCount, mLightPos, mLightCol, mLightDir;
    };

    void Flush();
    // The batch's count vertices drawn with the lights near them: in groups by the cells of their triangles' middles where
    // more than kShaderLights reach the whole batch.
    void DrawLit(s32 count);
    // The lights reaching the box (left, top, right, bottom in world blocks) into pOut, the nearest kShaderLights; how many.
    s32 SelectLights(const f32* pBox, u16* pOut);
    void UploadLights(const u16* pIndices, s32 count);
    void BindTarget();
    void ApplyState(u32 state);
    void CreateTarget();
    void CreateBloomTargets();
    void UpdateTargetSize();
    void Scissor(bool on, GLint x, GLint y, GLsizei w, GLsizei h);
    // A textured quad over the bound viewport with a program of kBlitVS's attributes; v0 at the viewport's bottom, v1 at its
    // top. Blending keeps the scene's alpha, the bloom's mask, under what covers it.
    void DrawQuad(GLuint program, GLuint tex, f32 v0, f32 v1, bool blend, bool linear);
    void UploadImage(GLuint tex, s32* pW, s32* pH, s32 width, s32 height, const void* pRgba);
    void SetAttributes(const RVertex* pVerts);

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
    SceneProgram mLit;
    const SceneProgram* mpScene; // the one drawing the scene
    const char* mLitError;
    GLuint mBlit;
    GLint mUniGamma;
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
    GLuint mBloomFbo[2], mBloomTex[2];
    s32 mBloomW, mBloomH;
    bool mBloomValid;

    // Lights (SetLights) and the ambient light: 0 to 255, then how far it takes on the unlit colour.
    std::vector<RLight> mLights;
    f32 mAmbient[4];
    u32 mLightsGeneration;
    // What the enhanced program holds.
    u32 mUploadedGeneration;
    s32 mUploadedCount;
    u16 mUploaded[kShaderLights];
    // DrawLit's triangles in their groups.
    std::vector<u32> mOrder;
    std::vector<RVertex> mGrouped;

    std::vector<RVertex> mBatch;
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
