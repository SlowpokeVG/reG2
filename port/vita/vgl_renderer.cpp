#include "vgl_renderer.hpp"
#include <SDL3/SDL_log.h>
#include <stddef.h>
#include <string.h>

namespace
{
// GLRenderer's faithful shaders in GLSL 1.00, which vitaGL translates to Cg and compiles at run time: the vertex
// positions in logical pixels with 1/w, the D3D pixel centre offset, the alpha test and the texture times the vertex
// colour. uXform: 2 / the logical size, the offset. uFlags: the alpha test, the texture.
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
    "uniform vec4 uFlags;\n"
    "varying vec4 vCol;\n"
    "varying vec2 vUV;\n"
    "void main()\n"
    "{\n"
    "    vec4 t = uFlags.y > 0.5 ? texture2D(uTex, vUV) : vec4(1.0);\n"
    "    if (uFlags.x > 0.5 && t.a < 0.5) discard;\n"
    "    gl_FragColor = t * vCol;\n"
    "}\n";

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

const s32 kMaxBatchVerts = 6 * 4096;
const s32 kScreenW = 960;
const s32 kScreenH = 544;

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

// Attributes 0, 1 and 2 in the order of names.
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
} // namespace

VGLRenderer::VGLRenderer()
    : mReady(false), mLogicalW(640), mLogicalH(480), mTargetW(640), mTargetH(480), mDrawableW(kScreenW), mDrawableH(kScreenH),
      mClipping(false), mScissorOn(false), mFbo(0), mFboTex(0), mDepth(0), mScene(0), mBlit(0), mUniXform(-1), mUniFlags(-1),
      mUniGamma(-1), mSamplerNearest(0), mSamplerLinear(0), mWhiteTex(0), mSurfaceTex(0), mSurfaceW(0), mSurfaceH(0),
      mImageTex(0), mImageW(0), mImageH(0), mBatchTex(0), mBatchState(0), mAppliedState(0), mStateValid(false),
      mOffsetX(0.5f - 1.0f / 2048.0f), mOffsetY(0.5f - 1.0f / 2048.0f), mSmoothMagnify(false), mDrawCalls(0), mUploads(0),
      mVertices(0)
{
    memset(mClip, 0, sizeof(mClip));
    memset(mScissor, 0, sizeof(mScissor));
    memset(mXform, 0, sizeof(mXform));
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
    mScene = Link(kSceneVS, kSceneFS, kSceneAttribs, 3, ppError);
    mBlit = mScene ? Link(kBlitVS, kBlitFS, kBlitAttribs, 2, ppError) : 0;
    if (!mBlit)
    {
        Shutdown();
        return false;
    }
    mUniXform = glGetUniformLocation(mScene, "uXform");
    mUniFlags = glGetUniformLocation(mScene, "uFlags");
    mUniGamma = glGetUniformLocation(mBlit, "uGamma");

    glGenSamplers(1, &mSamplerNearest);
    glGenSamplers(1, &mSamplerLinear);
    const GLuint samplers[2] = {mSamplerNearest, mSamplerLinear};
    for (int i = 0; i < 2; i++)
    {
        const GLint filter = i ? GL_LINEAR : GL_NEAREST;
        glSamplerParameteri(samplers[i], GL_TEXTURE_MIN_FILTER, filter);
        glSamplerParameteri(samplers[i], GL_TEXTURE_MAG_FILTER, filter);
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
    mReady = true;
    UpdateTargetSize();
    CreateTarget();
    Clear(0, 0, 0, 0, 0, 0, 0);
    SDL_Log("vitaGL renderer: target %dx%d for a %dx%d frame", mTargetW, mTargetH, mLogicalW, mLogicalH);
    return true;
}

void VGLRenderer::Shutdown()
{
    mBatch.clear();
    if (!mScene && !mBlit && !mReady)
    {
        return;
    }
    const GLuint textures[4] = {mFboTex, mWhiteTex, mSurfaceTex, mImageTex};
    for (GLuint t : textures)
    {
        if (t)
        {
            glDeleteTextures(1, &t);
        }
    }
    if (mFbo)
    {
        glDeleteFramebuffers(1, &mFbo);
    }
    if (mDepth)
    {
        glDeleteRenderbuffers(1, &mDepth);
    }
    if (mSamplerNearest)
    {
        glDeleteSamplers(1, &mSamplerNearest);
        glDeleteSamplers(1, &mSamplerLinear);
    }
    if (mScene)
    {
        glDeleteProgram(mScene);
    }
    if (mBlit)
    {
        glDeleteProgram(mBlit);
    }
    mFbo = mFboTex = mDepth = mWhiteTex = mSurfaceTex = mImageTex = mScene = mBlit = 0;
    mSamplerNearest = mSamplerLinear = 0;
    mSurfaceW = mSurfaceH = mImageW = mImageH = 0;
    mReady = false;
}

void VGLRenderer::SetOptions(const RenderOptions& asked)
{
    // The original's look: none of the enhancements, bilinear or nearest filtering without mip levels.
    RenderOptions options = asked;
    options.mTrueColour = false;
    options.mBloom = 0.0f;
    options.mPerPixelLighting = false;
    options.mMsaa = 0;
    options.mSoftShadows = false;
    options.mTextureFilter = options.mTextureFilter == 3 ? 3 : 0;
    Flush();
    mOptions = options;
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

// The scene's colour, RGBA8, with a depth buffer the scissor works with (as Vita ports draw into their targets).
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
    mStateValid = false;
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
    BindTarget();
    const bool full = (left == 0 && top == 0 && right == 0 && bottom == 0) ||
                      (left <= 0 && top <= 0 && right >= mLogicalW && bottom >= mLogicalH);
    const f32 sx = (f32)mTargetW / mLogicalW;
    const f32 sy = (f32)mTargetH / mLogicalH;
    Scissor(!full, (GLint)(left * sx), (GLint)(top * sy), (GLsizei)((right - left) * sx), (GLsizei)((bottom - top) * sy));
    glClearColor(r / 255.0f, g / 255.0f, b / 255.0f, 1.0f);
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
    return pTex;
}

void VGLRenderer::UploadTexture(RTexture* pTex, s32 width, s32 height, const u32* pRgba, RMipmaps)
{
    if (!mReady || !pTex || width <= 0 || height <= 0)
    {
        return;
    }
    if (pTex == mBatchTex)
    {
        Flush();
    }
    if (!pTex->mId)
    {
        glGenTextures(1, &pTex->mId);
        glBindTexture(GL_TEXTURE_2D, pTex->mId);
        TextureParameters();
    }
    mUploads++;
    UploadImage(pTex->mId, &pTex->mWidth, &pTex->mHeight, width, height, pRgba);
    pTex->mLevels = 1;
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

void VGLRenderer::FreeTexture(RTexture* pTex)
{
    if (!pTex)
    {
        return;
    }
    if (pTex == mBatchTex)
    {
        Flush();
        mBatchTex = 0;
    }
    if (mReady && pTex->mId)
    {
        glDeleteTextures(1, &pTex->mId);
    }
    delete pTex;
}

void VGLRenderer::BeginScene()
{
    mStateValid = false;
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
    Scissor(mClipping, (GLint)(mClip[0] * sx), (GLint)(mClip[1] * sy), (GLsizei)((mClip[2] - mClip[0]) * sx),
            (GLsizei)((mClip[3] - mClip[1]) * sy));
}

void VGLRenderer::ApplyState(u32 state)
{
    if (mStateValid && state == mAppliedState)
    {
        return;
    }
    if (state & RS_BLEND_ADD)
    {
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
    }
    else if (state & RS_BLEND_ALPHA)
    {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    else
    {
        glDisable(GL_BLEND);
    }
    glUniform4f(mUniFlags, (state & RS_ALPHA_TEST) ? 1.0f : 0.0f, (state & RS_NO_TEXTURE) ? 0.0f : 1.0f, 0.0f, 0.0f);
    glBindSampler(0, (state & RS_FILTER_LINEAR) ? mSamplerLinear : mSamplerNearest);
    const f32 offX = (state & RS_PIXEL_EXACT) ? 0.0f : mOffsetX;
    const f32 offY = (state & RS_PIXEL_EXACT) ? 0.0f : mOffsetY;
    const f32 xform[4] = {2.0f / mLogicalW, 2.0f / mLogicalH, offX, offY};
    if (memcmp(xform, mXform, sizeof(xform)) != 0)
    {
        memcpy(mXform, xform, sizeof(xform));
        glUniform4fv(mUniXform, 1, mXform);
    }
    mAppliedState = state;
    mStateValid = true;
}

void VGLRenderer::DrawTriangles(const RVertex* pVerts, s32 count, RTexture* pTex, u32 state)
{
    if (!mReady || count <= 0)
    {
        return;
    }
    if (!pTex || !pTex->mId)
    {
        state |= RS_NO_TEXTURE;
        pTex = 0;
    }
    if (!mBatch.empty() && (pTex != mBatchTex || state != mBatchState || (s32)mBatch.size() + count > kMaxBatchVerts))
    {
        Flush();
    }
    mBatchTex = pTex;
    mBatchState = state;
    const size_t first = mBatch.size();
    mBatch.resize(first + count);
    Vertex* pOut = &mBatch[first];
    for (s32 i = 0; i < count; i++)
    {
        const RVertex& v = pVerts[i];
        pOut[i].x = v.x;
        pOut[i].y = v.y;
        pOut[i].rhw = v.rhw;
        pOut[i].rgba = v.rgba;
        pOut[i].u = v.u;
        pOut[i].v = v.v;
    }
}

void VGLRenderer::Flush()
{
    if (mBatch.empty() || !mReady)
    {
        mBatch.clear();
        return;
    }
    if (!mStateValid)
    {
        BindTarget();
        glUseProgram(mScene);
        glActiveTexture(GL_TEXTURE0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glEnableVertexAttribArray(2);
        mXform[0] = 0.0f; // the uniform is set again
    }
    const Vertex* p = &mBatch[0];
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), &p->x);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), &p->rgba);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), &p->u);
    glBindTexture(GL_TEXTURE_2D, mBatchTex ? mBatchTex->mId : mWhiteTex);
    const u32 state = mOptions.mTextureFilter == 3 && !mSmoothMagnify ? mBatchState & ~RS_FILTER_LINEAR : mBatchState;
    ApplyState(state);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)mBatch.size());
    mDrawCalls++;
    mVertices += (u32)mBatch.size();
    mBatch.clear();
}

void VGLRenderer::DrawQuad(GLuint tex, f32 v0, f32 v1, bool blend, bool linear)
{
    const f32 quad[16] = {
        -1.0f, -1.0f, 0.0f, v0, //
        1.0f,  -1.0f, 1.0f, v0, //
        -1.0f, 1.0f,  0.0f, v1, //
        1.0f,  1.0f,  1.0f, v1,
    };
    glUseProgram(mBlit);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glBindSampler(0, linear ? mSamplerLinear : mSamplerNearest);
    if (blend)
    {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    else
    {
        glDisable(GL_BLEND);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glDisableVertexAttribArray(2);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(f32), quad);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(f32), quad + 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    mStateValid = false;
}

void VGLRenderer::CompositeSurface(const u16* pPixels, s32 pitchBytes, s32 width, s32 height, u16 key)
{
    if (!mReady || !pPixels)
    {
        return;
    }
    Flush();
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
    glUseProgram(mBlit);
    glUniform3f(mUniGamma, 1.0f, 1.0f, 1.0f);
    // The surface's top row on the target's first, as the scene's.
    DrawQuad(mSurfaceTex, 0.0f, 1.0f, true, false);
}

void VGLRenderer::FinishFrame()
{
    if (!mReady)
    {
        return;
    }
    Flush();
    // A clip left set must not cut the next frame's clear.
    mClipping = false;
    ApplyClip();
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
    Scissor(false, 0, 0, 0, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, drawableW, drawableH);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    s32 x, y, w, h;
    Letterbox(mLogicalW, mLogicalH, drawableW, drawableH, &x, &y, &w, &h);
    glViewport(x, y, w, h);
    glUseProgram(mBlit);
    glUniform3f(mUniGamma, mGamma[0], mGamma[1], mGamma[2]);
    const bool exact = (w == mTargetW && h == mTargetH) || (w % mTargetW == 0 && h % mTargetH == 0);
    // The target's first row is the frame's top.
    DrawQuad(mFboTex, 1.0f, 0.0f, false, !exact);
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
    glUseProgram(mBlit);
    glUniform3f(mUniGamma, mGamma[0], mGamma[1], mGamma[2]);
    DrawQuad(mImageTex, 1.0f, 0.0f, false, !(w % width == 0 && h % height == 0));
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
