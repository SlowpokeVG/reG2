// The Bink API the game's movie code calls (Source/Bink.cpp), on the libbink decoder: each frame at the
// file's rate, shown letterboxed by the renderer, the sound mixed by miles.cpp. A file that cannot be
// played opens as an empty movie, which ends at once.
//
// A thread of the movie's own decodes it a few frames ahead of the one shown, into RGBA with the frame's
// sound: on the Vita, decoding and converting a 640x480 frame on the main thread, then uploading and
// presenting it, took longer than the intro's 15th of a second, the pictures fell behind and the sound,
// queued as they were shown, ran out between them. Without a thread the frames are decoded as they are
// needed, as before.
#include "types.hpp"
#include "3rdParty/bink.h"
#include "port_platform.hpp"
#include "../../3rdParty/libbink/bink.h"
#include <limits.h>
#include <string.h>
#include <vector>
#if defined(__vita__)
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>
#endif

namespace
{
// The surface type of our BinkBufferOpen: RGBA rows.
const u32 kSurfaceRgba = 0x100;
// Frames decoded ahead: the one shown and two more.
const int kAhead = 3;

struct Frame
{
    std::vector<u32> mPixels;
    std::vector<u8> mSound;
    bool mEnd; // no frame: the one before was the movie's last (or a frame could not be decoded)
};

struct Movie
{
    BINK mHeader; // what the game reads: first, the handle points to it
    bink mDecoder;
    Uint64 mFrameNs;
    Uint64 mStartNs; // when the first frame was shown, 0 before
    bool mSound;

    // The decoder's side: its current frame not yet put in a slot, and whether more follow it.
    bool mHave;
    bool mMore;
    int mPut;
    int mPutCount;
    // The game's side: mTake is the shown frame's slot once mTaken.
    int mTake;
    bool mTaken;
    Frame mFrames[kAhead];
    SDL_Thread* mpThread;
    SDL_Semaphore* mpFree;  // slots the decoder may fill
    SDL_Semaphore* mpReady; // slots filled
    SDL_AtomicInt mStop;

    // For the log: the decoder's time, the game's wait for frames, the frames shown late.
    Uint64 mDecodeNs;
    Uint64 mDecodeMaxNs;
    Uint64 mWaitNs;
    Uint64 mLateMaxNs;
    int mShown;
    int mLate;
};

Movie* M(BINK* hbink)
{
    return reinterpret_cast<Movie*>(hbink);
}

struct Buffer
{
    BINKBUFFER mHeader; // first, as for Movie
    std::vector<u8> mPixels;
    s32 mWidth;
    // The frame BinkCopyToBuffer chose, shown from its slot by the blit (which comes before the next frame).
    const u32* mpShow;
    s32 mShowWidth;
    s32 mShowHeight;
};

Buffer* B(BINKBUFFER* hbinkbuffer)
{
    return reinterpret_cast<Buffer*>(hbinkbuffer);
}

// The movie the sound comes from: one plays while the next opens.
Movie* sSoundMovie;
Buffer* sCopyBuffer;

// libbink's YUV to RGB (bink_video_rgb), the same sums, straight into RGBA and each pixel pair's colour
// worked out once: half the time of the RGB then RGBA it did before, the same bytes.
struct ClampTable
{
    u8 mValues[1024];
    ClampTable()
    {
        for (int i = 0; i < 1024; i++)
        {
            mValues[i] = (u8)SDL_clamp(i - 384, 0, 255);
        }
    }
};
const ClampTable kClamp;

inline u32 Rgba(int c, int rv, int gv, int bv)
{
    const u8* clamp = kClamp.mValues + 384; // the sums >> 8 stay within -277 and 534
    return SDL_Swap32LE((u32)clamp[(c + rv) >> 8] | (u32)clamp[(c + gv) >> 8] << 8 | (u32)clamp[(c + bv) >> 8] << 16 | 0xFF000000u);
}

void ToRgba(bink decoder, s32 width, s32 height, u32* pOut)
{
    const u8* pY = bink_get_plane(decoder, BINK_PLANE_Y);
    const u8* pU = bink_get_plane(decoder, BINK_PLANE_U);
    const u8* pV = bink_get_plane(decoder, BINK_PLANE_V);
    const int strideY = bink_get_stride(decoder, BINK_PLANE_Y);
    const int strideU = bink_get_stride(decoder, BINK_PLANE_U);
    const int strideV = bink_get_stride(decoder, BINK_PLANE_V);
    if (!pY || !pU || !pV)
    {
        return;
    }
    for (s32 y = 0; y < height; y++)
    {
        const u8* rowY = pY + (size_t)y * strideY;
        const u8* rowU = pU + (size_t)(y >> 1) * strideU;
        const u8* rowV = pV + (size_t)(y >> 1) * strideV;
        u32* out = pOut + (size_t)y * width;
        for (s32 x = 0; x < width; x += 2)
        {
            const int d = rowU[x >> 1] - 128;
            const int e = rowV[x >> 1] - 128;
            const int rv = 409 * e + 128;
            const int gv = -100 * d - 208 * e + 128;
            const int bv = 516 * d + 128;
            out[x] = Rgba(298 * (rowY[x] - 16), rv, gv, bv);
            if (x + 1 < width)
            {
                out[x + 1] = Rgba(298 * (rowY[x + 1] - 16), rv, gv, bv);
            }
        }
    }
}

// The decoder's current frame into the next slot, or the end there once it has none. False after the end.
bool Put(Movie* m)
{
    Frame& f = m->mFrames[m->mPut];
    m->mPut = (m->mPut + 1) % kAhead;
    m->mPutCount++;
    f.mEnd = !m->mHave;
    if (m->mHave)
    {
        f.mPixels.resize((size_t)m->mHeader.width * m->mHeader.height);
        ToRgba(m->mDecoder, m->mHeader.width, m->mHeader.height, f.mPixels.data());
        f.mSound.clear();
        if (m->mSound)
        {
            const u8* pPcm = bink_get_audio(m->mDecoder, 0);
            f.mSound.assign(pPcm, pPcm + (pPcm ? bink_get_audio_size(m->mDecoder, 0) : 0));
        }
    }
    return !f.mEnd;
}

// The decoder on to the next frame, if there is one.
void Advance(Movie* m)
{
    if (!m->mHave || !m->mMore)
    {
        m->mHave = false;
        return;
    }
    const Uint64 start = SDL_GetTicksNS();
    const char next = bink_next(m->mDecoder);
    m->mHave = next == BINK_MORE || next == BINK_LAST;
    m->mMore = next == BINK_MORE;
    const Uint64 ns = SDL_GetTicksNS() - start;
    m->mDecodeNs += ns;
    m->mDecodeMaxNs = SDL_max(m->mDecodeMaxNs, ns);
}

int SDLCALL DecodeAhead(void* pMovie)
{
    Movie* m = static_cast<Movie*>(pMovie);
#if defined(__vita__)
    // Cores 1 and 2, which nothing else uses during a movie: the main thread is pinned to core 0 (workers.cpp).
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), SCE_KERNEL_CPU_MASK_USER_1 | SCE_KERNEL_CPU_MASK_USER_2);
#endif
    for (;;)
    {
        SDL_WaitSemaphore(m->mpFree);
        if (SDL_GetAtomicInt(&m->mStop))
        {
            return 0;
        }
        const bool more = Put(m);
        SDL_SignalSemaphore(m->mpReady);
        if (!more)
        {
            return 0;
        }
        Advance(m);
    }
}

void StartDecoding(Movie* m)
{
    m->mpFree = SDL_CreateSemaphore(kAhead);
    m->mpReady = SDL_CreateSemaphore(0);
    if (m->mpFree && m->mpReady)
    {
        // libbink's sound decoding keeps some 50 KB on its stack.
        const SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_ENTRY_FUNCTION_POINTER, (void*)DecodeAhead);
        SDL_SetStringProperty(props, SDL_PROP_THREAD_CREATE_NAME_STRING, "movie");
        SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_USERDATA_POINTER, m);
        SDL_SetNumberProperty(props, SDL_PROP_THREAD_CREATE_STACKSIZE_NUMBER, 512 * 1024);
        m->mpThread = SDL_CreateThreadWithProperties(props);
        SDL_DestroyProperties(props);
    }
    if (!m->mpThread)
    {
        SDL_DestroySemaphore(m->mpFree);
        SDL_DestroySemaphore(m->mpReady);
        m->mpFree = NULL;
        m->mpReady = NULL;
    }
}

void StopDecoding(Movie* m)
{
    if (m->mpThread)
    {
        SDL_SetAtomicInt(&m->mStop, 1);
        SDL_SignalSemaphore(m->mpFree);
        SDL_WaitThread(m->mpThread, NULL);
        m->mpThread = NULL;
    }
    SDL_DestroySemaphore(m->mpFree);
    SDL_DestroySemaphore(m->mpReady);
    m->mpFree = NULL;
    m->mpReady = NULL;
}

// The frame to show: waited for from the thread, or decoded here without one. NULL for an empty movie.
Frame* Current(Movie* m)
{
    if (!m->mDecoder)
    {
        return NULL;
    }
    if (!m->mTaken)
    {
        if (m->mpThread)
        {
            const Uint64 start = SDL_GetTicksNS();
            SDL_WaitSemaphore(m->mpReady);
            m->mWaitNs += SDL_GetTicksNS() - start;
        }
        else
        {
            if (m->mPutCount)
            {
                Advance(m);
            }
            Put(m);
        }
        m->mTaken = true;
    }
    return &m->mFrames[m->mTake];
}

void Release(Movie* m)
{
    if (m->mTaken)
    {
        m->mTaken = false;
        m->mTake = (m->mTake + 1) % kAhead;
        if (m->mpThread)
        {
            SDL_SignalSemaphore(m->mpFree);
        }
    }
}

bool OpenDecoder(Movie* m, const char* name)
{
    char path[PATH_MAX];
    m->mDecoder = bink_open_file(port_resolve_path(name, path), BINK_MODE_DISK);
    unsigned long w = 0, h = 0, flags = 0, frame = 0, frames = 0;
    double usf = 0;
    if (!m->mDecoder || bink_info_video(m->mDecoder, &w, &h, &flags) != 0 ||
        bink_info_all(m->mDecoder, &frame, &frames, &usf) != 0 || !w || !h || !frames || !(usf > 0) ||
        bink_enable_video(m->mDecoder, 1) != 0)
    {
        return false;
    }
    unsigned char tracks = 0, channels[7] = {}, bits[7] = {};
    unsigned long rates[7] = {};
    if (bink_info_audio(m->mDecoder, &tracks, channels, bits, rates) == 0 && (tracks & 1) && bits[0] == 16 &&
        (channels[0] == 1 || channels[0] == 2) && bink_enable_audio(m->mDecoder, 0, 1) == 0)
    {
        m->mSound = port_MovieSoundOpen((int)rates[0], channels[0]);
        if (m->mSound)
        {
            sSoundMovie = m;
        }
    }
    const char first = bink_first(m->mDecoder);
    if (first != BINK_MORE && first != BINK_LAST)
    {
        return false;
    }
    m->mHave = true;
    m->mMore = first == BINK_MORE;
    m->mHeader.width = (s32)w;
    m->mHeader.height = (s32)h;
    m->mHeader.total_frames = (s32)frames;
    m->mFrameNs = (Uint64)(usf * 1000.0 + 0.5);
    StartDecoding(m);
    SDL_Log("Movie %s: %lux%lu, %lu frames, %.3f per second%s, decoded %s", name, w, h, frames, 1e6 / usf, m->mSound ? ", sound" : "",
            m->mpThread ? "ahead on a thread of its own" : "as shown");
    return true;
}

void CloseDecoder(Movie* m)
{
    StopDecoding(m);
    if (m->mShown)
    {
        const int decoded = SDL_max(m->mPutCount - 1, 1);
        SDL_Log("Movie: %d frames shown, %d of them more than a frame late (%.1f ms at worst); decoding %.1f ms a frame, %.1f at most; "
                "%.1f ms waited for frames in all",
                m->mShown, m->mLate, m->mLateMaxNs / 1e6, m->mDecodeNs / 1e6 / decoded, m->mDecodeMaxNs / 1e6, m->mWaitNs / 1e6);
    }
    if (sSoundMovie == m)
    {
        port_MovieSoundClose();
        sSoundMovie = NULL;
    }
    m->mSound = false;
    if (m->mDecoder)
    {
        bink_close(m->mDecoder);
        m->mDecoder = NULL;
    }
}
} // namespace

BINKDEC BINK* __stdcall BinkOpen(const char* name, s32)
{
    Movie* m = new Movie();
    m->mHeader.total_frames = 1;
    m->mHeader.current_frame = 1;
    if (!OpenDecoder(m, name))
    {
        SDL_Log("Movie %s: cannot be played, skipped", name);
        CloseDecoder(m);
    }
    return &m->mHeader;
}

BINKDEC void __stdcall BinkClose(BINK* hbink)
{
    CloseDecoder(M(hbink));
    delete M(hbink);
}

BINKDEC void __stdcall BinkGetSummary(BINK*, void* summary)
{
    memset(summary, 0, 0x78);
}

// The current frame's sound, as it is shown.
BINKDEC s32 __stdcall BinkDoFrame(BINK* hbink)
{
    Movie* m = M(hbink);
    Frame* f = Current(m);
    if (f && !f->mEnd && m->mSound && sSoundMovie == m && !f->mSound.empty())
    {
        port_MovieSoundQueue(f->mSound.data(), (int)f->mSound.size());
    }
    return 0;
}

BINKDEC void __stdcall BinkNextFrame(BINK* hbink)
{
    Movie* m = M(hbink);
    Release(m);
    const Frame* f = Current(m);
    if (!f || f->mEnd)
    {
        // A broken frame: the movie ends on the one shown.
        m->mHeader.total_frames = m->mHeader.current_frame;
        return;
    }
    m->mHeader.current_frame++;
}

// 0 once the current frame is due. The game polls it in its message loop: a short sleep keeps the
// loop from spinning while the key that skips the movie is still read often.
BINKDEC s32 __stdcall BinkWait(BINK* hbink)
{
    Movie* m = M(hbink);
    const Uint64 now = SDL_GetTicksNS();
    if (!m->mDecoder || !m->mStartNs)
    {
        m->mStartNs = now;
        m->mShown++;
        return 0;
    }
    const Uint64 due = m->mStartNs + (Uint64)(m->mHeader.current_frame - 1) * m->mFrameNs;
    if (now >= due)
    {
        m->mShown++;
        if (now - due > m->mFrameNs)
        {
            m->mLate++;
        }
        m->mLateMaxNs = SDL_max(m->mLateMaxNs, now - due);
        return 0;
    }
#if defined(__EMSCRIPTEN__)
    port_WebMarkIdle();
#else
    SDL_DelayPrecise(SDL_min(due - now, 2 * SDL_NS_PER_MS));
#endif
    return 1;
}

// Only into our buffers: the game's other path, into the video surface, needs the 3dfx renderer. The frame is
// not copied: the blit shows it from its slot.
BINKDEC s32 __stdcall BinkCopyToBuffer(BINK* hbink, void* dest, s32, s32 destheight, s32, s32, s32 flags)
{
    Movie* m = M(hbink);
    const Frame* f = Current(m);
    if (!f || f->mEnd || f->mPixels.empty() || (u32)(flags & 0xFFFF) != kSurfaceRgba || !sCopyBuffer || dest != sCopyBuffer->mPixels.data())
    {
        return 0;
    }
    sCopyBuffer->mpShow = f->mPixels.data();
    sCopyBuffer->mShowWidth = m->mHeader.width;
    sCopyBuffer->mShowHeight = SDL_min(m->mHeader.height, destheight);
    return 0;
}

BINKDEC void __stdcall BinkSetSoundSystem(void*, s32)
{
}

BINKDEC void __stdcall BinkSetIOSize(s32)
{
}

BINKDEC void* __stdcall BinkOpenMiles(s32)
{
    return NULL;
}

BINKDEC BINKBUFFER* __stdcall BinkBufferOpen(HWND, s32 width, s32 height, s32)
{
    Buffer* b = new Buffer();
    b->mWidth = SDL_max(width, 1);
    b->mHeader.height = SDL_max(height, 1);
    b->mHeader.pitch = b->mWidth * 4;
    b->mHeader.surface_type = kSurfaceRgba;
    b->mPixels.assign((size_t)b->mHeader.pitch * b->mHeader.height, 0);
    b->mHeader.pixels = b->mPixels.data();
    return &b->mHeader;
}

BINKDEC void __stdcall BinkBufferClose(BINKBUFFER* hbinkbuffer)
{
    if (sCopyBuffer == B(hbinkbuffer))
    {
        sCopyBuffer = NULL;
    }
    delete B(hbinkbuffer);
}

BINKDEC void* __stdcall BinkBufferLock(BINKBUFFER* hbinkbuffer)
{
    sCopyBuffer = B(hbinkbuffer);
    return hbinkbuffer->pixels;
}

BINKDEC void __stdcall BinkBufferUnlock(BINKBUFFER*)
{
    sCopyBuffer = NULL;
}

BINKDEC void __stdcall BinkBufferBlit(BINKBUFFER* hbinkbuffer, void*, s32)
{
    Buffer* b = B(hbinkbuffer);
    if (b->mpShow)
    {
        port_ShowMovieFrame(reinterpret_cast<const unsigned char*>(b->mpShow), b->mShowWidth, b->mShowHeight);
        b->mpShow = NULL;
    }
}

BINKDEC void __stdcall BinkBufferSetDDPrimary(void*)
{
}

BINKDEC void __stdcall BinkBufferCheckWinPos(BINKBUFFER*, s32*, s32*)
{
}

BINKDEC void __stdcall BinkBufferSetOffset(BINKBUFFER*, s32, s32)
{
}
