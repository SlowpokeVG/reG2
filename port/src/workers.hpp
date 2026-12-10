// WORKERS: work split in parts over the cores. On the Vita the game has three: the main thread's, pinned to core 0 when the
// workers are made, and two workers', each a thread pinned to its core (1 and 2) and kept for the whole run, asleep on a
// semaphore between jobs. Elsewhere the same, the system placing the threads. From the main thread only.
//
// Two ways to give them work. Run: a job in parts, the caller doing the first itself and returning once the others are
// done. PULLING: work handed out as it comes (the renderer's DRAW QUEUE, gbh_api.cpp): the workers call a function that
// does one piece of it, again and again while it finds some; once it finds none they keep asking for kIdleUs, then sleep
// until Wake. Run stops the pulling first; it goes on at the next StartPulling.
#pragma once
#include "types.hpp"
#include <stddef.h>

namespace PortWorkers
{
const s32 kMaxParts = 3; // the caller and two workers

// Part `part` of `parts` of a job
typedef void (*Job)(void* pContext, s32 part, s32 parts);

// Runs parts 0 to parts - 1 (at most kMaxParts) of job: the first on the caller, the others on the workers (on the caller
// as well, after its own, those without one: none could be made). Returns once all are done.
void Run(Job job, void* pContext, s32 parts);

// The last Run's parts: each one's time in microseconds and the core it ran on (-1 not known)
struct Part
{
    unsigned long long mUs;
    s32 mCpu;
};
s32 LastParts(Part* pOut);

// One piece of the work pulled, by worker 1 or 2 (0 is the main thread, when it helps): whether there was one.
typedef bool (*Pull)(void* pContext, s32 worker);
// How long a worker keeps asking once it finds nothing, before it sleeps.
const unsigned long long kIdleUs = 1000;
// The workers pull from pull from now on (asleep until Wake). Nothing if they already do.
void StartPulling(Pull pull, void* pContext);
// Wakes the workers asleep while they pull: after more work is given. A load per worker when they are awake.
void Wake();
// Stops the pulling: returns once no worker is in the pull function or will call it.
void StopPulling();

// The workers made, made first if not yet (0 when none could be, such as without threads)
s32 Count();

// The clock the workers' times are in, microseconds
unsigned long long NowUs();

// For the log: the workers made and the cores of theirs and the main thread's (logged once they are made)
void Describe(char* pOut, size_t size);
} // namespace PortWorkers
