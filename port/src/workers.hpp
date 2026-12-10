// WORKERS: work split in parts over the cores. On the Vita the game has three: the main thread's and two workers', each
// worker a thread pinned to its core (1 and 2) and kept for the whole run, waiting on a semaphore between jobs. The caller
// does the first part itself and returns once the others are done. Elsewhere the same, the system placing the threads.
// From the main thread only, one job at a time.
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

// For the log: the workers made and the cores of theirs and the main thread's (logged once they are made)
void Describe(char* pOut, size_t size);
} // namespace PortWorkers
