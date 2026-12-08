// The Vita's context of CreateGLContext: vitaGL on the 960x544 screen. SDL's window holds no OpenGL context there
// (its Vita driver has none without the PVR drivers): it only gives the input and the screen's size.
#include "../renderer/gl_context.hpp"
#include <SDL3/SDL_log.h>
#include <psp2/kernel/sysmem.h>
#include <vitaGL.h>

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
        // own allocations (sound, the shader compiler); no MSAA.
        if (!vglInitExtended(0, kScreenW, kScreenH, 16 * 1024 * 1024, SCE_GXM_MULTISAMPLE_NONE))
        {
            *ppError = "vitaGL could not start";
            return NULL;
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
