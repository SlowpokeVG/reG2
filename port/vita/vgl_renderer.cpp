#include "vgl_renderer.hpp"
#include <SDL3/SDL_log.h>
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
// GLRenderer's faithful shaders: the vertex positions in logical pixels with 1/w, the D3D pixel centre offset, the
// alpha test and the texture times the vertex colour. uXform: 2 / the logical size, the offset. uFlags: the alpha
// test, the texture.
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
    "    vec4 tc = uFlags.y > 0.5 ? texture2D(uTex, vUV) : vec4(1.0);\n"
    "    if (uFlags.x > 0.5 && tc.a < 0.5) discard;\n"
    "    gl_FragColor = tc * vCol;\n"
    "}\n";

// The enhanced scene program: GLRenderer's kSceneVS and kSceneFS without ambient occlusion, its bloom output as the
// alpha written (uFlags.z: 0 an opaque draw's none, 1 the blend's, 2 an additive draw's brightness) and its soft shadows
// drawn straight into the scene (uFlags.w). The world position, the colour before lighting, then the shade, lit (1, 2
// a tinted particle) and occlusion.
const char* kLitVS =
    "attribute vec3 aPos;\n"
    "attribute vec4 aCol;\n"
    "attribute vec2 aUV;\n"
    "attribute vec3 aWorld;\n"
    "attribute vec4 aUnlit;\n"
    "attribute vec3 aExtra;\n"
    "uniform vec4 uXform;\n"
    "varying vec4 vCol;\n"
    "varying vec2 vUV;\n"
    "varying vec3 vWorld;\n"
    "varying vec4 vUnlit;\n"
    "varying vec3 vExtra;\n"
    "void main()\n"
    "{\n"
    "    float w = 1.0 / max(aPos.z, 1e-7);\n"
    "    vec2 p = (aPos.xy + uXform.zw) * uXform.xy;\n"
    "    gl_Position = vec4((p.x - 1.0) * w, (p.y - 1.0) * w, 0.0, w);\n"
    "    vCol = aCol;\n"
    "    vUV = aUV;\n"
    "    vWorld = aWorld;\n"
    "    vUnlit = aUnlit;\n"
    "    vExtra = aExtra;\n"
    "}\n";

// Per pixel lighting is the original's LightVertex formula with a real square root, the beams as Beam in gbh_api.cpp.
// The lights: uLightPos xyz and radius, uLightCol rgb times brightness and the height it fades out above, uLightDir a
// beam's direction xy, its width and 1 for a beam; uLightCount.x of them. uAmbient: 0 to 255, then how far it takes on
// the unlit colour. A shadow takes away the ambient light and half of the lights' (as in gbh_api.cpp); its blur radius
// is the vertex red (texels * 32), the texture's alpha averaged over 5 x 5 points of that square.
const char* kLitFS =
    "precision highp float;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec4 uFlags;\n"
    "uniform vec4 uTexSize;\n"
    "uniform vec4 uAmbient;\n"
    "uniform vec4 uLightCount;\n"
    "uniform vec4 uLightPos[16];\n"
    "uniform vec4 uLightCol[16];\n"
    "uniform vec4 uLightDir[16];\n"
    "varying vec4 vCol;\n"
    "varying vec2 vUV;\n"
    "varying vec3 vWorld;\n"
    "varying vec4 vUnlit;\n"
    "varying vec3 vExtra;\n"
    "void main()\n"
    "{\n"
    "    vec3 points = vec3(0.0);\n"
    "    vec3 beams = vec3(0.0);\n"
    "    if (vExtra.y > 0.5)\n"
    "    {\n"
    // A particle (lit 2) is above the lights' ceilings.
    "        float smoke = vExtra.y > 1.5 ? 1.0 : 0.0;\n"
    "        for (int i = 0; i < 16; i++)\n"
    "        {\n"
    "            if (float(i) >= uLightCount.x) break;\n"
    "            vec4 lp = uLightPos[i];\n"
    "            vec3 d = vWorld - lp.xyz;\n"
    "            float d2 = dot(d, d);\n"
    "            float r = lp.w;\n"
    "            if (d2 <= r * r)\n"
    "            {\n"
    "                vec4 lc = uLightCol[i];\n"
    "                vec4 ld = uLightDir[i];\n"
    "                float below = max(1.0 - smoothstep(lc.w, lc.w + 0.4, vWorld.z), smoke);\n"
    "                if (ld.w > 0.0)\n"
    "                {\n"
    "                    float flat2 = dot(d.xy, d.xy);\n"
    "                    float along = dot(d.xy, ld.xy);\n"
    "                    float ahead = max(along, 0.0);\n"
    "                    float sigma = ld.z + 0.58 * ahead;\n"
    "                    float cone = exp(-ahead / (0.33 * r)) * exp(-max(flat2 - along * along, 0.0) / (2.0 * sigma * sigma));\n"
    "                    float glow = exp(-flat2 / 0.0288);\n"
    "                    beams += lc.rgb * (smoothstep(-0.02, 0.08, along) * (1.0 - smoothstep(0.7 * r, r, along)) * (cone + glow) * below);\n"
    "                }\n"
    "                else\n"
    "                {\n"
    "                    points += lc.rgb * ((r - sqrt(d2)) / max(r, 1e-6) * below);\n"
    "                }\n"
    "            }\n"
    "        }\n"
    "    }\n"
    // kSpotCap in gbh_api.cpp.
    "    vec3 lsum = points + min(beams, vec3(0.6));\n"
    "    if (uFlags.w > 0.5)\n"
    "    {\n"
    "        vec2 stepUV = vec2(vCol.r * 255.0 / 64.0) / uTexSize.xy;\n"
    "        float sum = 0.0;\n"
    "        for (int y = -2; y <= 2; y++)\n"
    "        {\n"
    "            for (int x = -2; x <= 2; x++)\n"
    "            {\n"
    "                vec2 p = vUV + vec2(float(x), float(y)) * stepUV;\n"
    "                vec2 inside = step(vec2(0.0), p) * step(p, vec2(1.0));\n"
    "                sum += texture2D(uTex, p).a * inside.x * inside.y;\n"
    "            }\n"
    "        }\n"
    "        float a = sum / 25.0 * vCol.a;\n"
    "        if (vExtra.y > 0.5)\n"
    "        {\n"
    "            vec3 l = min(255.0 * lsum + uAmbient.rgb, vec3(255.0));\n"
    "            a *= 0.5 + 0.5 * min((uAmbient.r + uAmbient.g + uAmbient.b) / max(l.r + l.g + l.b, 1.0), 1.0);\n"
    "        }\n"
    "        gl_FragColor = vec4(0.0, 0.0, 0.0, a);\n"
    "        return;\n"
    "    }\n"
    "    vec4 tc = uFlags.y > 0.5 ? texture2D(uTex, vUV) : vec4(1.0);\n"
    "    if (uFlags.x > 0.5 && tc.a < 0.5) discard;\n"
    "    vec4 c = vCol;\n"
    "    if (vExtra.y > 0.5)\n"
    "    {\n"
    // A tinted particle takes twice the lights (they light it through, not only its surface), its colour times the
    // ambient light, and may be lit up to 3 times its colour.
    "        float tinted = vExtra.y > 1.5 ? 1.0 : 0.0;\n"
    "        vec3 shaded = vExtra.x * vUnlit.rgb * 255.0 * lsum * (1.0 + tinted) + uAmbient.rgb * (1.0 - mix(uAmbient.w, 1.0, tinted) * (1.0 - vUnlit.rgb));\n"
    "        c = vec4(min(shaded / 255.0, vec3(1.0 + 2.0 * tinted)), vUnlit.a);\n"
    "    }\n"
    "    vec4 o = tc * c;\n"
    // A little of a beam's light as haze, on top of lighting the texture.
    "    if (vExtra.y > 0.5) o.rgb += min(beams * 0.12, vec3(0.3)) * tc.a;\n"
    "    if (uFlags.z > 1.5) o.a = max(o.r, max(o.g, o.b));\n"
    "    else if (uFlags.z < 0.5) o.a = 0.0;\n"
    "    gl_FragColor = o;\n"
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

// Bloom, as GLRenderer's: a 4x4 box down (four bilinear taps) of the colour under the mask, a separable 9 tap gaussian,
// added as the frame is shown.
const char* kDownFS =
    "precision highp float;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec4 uTexel;\n"
    "varying vec2 vUV;\n"
    "vec3 Masked(vec2 uv)\n"
    "{\n"
    "    vec4 c = texture2D(uTex, uv);\n"
    "    return c.rgb * c.a;\n"
    "}\n"
    "void main()\n"
    "{\n"
    "    vec3 c = Masked(vUV + uTexel.xy * vec2(-1.0, -1.0)) + Masked(vUV + uTexel.xy * vec2(1.0, -1.0)) +\n"
    "             Masked(vUV + uTexel.xy * vec2(-1.0, 1.0)) + Masked(vUV + uTexel.xy * vec2(1.0, 1.0));\n"
    "    gl_FragColor = vec4(c * 0.25, 1.0);\n"
    "}\n";

const char* kBlurFS =
    "precision highp float;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec4 uStep;\n"
    "varying vec2 vUV;\n"
    "void main()\n"
    "{\n"
    "    vec2 o = uStep.xy;\n"
    "    vec4 c = texture2D(uTex, vUV) * 0.227027;\n"
    "    c += (texture2D(uTex, vUV + o) + texture2D(uTex, vUV - o)) * 0.1945946;\n"
    "    c += (texture2D(uTex, vUV + o * 2.0) + texture2D(uTex, vUV - o * 2.0)) * 0.1216216;\n"
    "    c += (texture2D(uTex, vUV + o * 3.0) + texture2D(uTex, vUV - o * 3.0)) * 0.054054;\n"
    "    c += (texture2D(uTex, vUV + o * 4.0) + texture2D(uTex, vUV - o * 4.0)) * 0.016216;\n"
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

const s32 kMaxBatchVerts = 6 * 4096;
const s32 kScreenW = 960;
const s32 kScreenH = 544;
// The batch's texture has mip levels and is filtered (with the RenderStateBits of a batch's state).
const u32 kStateMipmap = 1u << 31;
// DrawLit's groups: squares of this many world blocks a side.
const f32 kLightCell = 2.0f;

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
// at the edges (GLRenderer's Downsample weighs by alpha instead).
void Dilate(const u32* pSrc, s32 w, s32 h, std::vector<u32>& out)
{
    static std::vector<u8> sFilled;
    static std::vector<u8> sNext;
    const size_t n = (size_t)w * h;
    out.assign(pSrc, pSrc + n);
    sFilled.resize(n);
    for (size_t i = 0; i < n; i++)
    {
        sFilled[i] = (pSrc[i] >> 24) != 0;
    }
    for (int pass = 0; pass < 2; pass++)
    {
        sNext = sFilled;
        for (s32 y = 0; y < h; y++)
        {
            for (s32 x = 0; x < w; x++)
            {
                const size_t i = (size_t)y * w + x;
                if (sFilled[i])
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
                if (count)
                {
                    out[i] = ((sum[0] + count / 2) / count) | (((sum[1] + count / 2) / count) << 8) | (((sum[2] + count / 2) / count) << 16);
                    sNext[i] = 1;
                }
            }
        }
        sFilled.swap(sNext);
    }
}

// A float's order as an unsigned key: for those not below 0.
u32 FloatKey(f32 f)
{
    u32 key;
    memcpy(&key, &f, sizeof(key));
    return key;
}
} // namespace

VGLRenderer::VGLRenderer()
    : mReady(false), mLogicalW(640), mLogicalH(480), mTargetW(640), mTargetH(480), mDrawableW(kScreenW), mDrawableH(kScreenH),
      mClipping(false), mScissorOn(false), mFbo(0), mFboTex(0), mDepth(0), mpScene(&mFaithful), mLitError(""), mBlit(0),
      mUniGamma(-1), mSamplerNearest(0), mSamplerLinear(0), mSamplerMip(0), mWhiteTex(0), mSurfaceTex(0), mSurfaceW(0),
      mSurfaceH(0), mImageTex(0), mImageW(0), mImageH(0), mDown(0), mBlur(0), mCompose(0), mUniDownTexel(-1),
      mUniBlurStep(-1), mUniComposeGamma(-1), mBloomW(0), mBloomH(0), mBloomValid(false), mLightsGeneration(1),
      mUploadedGeneration(0), mUploadedCount(-1), mBatchTex(0), mBatchState(0), mAppliedState(0), mStateValid(false),
      mOffsetX(0.5f - 1.0f / 2048.0f), mOffsetY(0.5f - 1.0f / 2048.0f), mSmoothMagnify(false), mDrawCalls(0), mUploads(0),
      mVertices(0)
{
    memset(mClip, 0, sizeof(mClip));
    memset(mScissor, 0, sizeof(mScissor));
    memset(mXform, 0, sizeof(mXform));
    memset(&mFaithful, 0, sizeof(mFaithful));
    memset(&mLit, 0, sizeof(mLit));
    memset(mBloomFbo, 0, sizeof(mBloomFbo));
    memset(mBloomTex, 0, sizeof(mBloomTex));
    memset(mUploaded, 0, sizeof(mUploaded));
    mGamma[0] = mGamma[1] = mGamma[2] = 1.0f;
    mAmbient[0] = mAmbient[1] = mAmbient[2] = 255.0f;
    mAmbient[3] = 0.0f;
}

VGLRenderer::~VGLRenderer()
{
    Shutdown();
}

bool VGLRenderer::Init(void* (*)(const char*), const char** ppError)
{
    static const char* const kSceneAttribs[] = {"aPos", "aCol", "aUV", "aWorld", "aUnlit", "aExtra"};
    static const char* const kBlitAttribs[] = {"aPos", "aUV"};
    const auto Uniforms = [](SceneProgram* p)
    {
        p->mXform = glGetUniformLocation(p->mId, "uXform");
        p->mFlags = glGetUniformLocation(p->mId, "uFlags");
        p->mTexSize = glGetUniformLocation(p->mId, "uTexSize");
        p->mAmbient = glGetUniformLocation(p->mId, "uAmbient");
        p->mLightCount = glGetUniformLocation(p->mId, "uLightCount");
        p->mLightPos = glGetUniformLocation(p->mId, "uLightPos");
        p->mLightCol = glGetUniformLocation(p->mId, "uLightCol");
        p->mLightDir = glGetUniformLocation(p->mId, "uLightDir");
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

    // The enhanced programs: without them, the original's look.
    static char sLitError[256];
    const char* pError = "";
    mLit.mId = Link(kLitVS, kLitFS, kSceneAttribs, 6, &pError);
    if (mLit.mId)
    {
        Uniforms(&mLit);
        mLitError = "";
    }
    else
    {
        snprintf(sLitError, sizeof(sLitError), "the enhanced scene program: %s", pError);
        mLitError = sLitError;
        SDL_Log("vitaGL renderer: no per pixel lighting, soft shadows or bloom, %s", sLitError);
    }
    mUploadedCount = -1;
    pError = "";
    mDown = Link(kBlitVS, kDownFS, kBlitAttribs, 2, &pError);
    mBlur = mDown ? Link(kBlitVS, kBlurFS, kBlitAttribs, 2, &pError) : 0;
    mCompose = mBlur ? Link(kBlitVS, kComposeFS, kBlitAttribs, 2, &pError) : 0;
    if (mCompose)
    {
        mUniDownTexel = glGetUniformLocation(mDown, "uTexel");
        mUniBlurStep = glGetUniformLocation(mBlur, "uStep");
        mUniComposeGamma = glGetUniformLocation(mCompose, "uGammaBloom");
        glUseProgram(mCompose);
        glUniform1i(glGetUniformLocation(mCompose, "uBloom"), 1);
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
        glGenFramebuffers(2, mBloomFbo);
        glGenTextures(2, mBloomTex);
    }
    mReady = true;
    UpdateTargetSize();
    CreateTarget();
    Clear(0, 0, 0, 0, 0, 0, 0);
    SDL_Log("vitaGL renderer: target %dx%d for a %dx%d frame; enhanced scene program %s, bloom %s", mTargetW, mTargetH,
            mLogicalW, mLogicalH, mLit.mId ? "ready" : "none", mCompose ? "ready" : "none");
    return true;
}

void VGLRenderer::Shutdown()
{
    mBatch.clear();
    if (!mFaithful.mId && !mBlit && !mReady)
    {
        return;
    }
    const GLuint textures[6] = {mFboTex, mWhiteTex, mSurfaceTex, mImageTex, mBloomTex[0], mBloomTex[1]};
    for (GLuint t : textures)
    {
        if (t)
        {
            glDeleteTextures(1, &t);
        }
    }
    const GLuint framebuffers[3] = {mFbo, mBloomFbo[0], mBloomFbo[1]};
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
    const GLuint programs[6] = {mFaithful.mId, mLit.mId, mBlit, mDown, mBlur, mCompose};
    for (GLuint program : programs)
    {
        if (program)
        {
            glDeleteProgram(program);
        }
    }
    memset(&mFaithful, 0, sizeof(mFaithful));
    memset(&mLit, 0, sizeof(mLit));
    mpScene = &mFaithful;
    mFbo = mFboTex = mDepth = mWhiteTex = mSurfaceTex = mImageTex = mBlit = mDown = mBlur = mCompose = 0;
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
    // Trilinear for anisotropic (vitaGL has no anisotropic filtering), bilinear for sharp bilinear; none of MSAA.
    RenderOptions options = asked;
    options.mMsaa = 0;
    options.mTextureFilter = options.mTextureFilter == 4 ? 0 : options.mTextureFilter;
    if (mReady && !mLit.mId)
    {
        // Bloom and soft shadows need what the enhanced scene program writes.
        options.mBloom = 0.0f;
        options.mPerPixelLighting = false;
        options.mSoftShadows = false;
    }
    if (mReady && !mCompose)
    {
        options.mBloom = 0.0f;
    }
    Flush();
    mOptions = options;
    mpScene = mLit.mId && (options.mPerPixelLighting || options.mBloom > 0.0f || options.mSoftShadows) ? &mLit : &mFaithful;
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

// A quarter of the scene's size a side, twice: the blur goes from one to the other and back.
void VGLRenderer::CreateBloomTargets()
{
    mBloomValid = false;
    if (!mCompose)
    {
        return;
    }
    mBloomW = (mTargetW + 3) / 4;
    mBloomH = (mTargetH + 3) / 4;
    for (int i = 0; i < 2; i++)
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
    return pTex;
}

// With trilinear filtering, mip levels made by vitaGL (glGenerateMipmap) for the textures of whole powers of two.
void VGLRenderer::UploadTexture(RTexture* pTex, s32 width, s32 height, const u32* pRgba, RMipmaps mipmaps)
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
    const bool powers = !(width & (width - 1)) && !(height & (height - 1));
    const bool mips = mipmaps != RMIP_NONE && mOptions.Mipmaps() && powers && width > 1 && height > 1;
    const u32* pData = pRgba;
    if (mips && mipmaps == RMIP_ALPHA)
    {
        Dilate(pRgba, width, height, mDilated);
        pData = &mDilated[0];
    }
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

void VGLRenderer::SetLights(const RLight* pLights, s32 count, const f32* pAmbient, f32 unlitAmbient)
{
    Flush();
    mLights.assign(pLights, pLights + (count > 0 ? count : 0));
    mAmbient[0] = pAmbient[0];
    mAmbient[1] = pAmbient[1];
    mAmbient[2] = pAmbient[2];
    mAmbient[3] = unlitAmbient;
    mLightsGeneration++;
}

// The blending keeps the scene's alpha as the bloom's mask: additive draws add their brightness to it, the others take it
// away where they cover, as GLRenderer's bloom target.
void VGLRenderer::ApplyState(u32 state)
{
    if (mStateValid && state == mAppliedState)
    {
        return;
    }
    f32 alphaWritten = 0.0f;
    if (state & RS_BLEND_ADD)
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
    glUniform4f(mpScene->mFlags, (state & RS_ALPHA_TEST) ? 1.0f : 0.0f, (state & RS_NO_TEXTURE) ? 0.0f : 1.0f, alphaWritten,
                (state & RS_SHADOW) ? 1.0f : 0.0f);
    glBindSampler(0, (state & kStateMipmap) ? mSamplerMip : ((state & RS_FILTER_LINEAR) ? mSamplerLinear : mSamplerNearest));
    const f32 offX = (state & RS_PIXEL_EXACT) ? 0.0f : mOffsetX;
    const f32 offY = (state & RS_PIXEL_EXACT) ? 0.0f : mOffsetY;
    const f32 xform[4] = {2.0f / mLogicalW, 2.0f / mLogicalH, offX, offY};
    if (memcmp(xform, mXform, sizeof(xform)) != 0)
    {
        memcpy(mXform, xform, sizeof(xform));
        glUniform4fv(mpScene->mXform, 1, mXform);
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
    mBatch.insert(mBatch.end(), pVerts, pVerts + count);
}

void VGLRenderer::SetAttributes(const RVertex* p)
{
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(RVertex), &p->x);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(RVertex), &p->rgba);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(RVertex), &p->u);
    if (mpScene == &mLit)
    {
        glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(RVertex), &p->wx);
        glVertexAttribPointer(4, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(RVertex), &p->unlit);
        glVertexAttribPointer(5, 3, GL_FLOAT, GL_FALSE, sizeof(RVertex), &p->shade);
    }
}

void VGLRenderer::Flush()
{
    if (mBatch.empty() || !mReady)
    {
        mBatch.clear();
        return;
    }
    const bool lit = mpScene == &mLit;
    if (!mStateValid)
    {
        BindTarget();
        glUseProgram(mpScene->mId);
        glActiveTexture(GL_TEXTURE0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        for (int i = 0; i < 6; i++)
        {
            if (i < (lit ? 6 : 3))
            {
                glEnableVertexAttribArray(i);
            }
            else
            {
                glDisableVertexAttribArray(i);
            }
        }
        mXform[0] = 0.0f; // the uniform is set again
    }
    glBindTexture(GL_TEXTURE_2D, mBatchTex ? mBatchTex->mId : mWhiteTex);
    u32 state = mOptions.mTextureFilter == 3 && !mSmoothMagnify ? mBatchState & ~RS_FILTER_LINEAR : mBatchState;
    if ((state & RS_FILTER_LINEAR) && mBatchTex && mBatchTex->mLevels > 1)
    {
        state |= kStateMipmap;
    }
    ApplyState(state);
    const s32 count = (s32)mBatch.size();
    if (lit)
    {
        if ((state & RS_SHADOW) && mBatchTex)
        {
            glUniform4f(mLit.mTexSize, (f32)mBatchTex->mWidth, (f32)mBatchTex->mHeight, 0.0f, 0.0f);
        }
        DrawLit(count);
    }
    else
    {
        SetAttributes(&mBatch[0]);
        glDrawArrays(GL_TRIANGLES, 0, count);
        mDrawCalls++;
    }
    mVertices += (u32)count;
    mBatch.clear();
}

s32 VGLRenderer::SelectLights(const f32* pBox, u16* pOut)
{
    static std::vector<unsigned long long> sNear;
    sNear.clear();
    for (size_t i = 0; i < mLights.size(); i++)
    {
        const RLight& l = mLights[i];
        const f32 dx = std::max(std::max(pBox[0] - l.x, l.x - pBox[2]), 0.0f);
        const f32 dy = std::max(std::max(pBox[1] - l.y, l.y - pBox[3]), 0.0f);
        const f32 d2 = dx * dx + dy * dy;
        if (l.radius > 0.0f && d2 <= l.radius * l.radius)
        {
            sNear.push_back((unsigned long long)FloatKey(d2) << 32 | (u32)i);
        }
    }
    const s32 n = (s32)sNear.size();
    if (n > kShaderLights)
    {
        std::partial_sort(sNear.begin(), sNear.begin() + kShaderLights, sNear.end());
    }
    for (s32 k = 0; k < n && k < kShaderLights; k++)
    {
        pOut[k] = (u16)(sNear[k] & 0xFFFFu);
    }
    return n;
}

void VGLRenderer::UploadLights(const u16* pIndices, s32 count)
{
    count = count < kShaderLights ? count : kShaderLights;
    if (mUploadedGeneration == mLightsGeneration && count == mUploadedCount && memcmp(pIndices, mUploaded, count * sizeof(u16)) == 0)
    {
        return;
    }
    if (mUploadedGeneration != mLightsGeneration)
    {
        glUniform4fv(mLit.mAmbient, 1, mAmbient);
    }
    f32 pos[kShaderLights * 4];
    f32 col[kShaderLights * 4];
    f32 dir[kShaderLights * 4];
    for (s32 k = 0; k < count; k++)
    {
        const RLight& l = mLights[pIndices[k]];
        const f32 p[4] = {l.x, l.y, l.z, l.radius};
        const f32 c[4] = {l.r, l.g, l.b, l.ceiling};
        const f32 d[4] = {l.dx, l.dy, l.width, l.beam};
        memcpy(&pos[k * 4], p, sizeof(p));
        memcpy(&col[k * 4], c, sizeof(c));
        memcpy(&dir[k * 4], d, sizeof(d));
    }
    if (count > 0)
    {
        glUniform4fv(mLit.mLightPos, count, pos);
        glUniform4fv(mLit.mLightCol, count, col);
        glUniform4fv(mLit.mLightDir, count, dir);
    }
    glUniform4f(mLit.mLightCount, (f32)count, 0.0f, 0.0f, 0.0f);
    mUploadedGeneration = mLightsGeneration;
    mUploadedCount = count;
    memcpy(mUploaded, pIndices, count * sizeof(u16));
}

void VGLRenderer::DrawLit(s32 count)
{
    const RVertex* pVerts = &mBatch[0];
    f32 box[4] = {1e30f, 1e30f, -1e30f, -1e30f};
    bool any = false;
    for (s32 i = 0; i < count; i++)
    {
        const RVertex& v = pVerts[i];
        if (v.lit > 0.5f)
        {
            any = true;
            box[0] = std::min(box[0], v.wx);
            box[1] = std::min(box[1], v.wy);
            box[2] = std::max(box[2], v.wx);
            box[3] = std::max(box[3], v.wy);
        }
    }
    u16 indices[kShaderLights];
    const s32 n = any ? SelectLights(box, indices) : 0;
    if (n <= kShaderLights)
    {
        UploadLights(indices, n);
        SetAttributes(pVerts);
        glDrawArrays(GL_TRIANGLES, 0, count);
        mDrawCalls++;
        return;
    }
    // Too many lights for one draw: the triangles by the cell of their middle, each cell's with the lights near it.
    const s32 triangles = count / 3;
    mOrder.resize(triangles);
    for (s32 t = 0; t < triangles; t++)
    {
        const RVertex* v = pVerts + 3 * t;
        const s32 cx = (s32)floorf((v[0].wx + v[1].wx + v[2].wx) / (3.0f * kLightCell));
        const s32 cy = (s32)floorf((v[0].wy + v[1].wy + v[2].wy) / (3.0f * kLightCell));
        // 14 bits a cell's coordinate, 0 at -8192.
        const u32 cell = ((u32)(cy + 8192) & 0x3FFFu) << 14 | ((u32)(cx + 8192) & 0x3FFFu);
        mOrder[t] = cell;
    }
    // A stable order of the triangles by cell: their drawing order within a cell is kept.
    static std::vector<unsigned long long> sKeys;
    sKeys.resize(triangles);
    for (s32 t = 0; t < triangles; t++)
    {
        sKeys[t] = (unsigned long long)mOrder[t] << 32 | (u32)t;
    }
    std::sort(sKeys.begin(), sKeys.end());
    mGrouped.resize((size_t)triangles * 3);
    for (s32 t = 0; t < triangles; t++)
    {
        memcpy(&mGrouped[(size_t)t * 3], pVerts + 3 * (sKeys[t] & 0xFFFFFFFFu), 3 * sizeof(RVertex));
    }
    SetAttributes(&mGrouped[0]);
    for (s32 first = 0; first < triangles;)
    {
        s32 end = first + 1;
        while (end < triangles && (sKeys[end] >> 32) == (sKeys[first] >> 32))
        {
            end++;
        }
        f32 cellBox[4] = {1e30f, 1e30f, -1e30f, -1e30f};
        bool cellLit = false;
        for (s32 i = first * 3; i < end * 3; i++)
        {
            const RVertex& v = mGrouped[i];
            if (v.lit > 0.5f)
            {
                cellLit = true;
                cellBox[0] = std::min(cellBox[0], v.wx);
                cellBox[1] = std::min(cellBox[1], v.wy);
                cellBox[2] = std::max(cellBox[2], v.wx);
                cellBox[3] = std::max(cellBox[3], v.wy);
            }
        }
        UploadLights(indices, cellLit ? SelectLights(cellBox, indices) : 0);
        glDrawArrays(GL_TRIANGLES, first * 3, (end - first) * 3);
        mDrawCalls++;
        first = end;
    }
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
    DrawQuad(mBlit, mSurfaceTex, 0.0f, 1.0f, true, false);
}

void VGLRenderer::FinishFrame()
{
    if (!mReady)
    {
        return;
    }
    Flush();
    // A clip left set must not cut the next frame's clear, nor the bloom's passes.
    mClipping = false;
    ApplyClip();
    mBloomValid = false;
    if (mOptions.mBloom <= 0.0f || !mCompose)
    {
        return;
    }
    // Each texture as the scene's, its first row at v 0.
    glBindFramebuffer(GL_FRAMEBUFFER, mBloomFbo[0]);
    glViewport(0, 0, mBloomW, mBloomH);
    glUseProgram(mDown);
    glUniform4f(mUniDownTexel, 1.0f / mTargetW, 1.0f / mTargetH, 0.0f, 0.0f);
    DrawQuad(mDown, mFboTex, 0.0f, 1.0f, false, true);
    glBindFramebuffer(GL_FRAMEBUFFER, mBloomFbo[1]);
    glUseProgram(mBlur);
    glUniform4f(mUniBlurStep, 1.0f / mBloomW, 0.0f, 0.0f, 0.0f);
    DrawQuad(mBlur, mBloomTex[0], 0.0f, 1.0f, false, true);
    glBindFramebuffer(GL_FRAMEBUFFER, mBloomFbo[0]);
    glUniform4f(mUniBlurStep, 0.0f, 1.0f / mBloomH, 0.0f, 0.0f);
    DrawQuad(mBlur, mBloomTex[1], 0.0f, 1.0f, false, true);
    mBloomValid = true;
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
    const bool exact = (w == mTargetW && h == mTargetH) || (w % mTargetW == 0 && h % mTargetH == 0);
    // The target's first row is the frame's top.
    if (mBloomValid && mOptions.mBloom > 0.0f)
    {
        glUseProgram(mCompose);
        glUniform4f(mUniComposeGamma, mGamma[0], mGamma[1], mGamma[2], mOptions.mBloom * 2.0f);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, mBloomTex[0]);
        glBindSampler(1, mSamplerLinear);
        DrawQuad(mCompose, mFboTex, 1.0f, 0.0f, false, !exact);
    }
    else
    {
        glUseProgram(mBlit);
        glUniform3f(mUniGamma, mGamma[0], mGamma[1], mGamma[2]);
        DrawQuad(mBlit, mFboTex, 1.0f, 0.0f, false, !exact);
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
    glUseProgram(mBlit);
    glUniform3f(mUniGamma, mGamma[0], mGamma[1], mGamma[2]);
    DrawQuad(mBlit, mImageTex, 1.0f, 0.0f, false, !(w % width == 0 && h % height == 0));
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
