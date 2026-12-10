#include "profiler.hpp"

namespace PortProfile
{
bool gOn;
u32 gCounts[kCounters];
} // namespace PortProfile

#if defined(GTA2_PORT_SDL)
#include "Car.hpp"
#include "Char_Pool.hpp"
#include "collide.hpp"
#include "settings.hpp"
#include "Function.hpp"
#include "sprite.hpp"
#include <SDL3/SDL_log.h>
#include <string>
#include <stdio.h>
#include <string.h>

EXTERN_GLOBAL(GridSpriteLink_Pool*, gGridSpriteLink_Pool);
EXTERN_GLOBAL(dummy_count_type, gNumDummyChars);

unsigned long long port_NowNs();
#if defined(__vita__)
// compat/src/video_port.cpp: the renderer's counts so far, and the memory vitaGL has left.
void port_RenderStats(PortProfile::RenderStats* pStats);
void port_VitaMemory(char* pOut, size_t size);
#endif

namespace PortProfile
{
namespace
{
const unsigned long long kPeriodNs = 5000000000ull;
const s32 kMaxDepth = 32;

const char* const kNames[kZones] = {"step", "update", "players", "peds", "peds update", "peds spawn", "transport", "cars", "cars update",
                                    "traffic", "objects", "scripts", "police", "particles", "hud update", "sound", "after step", "draw",
                                    "interp", "game draw", "collect", "map", "ambient occlusion", "lights submit", "blocks and tiles", "sprites",
                                    "shadows", "quads", "lamps", "fire", "haze", "hud", "minimap", "end scene", "flip", "gl"};
// Where a part is listed: under this one (kZones for none), as it is usually met.
const Zone kParents[kZones] = {kZones,   kStep,     kUpdate,   kUpdate, kPeds,     kPeds,    kUpdate, kUpdate,  kCars,
                               kCars,    kUpdate,   kUpdate,   kUpdate, kUpdate,   kUpdate,  kStep,   kZones,   kZones,
                               kDraw,    kDraw,     kGameDraw, kGameDraw, kMap,    kMap,     kMap,    kMap,     kSprites,
                               kSprites, kGameDraw, kGameDraw, kGameDraw, kGameDraw, kHud,     kGameDraw, kDraw, kZones};
static_assert(sizeof(kNames) / sizeof(kNames[0]) == kZones && sizeof(kParents) / sizeof(kParents[0]) == kZones, "a name and a place for each part");

struct Open
{
    Zone zone;
    unsigned long long start;
    unsigned long long children; // the time of the parts met inside it
};

Open sStack[kMaxDepth];
s32 sDepth;
// Per zone over the period: all of its time, its own (less its parts'), the calls into vitaGL's inside it, and how
// many times it was met.
unsigned long long sTotal[kZones], sSelf[kZones], sGlIn[kZones];
u32 sCalls[kZones];
u32 sProbes;
// vitaGL's time so far (kGl), for the sampled parts; and theirs, scaled up, with their calls
unsigned long long sGlAll;
unsigned long long sSampledNs[kSampledParts];
u32 sSampledCalls[kSampledParts];

unsigned long long sPeriodStart;
unsigned long long sLastFrame;
unsigned long long sFrameMax;
u32 sFrames;
u32 sSteps;
#if defined(__vita__)
RenderStats sLastStats;
#endif

void Reset(unsigned long long now)
{
    memset(sTotal, 0, sizeof(sTotal));
    memset(sSelf, 0, sizeof(sSelf));
    memset(sGlIn, 0, sizeof(sGlIn));
    memset(sCalls, 0, sizeof(sCalls));
    memset(gCounts, 0, sizeof(gCounts));
    memset(sSampledNs, 0, sizeof(sSampledNs));
    memset(sSampledCalls, 0, sizeof(sSampledCalls));
    sProbes = 0;
    sPeriodStart = now;
    sFrameMax = 0;
    sFrames = 0;
    sSteps = 0;
}

s32 Depth(Zone zone)
{
    s32 depth = 0;
    for (Zone z = kParents[zone]; z != kZones; z = kParents[z])
    {
        depth++;
    }
    return depth;
}

// The report's lines, logged at its end as one message: one write to the log file (port/compat/src/log.cpp)
std::string sReport;
// How long the last report took, its log write included
unsigned long long sReportNs;

void Line(const char* pText)
{
    sReport += "PROFILE ";
    sReport += pText;
    sReport += '\n';
}

// What a probe (a clock read) costs, in microseconds: the parts' own times include their parts' probes.
f64 ProbeUs()
{
    const s32 kReads = 256;
    const unsigned long long start = port_NowNs();
    for (s32 i = 0; i < kReads; i++)
    {
        port_NowNs();
    }
    return (port_NowNs() - start) / 1e3 / (kReads + 1);
}

u32 InUse(s32 size, s32 free)
{
    return static_cast<u32>(size - free);
}

void Report(unsigned long long now)
{
    const f64 frames = sFrames ? sFrames : 1;
    const f64 seconds = (now - sPeriodStart) / 1e9;
    char line[320];
    snprintf(line, sizeof(line), "%.1f s: %u frames drawn (%.1f fps), %u steps (%.2f a frame); frame %.1f ms on average, %.1f at most",
             seconds, sFrames, sFrames / seconds, sSteps, sSteps / frames, seconds * 1e3 / frames, sFrameMax / 1e6);
    Line(line);
    Line("part                       ms a frame   own ms  vitaGL ms   times a frame");
    for (s32 order = 0; order < kZones; order++)
    {
        // Each part after the one it is under, in the enum's order.
        const Zone zone = static_cast<Zone>(order);
        if (!sCalls[zone])
        {
            continue;
        }
        char name[40];
        snprintf(name, sizeof(name), "%*s%s", Depth(zone) * 2, "", kNames[zone]);
        snprintf(line, sizeof(line), "%-26s %9.2f %8.2f %10.2f %15.1f", name, sTotal[zone] / 1e6 / frames, sSelf[zone] / 1e6 / frames,
                 sGlIn[zone] / 1e6 / frames, sCalls[zone] / frames);
        Line(line);
    }
    snprintf(line, sizeof(line),
             "a frame: %.0f sprites drawn, %.0f soft shadows, %.0f tiles of %.0f places looked at (%.0f with a block), %.1f car masks "
             "built; %u textures freed in %.1f s for memory",
             gCounts[kSpritesDrawn] / frames, gCounts[kShadowsDrawn] / frames, gCounts[kTilesDrawn] / frames, gCounts[kBlocks] / frames,
             gCounts[kBlocksFilled] / frames, gCounts[kMasksBuilt] / frames, gCounts[kTexturesFreed], seconds);
    Line(line);
    // Each sampled time holds about one clock read of its own
    const f64 probeUs = ProbeUs();
    f64 sampledMs[kSampledParts], sampledUs[kSampledParts];
    for (s32 i = 0; i < kSampledParts; i++)
    {
        const f64 ns = sSampledNs[i] - probeUs * 1e3 * sSampledCalls[i];
        sampledMs[i] = (ns > 0 ? ns : 0) / 1e6 / frames;
        sampledUs[i] = sSampledCalls[i] && ns > 0 ? ns / 1e3 / sSampledCalls[i] : 0.0;
    }
    snprintf(line, sizeof(line),
             "the renderer's side of the tiles (timed 1 in %u, vitaGL's and the clock's left out): %.2f ms a frame, %.1f microseconds "
             "a tile; set up %.1f, lights %.1f, batched %.1f; the rest of blocks and tiles' own is the game's",
             kSampleEvery, sampledMs[kSampledTiles], sampledUs[kSampledTiles], sampledUs[kSampledTileSetup], sampledUs[kSampledTileLights],
             sampledUs[kSampledTileSubmit]);
    Line(line);
    snprintf(line, sizeof(line), "a frame: %.0f lights in %.1f grids, %.0f tiles and quads lit on the CPU, %.0f lights looked at for them, %.0f near",
             gCounts[kLights] / frames, gCounts[kLightGrids] / frames, gCounts[kLitDraws] / frames, gCounts[kLightTests] / frames,
             gCounts[kNearLights] / frames);
    Line(line);
    snprintf(line, sizeof(line), "the profiler: %.0f probes a frame at %.2f microseconds each, in the times above; its last report %.1f ms",
             sProbes / frames, probeUs, sReportNs / 1e6);
    Line(line);
    snprintf(line, sizeof(line), "in use: peds %u/%d, chars %u/%d, cars %u/%d, sprites %u/%d, grid links %u/%d; walkers and drivers %u",
             InUse(kPortPedPoolSize, gPedPool ? gPedPool->mPool.PortFree() : kPortPedPoolSize), kPortPedPoolSize,
             InUse(kPortCharPoolSize, gChar_B4_Pool ? gChar_B4_Pool->mPool.PortFree() : kPortCharPoolSize), kPortCharPoolSize,
             InUse(kPortCarPoolSize, gCar_BC_Pool ? gCar_BC_Pool->mPool.PortFree() : kPortCarPoolSize), kPortCarPoolSize,
             InUse(kPortSpritePoolSize, gSpritePool ? gSpritePool->mPool.PortFree() : kPortSpritePoolSize), kPortSpritePoolSize,
             InUse(kPortGridSpriteLinks, gGridSpriteLink_Pool ? gGridSpriteLink_Pool->PortFree() : kPortGridSpriteLinks), kPortGridSpriteLinks,
             static_cast<u32>(gNumDummyChars));
    Line(line);
#if defined(__vita__)
    RenderStats stats;
    port_RenderStats(&stats);
    RenderStats d;
    const unsigned long long* pNow = &stats.calls;
    const unsigned long long* pLast = &sLastStats.calls;
    unsigned long long* pD = &d.calls;
    for (size_t i = 0; i < sizeof(RenderStats) / sizeof(unsigned long long); i++)
    {
        pD[i] = pNow[i] - pLast[i];
    }
    // Totals that are not counts of the period.
    d.liveTextures = stats.liveTextures;
    d.liveBytes = stats.liveBytes;
    d.slotTextures = stats.slotTextures;
    d.slotBytes = stats.slotBytes;
    d.atlasTiles = stats.atlasTiles;
    d.atlasCapacity = stats.atlasCapacity;
    sLastStats = stats;
    snprintf(line, sizeof(line), "draw calls a frame %.0f: tiles %.0f, quads %.0f, shadows %.0f, other %.0f; %.0f vertices, %.0f textures, %.0f blend changes",
             d.calls / frames, d.callsKind[kDrawTile] / frames, d.callsKind[kDrawQuad] / frames, d.callsKind[kDrawShadow] / frames,
             d.callsKind[kDrawOther] / frames, d.verts / frames, d.textures / frames, d.blendSwitches / frames);
    Line(line);
    snprintf(line, sizeof(line), "batches ended by: another texture %.0f, shadow to quad or back %.0f, other state %.0f, full %.0f, upload %.0f, clip and the rest %.0f",
             d.flush[kFlushTexture] / frames, d.flush[kFlushShadow] / frames, d.flush[kFlushState] / frames, d.flush[kFlushFull] / frames,
             d.flush[kFlushUpload] / frames, d.flush[kFlushOther] / frames);
    Line(line);
    snprintf(line, sizeof(line), "draw calls with one texture for all the game's: %.0f; and the shadows with the sprites: %.0f",
             d.forecastAtlas / frames, d.forecastAtlasShadows / frames);
    Line(line);
    snprintf(line, sizeof(line), "vitaGL ms a frame: draws %.2f, uploads %.2f (%.0f in %.0f s), post %.2f, the rest %.2f; swap %.2f",
             d.drawUs / 1e3 / frames, d.uploadUs / 1e3 / frames, static_cast<f64>(d.uploads), seconds, d.postUs / 1e3 / frames,
             d.otherUs / 1e3 / frames, d.swapUs / 1e3 / frames);
    Line(line);
    snprintf(line, sizeof(line), "textures: %llu, %.1f MB; the game's sprites and tiles %llu of them, %.1f MB; tiles in the atlas %llu of %llu",
             static_cast<unsigned long long>(d.liveTextures), d.liveBytes / 1048576.0, static_cast<unsigned long long>(d.slotTextures),
             d.slotBytes / 1048576.0, d.atlasTiles, d.atlasCapacity);
    Line(line);
    char memory[200];
    port_VitaMemory(memory, sizeof(memory));
    Line(memory);
#endif
    sReport.pop_back(); // the last line's end
    SDL_Log("%s", sReport.c_str());
    sReport.clear();
    sReportNs = port_NowNs() - now;
    Reset(now);
}
} // namespace

void Begin(Zone zone)
{
    const unsigned long long now = port_NowNs();
    sProbes++;
    if (sDepth < kMaxDepth)
    {
        Open& open = sStack[sDepth];
        open.zone = zone;
        open.start = now;
        open.children = 0;
    }
    sDepth++;
}

void End(Zone zone)
{
    const unsigned long long now = port_NowNs();
    sProbes++;
    if (sDepth <= 0)
    {
        return;
    }
    sDepth--;
    if (sDepth >= kMaxDepth || sStack[sDepth].zone != zone)
    {
        return; // not the part that was begun: left uncounted
    }
    const Open& open = sStack[sDepth];
    const unsigned long long time = now - open.start;
    sTotal[zone] += time;
    sSelf[zone] += time > open.children ? time - open.children : 0;
    sCalls[zone]++;
    if (sDepth > 0 && sDepth <= kMaxDepth)
    {
        Open& parent = sStack[sDepth - 1];
        parent.children += time;
        if (zone == kGl)
        {
            sGlIn[parent.zone] += time;
        }
    }
    if (zone == kGl)
    {
        sGlAll += time;
    }
}

// A sampled part's time, less vitaGL's inside it, scaled up
void AddSampled(Sampled part, unsigned long long time, unsigned long long gl)
{
    sSampledNs[part] += (time > gl ? time - gl : 0) * kSampleEvery;
    sSampledCalls[part] += kSampleEvery;
}

SampleScope::SampleScope(Sampled part, bool due) : mPart(part), mOn(gOn && due), mStart(0), mGlStart(0)
{
    if (mOn)
    {
        sProbes++;
        mGlStart = sGlAll;
        mStart = port_NowNs();
    }
}

SampleScope::~SampleScope()
{
    if (mOn)
    {
        const unsigned long long time = port_NowNs() - mStart;
        sProbes++;
        AddSampled(mPart, time, sGlAll - mGlStart);
    }
}

void SampleSplit::NextOn(Sampled part)
{
    const unsigned long long now = port_NowNs();
    sProbes++;
    if (mPart != kSampledParts)
    {
        AddSampled(mPart, now - mStart, sGlAll - mGlStart);
    }
    mPart = part;
    mStart = now;
    mGlStart = sGlAll;
}

void StepDone()
{
    sSteps++;
}

void FrameDrawn()
{
    const bool on = PortSettings::Profiler();
    const unsigned long long now = port_NowNs();
    if (on != gOn)
    {
        gOn = on;
        sDepth = 0;
        sLastFrame = 0;
        Reset(now);
#if defined(__vita__)
        port_RenderStats(&sLastStats);
#endif
        if (on)
        {
            SDL_Log("PROFILE on: every 5 seconds, times in milliseconds a frame drawn");
        }
        return;
    }
    if (!gOn)
    {
        return;
    }
    if (sLastFrame && now - sLastFrame > sFrameMax)
    {
        sFrameMax = now - sLastFrame;
    }
    sLastFrame = now;
    sFrames++;
    if (now - sPeriodStart >= kPeriodNs)
    {
        Report(now);
    }
}
} // namespace PortProfile

#else
namespace PortProfile
{
void Begin(Zone)
{
}

void End(Zone)
{
}

SampleScope::SampleScope(Sampled part, bool) : mPart(part), mOn(false), mStart(0), mGlStart(0)
{
}

SampleScope::~SampleScope()
{
}

void SampleSplit::NextOn(Sampled)
{
}

void StepDone()
{
}

void FrameDrawn()
{
}
} // namespace PortProfile
#endif
