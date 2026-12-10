#include "workers.hpp"
#include <SDL3/SDL.h>
#include <atomic>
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
    SDL_Semaphore* mpStart; // a part of Run's job given, or woken to pull (Wake)
    s32 mPart;  // the part of the job it is given
    s32 mCore;  // the core it is meant for (1 or 2)
    s32 mMask;  // its cores, as the Vita reads them back once pinned (0 elsewhere or not read)
    bool mPinned;
    std::atomic<bool> mJob;    // woken for a part of Run's job, not to pull
    std::atomic<bool> mAwake;  // pulling, or woken to: Wake signals its semaphore only when it sets this
    std::atomic<bool> mParked; // at its semaphore, or about to wait on it
};

const s32 kWorkers = kMaxParts - 1;
Worker sWorkers[kWorkers];
s32 sCount; // the workers made
bool sTried;
SDL_Semaphore* sDone;
#if defined(__vita__)
bool sMainPinned;
#endif

Job sJob;
void* sContext;
s32 sParts;
Part sLast[kMaxParts];
s32 sLastParts;

// The pulling's: sPullContext written before sPull, read after it
std::atomic<Pull> sPull;
void* sPullContext;

inline void CpuRelax()
{
#if defined(__arm__) || defined(__aarch64__)
    __asm__ __volatile__("yield");
#elif defined(__i386__) || defined(__x86_64__)
    __builtin_ia32_pause();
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

// Pulls while there is work, and kIdleUs more once there is none; returns to sleep, mAwake cleared.
void PullLoop(Worker& w)
{
    unsigned long long idleSince = 0;
    u32 spins = 0;
    for (;;)
    {
        const Pull pull = sPull.load(std::memory_order_acquire);
        if (!pull)
        {
            w.mAwake.store(false, std::memory_order_release);
            return; // stopped
        }
        if (pull(sPullContext, w.mCore))
        {
            idleSince = 0;
            spins = 0;
            continue;
        }
        if ((++spins & 63) == 0)
        {
            const unsigned long long now = NowUs();
            if (!idleSince)
            {
                idleSince = now;
            }
            else if (now - idleSince >= kIdleUs)
            {
                // To sleep. Work given while it went found Wake's check of it awake, and was left to it: taken first.
                w.mAwake.store(false, std::memory_order_release);
                if (!pull(sPullContext, w.mCore))
                {
                    return;
                }
                if (w.mAwake.exchange(true, std::memory_order_acq_rel))
                {
                    SDL_WaitSemaphore(w.mpStart); // Wake found it asleep and signalled: its signal taken
                }
                idleSince = 0;
                spins = 0;
                continue;
            }
        }
        CpuRelax();
    }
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
        w.mParked.store(true, std::memory_order_release);
        SDL_WaitSemaphore(w.mpStart);
        w.mParked.store(false, std::memory_order_relaxed);
        if (w.mJob.load(std::memory_order_acquire))
        {
            RunPart(w.mPart);
            w.mJob.store(false, std::memory_order_relaxed);
            SDL_SignalSemaphore(sDone);
            continue;
        }
        PullLoop(w);
    }
    return 0;
}

// The workers made at the first use, kept to the end; the main thread (the caller) pinned to core 0 on the Vita, so that
// it never shares a worker's core while its own is left to others.
void Start()
{
    if (sTried)
    {
        return;
    }
    sTried = true;
#if defined(__vita__)
    sMainPinned = sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), SCE_KERNEL_CPU_MASK_USER_0) >= 0;
#endif
    sDone = SDL_CreateSemaphore(0);
    if (!sDone)
    {
        return;
    }
    for (s32 i = 0; i < kWorkers; i++)
    {
        Worker& w = sWorkers[sCount];
        w.mpThread = NULL;
        w.mPart = 0;
        w.mMask = 0;
        w.mPinned = false;
        w.mJob.store(false);
        w.mAwake.store(false);
        w.mParked.store(false);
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
    char text[400];
    Describe(text, sizeof(text));
    SDL_Log("%s", text);
}
} // namespace

unsigned long long NowUs()
{
#if defined(__vita__)
    return sceKernelGetProcessTimeWide();
#else
    return SDL_GetTicksNS() / 1000;
#endif
}

void Run(Job job, void* pContext, s32 parts)
{
    parts = parts < 1 ? 1 : (parts > kMaxParts ? kMaxParts : parts);
    Start();
    StopPulling();
    sJob = job;
    sContext = pContext;
    sParts = parts;
    s32 sent = 0;
    for (; sent < sCount && sent + 1 < parts; sent++)
    {
        sWorkers[sent].mPart = sent + 1;
        sWorkers[sent].mJob.store(true, std::memory_order_release);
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

void StartPulling(Pull pull, void* pContext)
{
    Start();
    if (sPull.load(std::memory_order_relaxed) == pull && sPullContext == pContext)
    {
        return;
    }
    StopPulling();
    sPullContext = pContext;
    sPull.store(pull, std::memory_order_release);
}

// A worker going to sleep just as work is given can miss it (Wake read it awake, it missed the work): it is woken at the
// next Wake, and work none takes is the main thread's to do (the queue's Sync). Cheaper than a full barrier per call.
void Wake()
{
    if (!sPull.load(std::memory_order_relaxed))
    {
        return;
    }
    for (s32 i = 0; i < sCount; i++)
    {
        Worker& w = sWorkers[i];
        if (!w.mAwake.load(std::memory_order_relaxed) && !w.mAwake.exchange(true, std::memory_order_acq_rel))
        {
            SDL_SignalSemaphore(w.mpStart);
        }
    }
}

void StopPulling()
{
    sPull.store(NULL, std::memory_order_release);
    // Each at its semaphore and not woken: out of the pull function, its last call over before mParked
    for (s32 i = 0; i < sCount; i++)
    {
        Worker& w = sWorkers[i];
        while (!w.mParked.load(std::memory_order_acquire) || w.mAwake.load(std::memory_order_acquire))
        {
            CpuRelax();
        }
    }
}

s32 Count()
{
    Start();
    return sCount;
}

void Describe(char* pOut, size_t size)
{
#if defined(__vita__)
    const SceUID self = sceKernelGetThreadId();
    SceKernelThreadInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    const bool known = sceKernelGetThreadInfo(self, &info) >= 0;
    s32 n = snprintf(pOut, size, "workers: %d made; the main thread %s to core 0, its cores 0x%x (0x%x at its start), on core %d",
                     sCount, sMainPinned ? "pinned" : "NOT pinned", known ? static_cast<unsigned>(info.currentCpuAffinityMask) : 0u,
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
