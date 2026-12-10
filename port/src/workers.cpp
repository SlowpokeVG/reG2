#include "workers.hpp"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>
#if defined(__vita__)
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#endif

namespace PortWorkers
{
namespace
{
struct Worker
{
    SDL_Thread* mpThread;
    SDL_Semaphore* mpStart;
    s32 mPart;  // the part of the job it is given
    s32 mCore;  // the core it is meant for (1 or 2)
    s32 mMask;  // its cores, as the Vita reads them back once pinned (0 elsewhere or not read)
    bool mPinned;
};

const s32 kWorkers = kMaxParts - 1;
Worker sWorkers[kWorkers];
s32 sCount; // the workers made
bool sTried;
SDL_Semaphore* sDone;

Job sJob;
void* sContext;
s32 sParts;
Part sLast[kMaxParts];
s32 sLastParts;

unsigned long long NowUs()
{
#if defined(__vita__)
    return sceKernelGetProcessTimeWide();
#else
    return SDL_GetTicksNS() / 1000;
#endif
}

// The core the calling thread runs on, -1 not known
s32 CurrentCpu()
{
#if defined(__vita__)
    SceKernelThreadInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    return sceKernelGetThreadInfo(sceKernelGetThreadId(), &info) >= 0 ? info.currentCpuId : -1;
#else
    return -1;
#endif
}

void RunPart(s32 part)
{
    const unsigned long long start = NowUs();
    sJob(sContext, part, sParts);
    sLast[part].mUs = NowUs() - start;
    sLast[part].mCpu = CurrentCpu();
}

int SDLCALL WorkerMain(void* pWorker)
{
    Worker& w = *static_cast<Worker*>(pWorker);
#if defined(__vita__)
    const SceUID self = sceKernelGetThreadId();
    w.mPinned = sceKernelChangeThreadCpuAffinityMask(self, SCE_KERNEL_CPU_MASK_USER_0 << w.mCore) >= 0;
    w.mMask = sceKernelGetThreadCpuAffinityMask(self);
#endif
    SDL_SignalSemaphore(sDone); // started (and pinned)
    for (;;)
    {
        SDL_WaitSemaphore(w.mpStart);
        RunPart(w.mPart);
        SDL_SignalSemaphore(sDone);
    }
    return 0;
}

// The workers made at the first job, kept to the end
void Start()
{
    if (sTried)
    {
        return;
    }
    sTried = true;
    sDone = SDL_CreateSemaphore(0);
    if (!sDone)
    {
        return;
    }
    for (s32 i = 0; i < kWorkers; i++)
    {
        Worker& w = sWorkers[sCount];
        memset(&w, 0, sizeof(w));
        w.mCore = i + 1;
        w.mpStart = SDL_CreateSemaphore(0);
        if (!w.mpStart)
        {
            continue;
        }
        w.mpThread = SDL_CreateThread(WorkerMain, i ? "port worker 2" : "port worker 1", &w);
        if (!w.mpThread)
        {
            SDL_DestroySemaphore(w.mpStart);
            continue;
        }
        sCount++;
    }
    for (s32 i = 0; i < sCount; i++)
    {
        SDL_WaitSemaphore(sDone);
    }
    char text[300];
    Describe(text, sizeof(text));
    SDL_Log("%s", text);
}
} // namespace

void Run(Job job, void* pContext, s32 parts)
{
    parts = parts < 1 ? 1 : (parts > kMaxParts ? kMaxParts : parts);
    Start();
    sJob = job;
    sContext = pContext;
    sParts = parts;
    s32 sent = 0;
    for (; sent < sCount && sent + 1 < parts; sent++)
    {
        sWorkers[sent].mPart = sent + 1;
        SDL_SignalSemaphore(sWorkers[sent].mpStart);
    }
    RunPart(0);
    for (s32 part = sent + 1; part < parts; part++)
    {
        RunPart(part);
    }
    for (s32 i = 0; i < sent; i++)
    {
        SDL_WaitSemaphore(sDone);
    }
    sLastParts = parts;
}

s32 LastParts(Part* pOut)
{
    memcpy(pOut, sLast, sizeof(sLast));
    return sLastParts;
}

void Describe(char* pOut, size_t size)
{
#if defined(__vita__)
    const SceUID self = sceKernelGetThreadId();
    SceKernelThreadInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    const bool known = sceKernelGetThreadInfo(self, &info) >= 0;
    s32 n = snprintf(pOut, size, "workers: %d made; the main thread's cores 0x%x (0x%x at its start), on core %d", sCount,
                     known ? static_cast<unsigned>(info.currentCpuAffinityMask) : 0u,
                     known ? static_cast<unsigned>(info.initCpuAffinityMask) : 0u, known ? static_cast<int>(info.currentCpuId) : -1);
    for (s32 i = 0; i < sCount && n > 0 && static_cast<size_t>(n) < size; i++)
    {
        n += snprintf(pOut + n, size - n, "; worker %d %s to core %d, its cores 0x%x", i + 1, sWorkers[i].mPinned ? "pinned" : "NOT pinned",
                      sWorkers[i].mCore, static_cast<unsigned>(sWorkers[i].mMask));
    }
#else
    snprintf(pOut, size, "workers: %d made", sCount);
#endif
}
} // namespace PortWorkers
