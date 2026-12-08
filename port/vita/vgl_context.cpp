// The Vita's context of CreateGLContext: vitaGL on the 960x544 screen. SDL's window holds no OpenGL context there
// (its Vita driver has none without the PVR drivers): it only gives the input and the screen's size.
#include "../renderer/gl_context.hpp"
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_messagebox.h>
#include <psp2/common_dialog.h>
#include <psp2/gxm.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/message_dialog.h>
#include <vitaGL.h>
#include <string>

namespace
{
const int kScreenW = 960;
const int kScreenH = 544;
// The screen's refresh period (59.94 Hz).
const unsigned long long kRefreshNs = 16683350ull;

bool sInit;
bool sVsync = true;

class VGLContext : public IGLContext
{
  public:
    void* GetProcAddress(const char* name) override { return reinterpret_cast<void*>(vglGetProcAddress(name)); }
    void GetDrawableSize(int* pW, int* pH) override
    {
        *pW = kScreenW;
        *pH = kScreenH;
    }
    void SwapBuffers() override { vglSwapBuffers(GL_FALSE); }
    void MakeCurrent() override {}
    void AdoptCurrent() override {}
    void ReleaseCurrent() override {}
};
} // namespace

void SetGLWindowAttributes()
{
}

const char* SetGLWindowFallbackAttributes()
{
    return NULL;
}

IGLContext* CreateGLContext(SDL_Window*, const char** ppError)
{
    if (!sInit)
    {
        SceKernelFreeMemorySizeInfo before = {};
        before.size = sizeof(before);
        sceKernelGetFreeMemorySize(&before);
        // vitaGL's pools from the memory left after newlib's heap (platform_vita.cpp), less 16 MB for the system's
        // own allocations (sound, the shader compiler); no MSAA. It returns whether it fell back to a smaller screen
        // size, not whether it started (GL_FALSE when all went well: the second run's "could not start").
        // The GPU's command rings at twice sceGxm's defaults (2.6 MB more): when one fills, the CPU waits inside a
        // draw call for the GPU to free it, and a frame of fire and smoke has thousands of small draws.
        vglSetVDMBufferSize(2 * SCE_GXM_DEFAULT_VDM_RING_BUFFER_SIZE);
        vglSetVertexBufferSize(2 * SCE_GXM_DEFAULT_VERTEX_RING_BUFFER_SIZE);
        vglSetFragmentBufferSize(2 * SCE_GXM_DEFAULT_FRAGMENT_RING_BUFFER_SIZE);
        if (vglInitExtended(0, kScreenW, kScreenH, 16 * 1024 * 1024, SCE_GXM_MULTISAMPLE_NONE))
        {
            SDL_Log("vitaGL: the screen is smaller than %dx%d", kScreenW, kScreenH);
        }
        vglWaitVblankStart(sVsync ? GL_TRUE : GL_FALSE);
        SceKernelFreeMemorySizeInfo after = {};
        after.size = sizeof(after);
        sceKernelGetFreeMemorySize(&after);
        SDL_Log("vitaGL: free memory before %d KB user, %d KB CDRAM, %d KB phycont; after %d KB, %d KB, %d KB",
                before.size_user / 1024, before.size_cdram / 1024, before.size_phycont / 1024, after.size_user / 1024,
                after.size_cdram / 1024, after.size_phycont / 1024);
        sInit = true;
    }
    return new VGLContext;
}

// VSYNC (video_port.cpp's port_ApplyVsync): the swap waits for the screen's refresh, and the frame loop presents on
// each one (port_SwapRefreshNs).
void port_VitaSetVsync(bool on)
{
    sVsync = on;
    if (sInit)
    {
        vglWaitVblankStart(on ? GL_TRUE : GL_FALSE);
    }
}

unsigned long long port_VitaRefreshNs()
{
    return sInit && sVsync ? kRefreshNs : 0;
}

// SDL_ShowSimpleMessageBox (CMakeLists.txt links its calls here). Before vitaGL starts, SDL's: it sets GXM up for the
// system's dialog and takes it down after. Once vitaGL runs, the dialog is drawn by vitaGL's swaps instead: SDL's sets up
// display buffers of its own on vitaGL's display queue, which crashed (the second run's crash).
extern "C" bool __real_SDL_ShowSimpleMessageBox(SDL_MessageBoxFlags flags, const char* title, const char* message,
                                                SDL_Window* window);

extern "C" bool __wrap_SDL_ShowSimpleMessageBox(SDL_MessageBoxFlags flags, const char* title, const char* message,
                                                SDL_Window* window)
{
    if (!sInit)
    {
        return __real_SDL_ShowSimpleMessageBox(flags, title, message, window);
    }
    std::string text = std::string(title ? title : "") + "\n\n" + (message ? message : "");
    // The dialog takes 512 bytes of UTF-8 with the end: cut before a character, not inside one.
    if (text.size() >= SCE_MSG_DIALOG_USER_MSG_SIZE)
    {
        size_t end = SCE_MSG_DIALOG_USER_MSG_SIZE - 1;
        while (end > 0 && (text[end] & 0xC0) == 0x80)
        {
            end--;
        }
        text.resize(end);
    }
    SceMsgDialogUserMessageParam user = {};
    user.buttonType = SCE_MSG_DIALOG_BUTTON_TYPE_OK;
    user.msg = reinterpret_cast<const SceChar8*>(text.c_str());
    SceMsgDialogParam param;
    sceMsgDialogParamInit(&param);
    param.mode = SCE_MSG_DIALOG_MODE_USER_MSG;
    param.userMsgParam = &user;
    const int result = sceMsgDialogInit(&param);
    if (result < 0)
    {
        return SDL_SetError("sceMsgDialogInit: 0x%08x", (unsigned)result);
    }
    // Over a black screen; the renderer's framebuffer, viewport and scissor as they were after.
    GLint fbo = 0;
    GLint viewport[4] = {0, 0, kScreenW, kScreenH};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
    glGetIntegerv(GL_VIEWPORT, viewport);
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, kScreenW, kScreenH);
    glDisable(GL_SCISSOR_TEST);
    while (sceMsgDialogGetStatus() == SCE_COMMON_DIALOG_STATUS_RUNNING)
    {
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        vglSwapBuffers(GL_TRUE);
    }
    sceMsgDialogTerm();
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)fbo);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    if (scissor)
    {
        glEnable(GL_SCISSOR_TEST);
    }
    return true;
}
