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

#if defined(__vita__)
#include <psp2/kernel/processmgr.h>
// compat/src/video_port.cpp: the renderer's counts so far, and the memory vitaGL has left.
void port_RenderStats(PortProfile::RenderStats* pStats);
void port_VitaMemory(char* pOut, size_t size);
#else
unsigned long long port_NowNs();
#endif

namespace PortProfile
{
namespace
{
const unsigned long long kPeriodNs = 5000000000ull;
const s32 kMaxDepth = 32;

// The probe: the clock read straight on the Vita (SDL's ticks add a 64-bit division and a double's scaling to it)
inline unsigned long long Now()
{
#if defined(__vita__)
    return sceKernelGetProcessTimeWide() * 1000ull;
#else
    return port_NowNs();
#endif
}

const char* const kNames[kZones] = {"step", "update", "players", "peds", "peds update", "peds spawn", "transport", "cars", "cars update",
                                    "car AI", "car physics", "car in the grid", "traffic", "objects", "scripts", "police", "particles", "hud update", "sound", "after step", "draw",
                                    "interp", "game draw", "collect", "map", "ambient occlusion", "lights submit", "blocks and tiles", "sprites",
                                    "shadows", "quads", "blood", "lamps", "fire", "shot flashes", "smoke update", "smoke draw", "gun effects", "haze", "hud", "minimap", "end scene", "flip", "gl"};
// Where a part is listed: under this one (kZones for none), as it is usually met.
const Zone kParents[kZones] = {kZones,   kStep,     kUpdate,   kUpdate, kPeds,     kPeds,    kUpdate, kUpdate,  kCars,
                               kCarsUpdate, kCarsUpdate, kCarsUpdate, kCars,    kUpdate,   kUpdate,   kUpdate, kUpdate,   kUpdate,  kStep,   kZones,   kZones,
                               kDraw,    kDraw,     kGameDraw, kGameDraw, kMap,    kMap,     kMap,    kMap,     kSprites,
                               kSprites, kSprites, kGameDraw, kGameDraw, kFire,   kFire,    kFire,     kGameDraw, kGameDraw, kGameDraw, kHud,     kGameDraw, kDraw,
                               kZones};
static_assert(sizeof(kNames) / sizeof(kNames[0]) == kZones && sizeof(kParents) / sizeof(kParents[0]) == kZones, "a name and a place for each part");

struct Open
{
    Zone zone;
    u32 scale; // 1 timed each time; a sampled part's kSampleEvery when timed this time, 0 when not
    unsigned long long start;
    long long children; // the time of the parts met inside it
    u32 probes; // sProbes when it began
};

Open sStack[kMaxDepth];
s32 sDepth;
// Per zone over the period: all of its time, its own (less its parts'), the calls into vitaGL's inside it, and how
// many times it was met. Signed: a sampled part's estimate can come out above the time it is inside.
long long sTotal[kZones], sSelf[kZones], sGlIn[kZones];
u32 sCalls[kZones];
u32 sProbes;
// The clock reads inside the map's blocks and tiles (kTiles): the renderer's sampled ones and vitaGL's, in its own time
u32 sTilesProbes;
// A sampled part's turn: timed when it comes round to kSampleEvery
u32 sTurn[kZones];
// Each part's time in the frame being drawn, and in the slowest frame of the period, with its steps
long long sFrameTotal[kZones], sWorst[kZones];
u32 sFrameSteps, sWorstSteps;
// vitaGL's time so far (kGl), for the sampled parts; and theirs, scaled up, with their calls
unsigned long long sGlAll;
unsigned long long sSampledNs[kSampledParts];
u32 sSampledCalls[kSampledParts];
// The DRAW QUEUE's: primitives lit on each core, the time of those timed and how many, the main thread's wait
const s32 kQueueCores = 3;
u32 sQueuePrims[kQueueCores];
unsigned long long sQueueTimedNs;
u32 sQueueTimed;
unsigned long long sQueueWaitNs;

unsigned long long sPeriodStart;
unsigned long long sLastFrame;
unsigned long long sFrameMax;
// Frames past a 60th of a second (kLateNs), and of them those whose own work left the flip waiting (kHeldNs or less
// without it): held by the GPU or the screen, with their time in the flip
const unsigned long long kLateNs = 17500000;
const unsigned long long kHeldNs = 15000000;
u32 sLate, sHeld;
unsigned long long sHeldFlipNs;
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
    memset(sQueuePrims, 0, sizeof(sQueuePrims));
    sQueueTimedNs = 0;
    sQueueTimed = 0;
    sQueueWaitNs = 0;
    memset(sFrameTotal, 0, sizeof(sFrameTotal));
    memset(sWorst, 0, sizeof(sWorst));
    sFrameSteps = 0;
    sWorstSteps = 0;
    sProbes = 0;
    sTilesProbes = 0;
    sPeriodStart = now;
    sFrameMax = 0;
    sLate = sHeld = 0;
    sHeldFlipNs = 0;
    sFrames = 0;
    sSteps = 0;
}

f64 Ms(long long ns)
{
    return ns > 0 ? ns / 1e6 : 0.0;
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
    const unsigned long long start = Now();
    for (s32 i = 0; i < kReads; i++)
    {
        Now();
    }
    return (Now() - start) / 1e3 / (kReads + 1);
}

u32 InUse(s32 size, s32 free)
{
    return static_cast<u32>(size - free);
}

void Report(unsigned long long now)
{
    const f64 frames = sFrames ? sFrames : 1;
    const f64 seconds = (now - sPeriodStart) / 1e9;
    char line[640]; // the frame's counts take some 400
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
        snprintf(line, sizeof(line), "%-26s %9.2f %8.2f %10.2f %15.1f", name, Ms(sTotal[zone]) / frames, Ms(sSelf[zone]) / frames,
                 Ms(sGlIn[zone]) / frames, sCalls[zone] / frames);
        Line(line);
    }
    // The slowest frame's parts of a millisecond or more, as in the table; the parts timed 1 in kSampleEvery left out, their
    // time in a single frame too rough (one slow call timed is counted kSampleEvery times)
    {
        std::string worst;
        char part[96];
        snprintf(part, sizeof(part), "the slowest frame: %.1f ms, %u steps in it (quads and shadows left out);", sFrameMax / 1e6, sWorstSteps);
        worst = part;
        for (s32 zone = 0; zone < kZones; zone++)
        {
            if (sWorst[zone] >= 1000000 && zone != kQuads && zone != kShadows)
            {
                snprintf(part, sizeof(part), " %s %.1f", kNames[zone], sWorst[zone] / 1e6);
                worst += part;
            }
        }
        Line(worst.c_str());
    }
    snprintf(line, sizeof(line),
             "frames over %.1f ms: %u of %u; of them held in the flip by the GPU or the screen, their own work %.0f ms or less: %u, "
             "%.1f ms in the flip each",
             kLateNs / 1e6, sLate, sFrames, kHeldNs / 1e6, sHeld, sHeld ? sHeldFlipNs / 1e6 / sHeld : 0.0);
    Line(line);
    snprintf(line, sizeof(line),
             "a frame: %.0f sprites drawn, %.0f soft shadows, %.0f quads of blood (cars %.0f, tracks %.0f, prints %.0f, stains %.0f), %.0f of gun effects (smoke %.0f, casings %.0f), %.0f tiles of %.0f places looked at (%.0f with a "
             "block), %.1f car masks built; %u textures freed in %.1f s for memory; the rolling digits' textures %u converted, %u taken "
             "as converted before",
             gCounts[kSpritesDrawn] / frames, gCounts[kShadowsDrawn] / frames,
             (gCounts[kBloodCarQuads] + gCounts[kBloodTrackQuads] + gCounts[kBloodPrintQuads] + gCounts[kBloodStainQuads]) / frames,
             gCounts[kBloodCarQuads] / frames, gCounts[kBloodTrackQuads] / frames, gCounts[kBloodPrintQuads] / frames, gCounts[kBloodStainQuads] / frames,
             (gCounts[kGunSmokeQuads] + gCounts[kGunCasingQuads]) / frames, gCounts[kGunSmokeQuads] / frames, gCounts[kGunCasingQuads] / frames,
             gCounts[kTilesDrawn] / frames, gCounts[kBlocks] / frames,
             gCounts[kBlocksFilled] / frames, gCounts[kMasksBuilt] / frames, gCounts[kTexturesFreed], seconds, gCounts[kMovedConverted],
             gCounts[kMovedReused]);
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
    {
        // The tiles timed in parts: those drawn at once (MULTICORE off), those through the draw queue
        std::string tiles;
        snprintf(line, sizeof(line),
                 "the renderer's side of the tiles on the main thread (timed 1 in %u, vitaGL's and the clock's left out): %.2f ms a "
                 "frame, %.1f microseconds a tile",
                 kSampleEvery, sampledMs[kSampledTiles], sampledUs[kSampledTiles]);
        tiles = line;
        if (sSampledCalls[kSampledTileSetup])
        {
            snprintf(line, sizeof(line), "; drawn at once: set up %.1f, lights %.1f, batched %.1f", sampledUs[kSampledTileSetup],
                     sampledUs[kSampledTileLights], sampledUs[kSampledTileSubmit]);
            tiles += line;
        }
        if (sSampledCalls[kSampledQueueSetup])
        {
            snprintf(line, sizeof(line), "; through the draw queue: set up %.1f, handed to the cores %.1f, batched once lit %.1f",
                     sampledUs[kSampledQueueSetup], sampledUs[kSampledQueueHandOver], sampledUs[kSampledQueueSubmit]);
            tiles += line;
        }
        // The game's: blocks and tiles' own less the renderer's side and the clock reads in it (the renderer's 1 in 8 and
        // vitaGL's), which its own holds
        const f64 tilesOwnMs = Ms(sSelf[kTiles]) / frames, probesMs = sTilesProbes * probeUs / 1e3 / frames;
        snprintf(line, sizeof(line), "; the game's own %.2f ms a frame (blocks and tiles' own %.2f less the renderer's and %.0f clock reads, %.2f ms)",
                 tilesOwnMs - sampledMs[kSampledTiles] - probesMs, tilesOwnMs, sTilesProbes / frames, probesMs);
        tiles += line;
        Line(tiles.c_str());
    }
    {
        const u32 prims = sQueuePrims[0] + sQueuePrims[1] + sQueuePrims[2];
        if (prims)
        {
            const f64 timedNs = sQueueTimedNs - probeUs * 1e3 * sQueueTimed;
            snprintf(line, sizeof(line),
                     "the draw queue: %.0f tiles, sprites and shadows a frame lit on the cores 0, 1 and 2: %.0f%%, %.0f%%, %.0f%%; %.1f "
                     "microseconds each (timed 1 in %u); the main thread waited %.2f ms a frame for the cores",
                     prims / frames, sQueuePrims[0] * 100.0 / prims, sQueuePrims[1] * 100.0 / prims, sQueuePrims[2] * 100.0 / prims,
                     sQueueTimed && timedNs > 0 ? timedNs / 1e3 / sQueueTimed : 0.0, kSampleEvery, Ms(static_cast<long long>(sQueueWaitNs)) / frames);
            Line(line);
        }
    }
    snprintf(line, sizeof(line),
             "a frame: %.0f lights in %.1f grids, %.0f tiles and quads lit on the CPU, %.0f lights looked at for them, %.0f near; %.0f "
             "corners with lights near, %.0f of them from the light cache",
             gCounts[kLights] / frames, gCounts[kLightGrids] / frames, gCounts[kLitDraws] / frames, gCounts[kLightTests] / frames,
             gCounts[kNearLights] / frames, gCounts[kCornersLit] / frames, gCounts[kCornersCached] / frames);
    Line(line);
    if (sSteps)
    {
        // The car parts are timed 1 in kSampleEvery (PORT_PROFILE_SAMPLED): their times above are estimates
        const f64 steps = sSteps;
        snprintf(line, sizeof(line),
                 "the collision grid a step: %.0f queries looking at %.0f sprites (%.1f a query), %.0f cells stepped over to reach "
                 "theirs and the adds' and removals'; the car parts timed 1 in %u",
                 gCounts[kGridQueries] / steps, gCounts[kGridLinks] / steps,
                 gCounts[kGridQueries] ? static_cast<f64>(gCounts[kGridLinks]) / gCounts[kGridQueries] : 0.0, gCounts[kGridCells] / steps,
                 kSampleEvery);
        Line(line);
    }
    snprintf(line, sizeof(line),
             "the profiler: %.0f probes a frame at %.2f microseconds each, in the times above (quads and shadows timed 1 in %u); its last "
             "report %.1f ms, left out of the frames",
             sProbes / frames, probeUs, kSampleEvery, sReportNs / 1e6);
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
    d.hudSprites = stats.hudSprites;
    d.hudCells = stats.hudCells;
    d.sprSprites = stats.sprSprites;
    d.sprBlocks = stats.sprBlocks;
    d.sprBlocksMax = stats.sprBlocksMax;
    for (int i = 0; i < 5; i++)
    {
        d.sprBlocksBySize[i] = stats.sprBlocksBySize[i];
    }
    d.sprWaiting = stats.sprWaiting;
    sLastStats = stats;
    snprintf(line, sizeof(line),
             "draw calls a frame %.0f: tiles %.0f, sprites %.0f, shadows %.0f, the HUD's %.0f, lamps %.0f, smoke %.0f, other %.0f; %.0f vertices, "
             "%.0f textures, %.0f blend changes",
             d.calls / frames, d.callsKind[kDrawTile] / frames, d.callsKind[kDrawQuad] / frames, d.callsKind[kDrawShadow] / frames,
             d.callsKind[kDrawHud] / frames, d.callsKind[kDrawLamp] / frames, d.callsKind[kDrawSmoke] / frames,
             d.callsKind[kDrawOther] / frames, d.verts / frames, d.textures / frames, d.blendSwitches / frames);
    Line(line);
    // What the GPU fills, in thousands of pixels a frame: a screen of the target is about 520 (960 by 544).
    unsigned long long pixels = d.postPixels;
    for (int i = 0; i < kDrawKinds; i++)
    {
        pixels += d.pixelsKind[i];
    }
    snprintf(line, sizeof(line),
             "pixels filled a frame, thousands: %.0f; tiles %.0f, sprites %.0f, shadows %.0f, the HUD's %.0f, lamps %.0f, smoke %.0f, other %.0f, "
             "bloom and the last copy %.0f; the triangles' counted 1 frame in %u, %.2f ms a frame in the times above",
             pixels / 1e3 / frames, d.pixelsKind[kDrawTile] / 1e3 / frames, d.pixelsKind[kDrawQuad] / 1e3 / frames,
             d.pixelsKind[kDrawShadow] / 1e3 / frames, d.pixelsKind[kDrawHud] / 1e3 / frames, d.pixelsKind[kDrawLamp] / 1e3 / frames,
             d.pixelsKind[kDrawSmoke] / 1e3 / frames, d.pixelsKind[kDrawOther] / 1e3 / frames, d.postPixels / 1e3 / frames, kSampleEvery,
             d.pixelUs / 1e3 / frames);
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
    snprintf(line, sizeof(line),
             "textures: %llu, %.1f MB; the game's sprites and tiles %llu of them, %.1f MB; the atlas's %llu cells: tiles %llu, the "
             "HUD's sprites %llu in %llu",
             static_cast<unsigned long long>(d.liveTextures), d.liveBytes / 1048576.0, static_cast<unsigned long long>(d.slotTextures),
             d.slotBytes / 1048576.0, d.atlasCapacity, d.atlasTiles, d.hudSprites, d.hudCells);
    Line(line);
    snprintf(line, sizeof(line),
             "the sprite atlas: %llu sprites in %llu of %llu blocks (by size 8/16/32/64/128: %llu/%llu/%llu/%llu/%llu); a frame %.1f "
             "written, %.2f gave way, %.3f blocks taken over; %llu with a texture of their own for want of room, %llu drawn past "
             "their edges",
             d.sprSprites, d.sprBlocks, d.sprBlocksMax, d.sprBlocksBySize[0], d.sprBlocksBySize[1], d.sprBlocksBySize[2],
             d.sprBlocksBySize[3], d.sprBlocksBySize[4], d.sprWrites / frames, d.sprEvicted / frames, d.sprReclaimed / frames,
             d.sprWaiting, d.sprOutside);
    Line(line);
    char memory[200];
    port_VitaMemory(memory, sizeof(memory));
    Line(memory);
#endif
    sReport.pop_back(); // the last line's end
    SDL_Log("%s", sReport.c_str());
    sReport.clear();
    // The report's own time (its log write mostly) left out of the next period and its first frame
    const unsigned long long end = Now();
    sReportNs = end - now;
    Reset(end);
    sLastFrame = end;
}

void Push(Zone zone, u32 scale)
{
    unsigned long long now = 0;
    if (scale)
    {
        now = Now();
        sProbes++;
    }
    if (sDepth < kMaxDepth)
    {
        Open& open = sStack[sDepth];
        open.zone = zone;
        open.scale = scale;
        open.start = now;
        open.children = 0;
        open.probes = sProbes;
    }
    sDepth++;
}

// A part's time counted in it, the frame and the part it is inside
void Add(Zone zone, long long total, long long self)
{
    sTotal[zone] += total;
    sSelf[zone] += self;
    sCalls[zone]++;
    sFrameTotal[zone] += total;
    if (sDepth > 0 && sDepth <= kMaxDepth)
    {
        sStack[sDepth - 1].children += total;
    }
}
} // namespace

void Begin(Zone zone)
{
    Push(zone, 1);
}

void BeginSampled(Zone zone)
{
    u32 scale = 0;
    if (++sTurn[zone] >= kSampleEvery)
    {
        sTurn[zone] = 0;
        scale = kSampleEvery;
    }
    Push(zone, scale);
}

void End(Zone zone)
{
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
    if (!open.scale)
    {
        // A sampled part not timed this time: only what was counted inside it
        Add(zone, open.children, 0);
        return;
    }
    const long long time = static_cast<long long>(Now() - open.start);
    if (zone == kTiles)
    {
        sTilesProbes += sProbes - open.probes;
    }
    sProbes++;
    const long long self = (time - open.children) * open.scale;
    Add(zone, open.scale == 1 ? time : open.children + self, self);
}

void AddGl(unsigned long long ns)
{
    const long long time = static_cast<long long>(ns);
    sProbes += 2; // the renderer's
    sGlAll += ns;
    if (sDepth > 0 && sDepth <= kMaxDepth)
    {
        sGlIn[sStack[sDepth - 1].zone] += time;
    }
    Add(kGl, time, time);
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
        mStart = Now();
    }
}

SampleScope::~SampleScope()
{
    if (mOn)
    {
        const unsigned long long time = Now() - mStart;
        sProbes++;
        AddSampled(mPart, time, sGlAll - mGlStart);
    }
}

void SampleSplit::NextOn(Sampled part)
{
    const unsigned long long now = Now();
    sProbes++;
    if (mPart != kSampledParts)
    {
        AddSampled(mPart, now - mStart, sGlAll - mGlStart);
    }
    mPart = part;
    mStart = now;
    mGlStart = sGlAll;
}

void QueueLit(s32 core, u32 prims, unsigned long long timedNs, u32 timed)
{
    if (!gOn || core < 0 || core >= kQueueCores)
    {
        return;
    }
    sQueuePrims[core] += prims;
    sQueueTimedNs += timedNs;
    sQueueTimed += timed;
}

void QueueWait(unsigned long long ns)
{
    if (gOn)
    {
        sQueueWaitNs += ns;
    }
}

void StepDone()
{
    sSteps++;
    sFrameSteps++;
}

void FrameDrawn()
{
    const bool on = PortSettings::Profiler();
    const unsigned long long now = Now();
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
    if (sLastFrame && now - sLastFrame > kLateNs)
    {
        const unsigned long long flip = sFrameTotal[kFlip] > 0 ? static_cast<unsigned long long>(sFrameTotal[kFlip]) : 0;
        sLate++;
        if (now - sLastFrame - (flip < now - sLastFrame ? flip : now - sLastFrame) <= kHeldNs)
        {
            sHeld++;
            sHeldFlipNs += flip;
        }
    }
    if (sLastFrame && now - sLastFrame > sFrameMax)
    {
        sFrameMax = now - sLastFrame;
        memcpy(sWorst, sFrameTotal, sizeof(sWorst));
        sWorstSteps = sFrameSteps;
    }
    memset(sFrameTotal, 0, sizeof(sFrameTotal));
    sFrameSteps = 0;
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

void BeginSampled(Zone)
{
}

void End(Zone)
{
}

void AddGl(unsigned long long)
{
}

void QueueLit(s32, u32, unsigned long long, u32)
{
}

void QueueWait(unsigned long long)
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
