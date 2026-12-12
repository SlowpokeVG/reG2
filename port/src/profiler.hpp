// PROFILER (CHEATS): where a frame's time goes, written to the log (reG2.log on the Vita) every 5 seconds as lines that
// start with PROFILE: the game's steps and the frame's drawing split into their parts (each part's whole time, its own
// without its parts', the calls into vitaGL inside it), how many of each thing there were, the pools' use and, on the
// Vita, the renderer's draw calls (why each batch ended, how many one texture for all would leave), its textures and
// the memory left; and the slowest frame's parts. Off, a part costs a test of a flag.
#pragma once
#include "types.hpp"

namespace PortProfile
{
// The parts, each listed under the one it is usually met in (kParents in profiler.cpp). A part met inside another
// counts in that one's whole time and not in its own.
enum Zone
{
    kStep, // a step of the game (the port's frame loop, the network's included)
    kUpdate, // Game::UpdateGame
    kPlayers,
    kPeds, // PedManager::PedsService
    kPedsUpdate, // the peds' own updates
    kPedsSpawn, // the walkers and drivers added and taken away
    kTransport,
    kCars, // CarManager::CarsService
    kCarsUpdate,
    kCarAi, // a car's AI (CarAI::AI_Service): the road ahead, the turns, the probes for what is in the way
    kCarPhysics, // a car's physics (Car::ServicePhysics): its moves, the collisions found and answered
    kCarGrid, // a car taken out of the collision grid and put back (SpriteGrid's region buckets)
    kTraffic, // the traffic's cars added
    kObjects,
    kScripts,
    kPolice, // the police, the emergency crews and the ambulances
    kParticles,
    kHudUpdate,
    kSound,
    kAfterStep, // the port's: autosave, retry, cheats
    kDraw, // a frame drawn, the flip included
    kInterp, // the sprites moved to their drawn places and back
    kGameDraw, // Game::Draw
    kCollect, // the sprites in view put in draw order (SpriteGrid::DrawSpritesClipped)
    kMap, // MapRenderer::Draw: the blocks, with the sprites between their layers
    kAo, // ambient occlusion's blocks kept up to date (PortAmbientOcclusion::Update)
    kLightsSubmit, // the level's lights in view and the port's handed to the renderer
    kTiles, // a layer's blocks drawn (MapRenderer::RenderBlockAt): the game's faces, and the renderer's side (lighting, batching)
    kSprites, // SpriteRenderer's sprites of a layer
    kShadows, // the sprites' soft shadows (shadows.cpp)
    kQuads, // the renderer's side of a sprite or a picture (gbh_DrawQuad)
    kBlood, // BLOOD EFFECTS' draws (blood_effects.cpp): the cars' drops, the tracks, prints and stains on the ground
    kLamps,
    kFire,
    kShotFlashes, // the shots' flashes (shot_flash.cpp), drawn with the fire's layers
    kSmokeUpdate, // the fire's smoke and embers moved, born and dying, their corners and light (fire_smoke.cpp's Update)
    kSmokeDraw, // their draws: the renderer's side, each corner lit on the CPU
    kGunFx, // GUN EFFECTS (gun_fx.cpp): the guns' heat, the smoke's and the casings' moves, their draws
    kHaze,
    kHud,
    kMinimap, // the port's minimap on the HUD (PortMinimap::Draw)
    kEndScene, // the renderer's end of the scene: the last batch, the post effects
    kFlip, // the frame shown: the wait for the GPU and the screen in it
    kGl, // a call into vitaGL (vgl_renderer.cpp): the other parts' own times are without it
    kZones
};

enum Counter
{
    kSpritesDrawn,
    kShadowsDrawn,
    kTilesDrawn,
    kBlocks, // the map's places looked at (MapRenderer::RenderBlockAt), each layer's
    kBlocksFilled, // those with a block
    kMasksBuilt, // a car's damage or lights mask built again, its texture uploaded again
    kTexturesFreed, // textures freed with the renderer's texture memory low (gbh_api's EvictTextures)
    kMovedConverted, // a moved texture's pixels converted for a new place (gbh_api's MOVED TEXTURES: the HUD's rolling digits)
    kMovedReused, // its texture for a place converted before taken instead
    kLights, // the lights handed to the renderer
    kLitDraws, // the tiles and quads lit by them on the CPU
    kLightGrids, // the lights binned by the map's cells (NearLights' grid), built again when the list changed
    kLightTests, // the lights looked at for those (NearLights): those of their cells
    kNearLights, // and found near
    kCornersLit, // the corners of those with lights near (LightVertex)
    kCornersCached, // of them, a tile's whose sum another tile had found (gbh_api.cpp's LIGHT CACHE)
    kGridQueries, // the collision grid's queries (SpriteGrid: what collides with a sprite or a rect, the nearest sprite)
    kGridLinks, // the sprites looked at in them, a cell's each
    kGridCells, // the grid's cells stepped over to reach a query's, an add's or a removal's (a row is a list)
    kBloodCarQuads, // BLOOD EFFECTS' quads drawn: the cars' drops,
    kBloodTrackQuads, // the tyres' tracks,
    kBloodPrintQuads, // the footprints, a quad a texel,
    kBloodStainQuads, // the shots' stains, a quad a texel
    kGunSmokeQuads, // GUN EFFECTS' quads drawn: the smoke's puffs,
    kGunCasingQuads, // the casings and the shadows of those in the air
    kCounters
};

// What a draw is, for the renderer's counts.
enum DrawKind
{
    kDrawTile,
    kDrawQuad, // the sprites
    kDrawShadow,
    kDrawHud, // the HUD's pictures and text (Hud::DrawGui's quads, port/src/draw_queue.hpp's PortHudScope)
    kDrawLamp, // the Vita's lamp pools (port_DrawLampPool)
    kDrawSmoke, // FIRE EFFECTS' smoke and embers (port_DrawParticles)
    kDrawOther,
    kDrawKinds
};

// Why a batch of draws ended in a draw call.
enum FlushReason
{
    kFlushTexture, // the next draw's texture was another
    kFlushShadow, // a soft shadow after a quad or the other way
    kFlushState, // other blending or filtering
    kFlushFull,
    kFlushUpload, // its texture uploaded or freed
    kFlushOther, // a clip, the scene's end
    kFlushReasons
};

// The renderer's counts since it started, all unsigned long long (profiler.cpp takes their differences in order).
struct RenderStats
{
    unsigned long long calls;
    unsigned long long verts;
    unsigned long long blendSwitches;
    unsigned long long textures; // the textures drawn with, each counted once a frame
    unsigned long long uploads;
    unsigned long long callsKind[kDrawKinds];
    // Pixels of the target each kind's triangles cover, overdraw counted each time and off-screen parts too; the bloom's
    // passes and the frame's last copy
    unsigned long long pixelsKind[kDrawKinds];
    unsigned long long postPixels;
    unsigned long long flush[kFlushReasons];
    // Draw calls had the game's sprites and tiles been in one texture, and with the shadows drawn by the sprites' program
    unsigned long long forecastAtlas;
    unsigned long long forecastAtlasShadows;
    // Microseconds in vitaGL: the draws, the uploads and frees, the bloom and the frame's last copy, the rest; the swap
    unsigned long long drawUs, uploadUs, postUs, otherUs, swapUs;
    // Microseconds the profiler's pixel count took (1 frame in kSampleEvery), out of vitaGL's draws and in the parts' times
    unsigned long long pixelUs;
    // At the time: textures, their bytes with their mip levels, and those of the game's sprites and tiles
    unsigned long long liveTextures, liveBytes, slotTextures, slotBytes;
    // At the time: the tiles in the Vita's tile atlas, and the most it holds; the HUD's sprites copied into it, and its
    // cells they take
    unsigned long long atlasTiles, atlasCapacity;
    unsigned long long hudSprites, hudCells;
    // The Vita's sprite atlas. At the time: the sprites in it, its blocks taken (of sprBlocksMax), by their sprites' size
    // (8 to 128 texels), the sprites with a texture of their own for want of room. Counts: copies written, copies that
    // gave way to others (their sprites uploaded again when drawn), blocks taken over by another size, sprites drawn past
    // their copy's edges (a texture of their own from then on)
    unsigned long long sprSprites, sprBlocks, sprBlocksMax, sprBlocksBySize[5], sprWaiting;
    unsigned long long sprWrites, sprEvicted, sprReclaimed, sprOutside;
};

extern bool gOn;

// Parts too short for two probes of their own each time (a tile's work is a few microseconds, a probe about one): timed
// once in kSampleEvery and scaled up
const u32 kSampleEvery = 8;

void Begin(Zone zone);
// A part met hundreds of times a frame (a quad, a shadow): its calls and the parts and vitaGL's calls inside it counted
// each time, its own time read once in kSampleEvery and scaled up
void BeginSampled(Zone zone);
void End(Zone zone);
// The time of a call into vitaGL, in nanoseconds, timed by the renderer (vgl_renderer.cpp's GLTime): the part kGl inside
// the part open
void AddGl(unsigned long long ns);

inline void Count(Counter counter, u32 n = 1)
{
    extern u32 gCounts[kCounters];
    if (gOn)
    {
        gCounts[counter] += n;
    }
}

class Scope
{
  public:
    explicit Scope(Zone zone) : mZone(zone), mOn(gOn)
    {
        if (mOn)
        {
            Begin(zone);
        }
    }
    ~Scope()
    {
        if (mOn)
        {
            End(mZone);
        }
    }

  private:
    Zone mZone;
    bool mOn;
};

class SampledScope
{
  public:
    explicit SampledScope(Zone zone) : mZone(zone), mOn(gOn)
    {
        if (mOn)
        {
            BeginSampled(zone);
        }
    }
    ~SampledScope()
    {
        if (mOn)
        {
            End(mZone);
        }
    }

  private:
    Zone mZone;
    bool mOn;
};

// The renderer's side of a tile, timed in parts once in kSampleEvery, less vitaGL's time inside, and scaled up
enum Sampled
{
    kSampledTiles,      // the renderer's side of a tile (gbh_DrawTile): its lighting and batching
    kSampledTileSetup,  // of another tile drawn at once: up to its lighting (RenderVerts), the texture found
    kSampledTileLights, // its lights found and its corners lit
    kSampledTileSubmit, // its vertices made and batched
    kSampledQueueSetup,    // of a tile through the DRAW QUEUE, on the main thread: up to its handing over
    kSampledQueueHandOver, // its corners copied into the queue and the cores told
    kSampledQueueSubmit,   // lit by a core, batched (the renderer's DrawPacked or DrawPolygon)
    kSampledParts
};

// A call timed whole when due (one in kSampleEvery, the caller's turn)
class SampleScope
{
  public:
    SampleScope(Sampled part, bool due);
    ~SampleScope();

  private:
    Sampled mPart;
    bool mOn;
    unsigned long long mStart;
    unsigned long long mGlStart;
};

// A call's parts timed one after the other when on: Next closes the part running and starts the next one
class SampleSplit
{
  public:
    explicit SampleSplit(bool on) : mOn(on), mPart(kSampledParts), mStart(0), mGlStart(0) {}
    ~SampleSplit()
    {
        if (mOn)
        {
            NextOn(kSampledParts);
        }
    }
    void Next(Sampled part)
    {
        if (mOn)
        {
            NextOn(part);
        }
    }
    // The part running closed, none after it
    void Stop()
    {
        if (mOn)
        {
            NextOn(kSampledParts);
            mOn = false;
        }
    }

  private:
    void NextOn(Sampled part);

    bool mOn;
    Sampled mPart;
    unsigned long long mStart;
    unsigned long long mGlStart;
};

// The DRAW QUEUE's (gbh_api.cpp), from the main thread: the primitives a core lit (0 the main thread, 1 and 2 the
// workers), the time of those of them timed (one in kSampleEvery) and how many; and the main thread's wait for the cores.
void QueueLit(s32 core, u32 prims, unsigned long long timedNs, u32 timed);
void QueueWait(unsigned long long ns);

// After each step of the game
void StepDone();
// After each frame drawn, outside every part: the setting followed, the log's lines once 5 seconds are in.
void FrameDrawn();
} // namespace PortProfile

#if defined(GTA2_PORT)
#define PORT_PROFILE_CAT2(a, b) a##b
#define PORT_PROFILE_CAT(a, b) PORT_PROFILE_CAT2(a, b)
// The rest of the block as that part
#define PORT_PROFILE(zone) PortProfile::Scope PORT_PROFILE_CAT(portProfile, __LINE__)(PortProfile::zone)
// The same for a part met hundreds of times a frame (BeginSampled)
#define PORT_PROFILE_SAMPLED(zone) PortProfile::SampledScope PORT_PROFILE_CAT(portProfile, __LINE__)(PortProfile::zone)
// A statement as that part
#define PORT_PROFILED(zone, statement)                                                                                      \
    {                                                                                                                       \
        PORT_PROFILE(zone);                                                                                                 \
        statement;                                                                                                          \
    }
// A statement as a part met hundreds of times a frame
#define PORT_PROFILED_SAMPLED(zone, statement)                                                                              \
    {                                                                                                                       \
        PORT_PROFILE_SAMPLED(zone);                                                                                         \
        statement;                                                                                                          \
    }
#else
#define PORT_PROFILE(zone)
#define PORT_PROFILE_SAMPLED(zone)
#define PORT_PROFILED(zone, statement) statement
#define PORT_PROFILED_SAMPLED(zone, statement) statement
#endif
