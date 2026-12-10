// The minimap's map drawn from the level: each block flat in the level's colours, lit as a model; in the SCANNER skin on an
// old monitor, slightly curved, with fine scanlines, a faint flicker, dark corners under the glass, now and then a radar
// pulse from the player and a band rolling down the screen. Also the icons' lamps and glows.
#include "minimap_internal.hpp"
#if defined(GTA2_PORT_SDL)
#include "settings.hpp"
#include "map_0x370.hpp"
#include "workers.hpp"
#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace PortMinimap
{
namespace
{
const f32 kPi = 3.14159265f;
const s32 kGlassSize = 96;
// The pulse: once every so many seconds, from the player to the edge in this many.
const f32 kPulseEvery = 10.0f;
const f32 kPulseSeconds = 1.4f;
// Now and then a band rolls down the screen as an old monitor loses its sync: so long, so tall (of the screen), the
// picture inside it shifted sideways by so many HUD pixels.
const f32 kRollEvery = 14.0f;
const f32 kRollSeconds = 0.9f;
const f32 kRollHeight = 0.14f;
const f32 kRollShift = 1.5f;
// The flicker: the screen up to this much darker.
const f32 kFlicker = 0.02f;
const f32 kScreenLens = 0.15f;

// The old monitor's effects: in the scanner skin.
bool Monitor()
{
    return PortSettings::MinimapSkin() == 0;
}

f32 sPulseTime;       // seconds into the pulse's period
f32 sRollTime = 6.0f; // seconds into the rolling band's period, apart from the pulse
f32 sFlicker;         // how much darker the screen is this moment

f32 Smooth(f32 a, f32 b, f32 v)
{
    const f32 t = Clamp01((v - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}

// Each texel's height in levels, sea and empty blocks at the ground's.
std::vector<f32> TexelHeights()
{
    std::vector<f32> h(static_cast<size_t>(kMapTexels) * kMapTexels);
    for (s32 y = 0; y < kMapTexels; y++)
    {
        for (s32 x = 0; x < kMapTexels; x++)
        {
            const s32 bx = x / kTexelsPerBlock, by = y / kTexelsPerBlock;
            const s8 level = sHeights[by][bx];
            h[static_cast<size_t>(y) * kMapTexels + x] = sWater[by][bx] ? 1.0f : static_cast<f32>(level < 2 ? 2 : level);
        }
    }
    return h;
}

// A box blur of radius r, rows then columns.
std::vector<f32> Blur(const std::vector<f32>& in, s32 r)
{
    const s32 n = kMapTexels;
    std::vector<f32> tmp(in.size()), out(in.size());
    const auto row = [&](s32 y) { return static_cast<size_t>(y < 0 ? 0 : (y >= n ? n - 1 : y)) * n; };
    for (s32 a = 0; a < n; a++)
    {
        const f32* src = &in[static_cast<size_t>(a) * n];
        const auto at = [&](s32 b) { return src[b < 0 ? 0 : (b >= n ? n - 1 : b)]; };
        f32 sum = 0;
        for (s32 b = -r; b <= r; b++)
        {
            sum += at(b);
        }
        for (s32 b = 0; b < n; b++)
        {
            tmp[static_cast<size_t>(a) * n + b] = sum / (2 * r + 1);
            sum += at(b + r + 1) - at(b - r);
        }
    }
    // Down the columns a row at a time, each column's running sum kept apart: memory read in order.
    std::vector<f32> sums(n, 0.0f);
    for (s32 b = -r; b <= r; b++)
    {
        for (s32 x = 0; x < n; x++)
        {
            sums[x] += tmp[row(b) + x];
        }
    }
    for (s32 y = 0; y < n; y++)
    {
        const size_t add = row(y + r + 1), drop = row(y - r);
        for (s32 x = 0; x < n; x++)
        {
            out[static_cast<size_t>(y) * n + x] = sums[x] / (2 * r + 1);
            sums[x] += tmp[add + x] - tmp[drop + x];
        }
    }
    return out;
}

f32 Channel(u32 c, s32 k)
{
    return ((c >> (8 * k)) & 0xFF) / 255.0f;
}

// A block's ground as the map shows it: the sea, a road, a pavement, a field, a rail or a roof.
enum Ground
{
    kSea,
    kRoad,
    kPavement,
    kField,
    kRail,
    kRoof,
    kNumGrounds,
};

// Each block's lowest land within kGroundRadius blocks: the street level a building stands above.
const s32 kGroundRadius = 10;

std::vector<s8> StreetLevels()
{
    std::vector<s8> across(kMapBlocks * kMapBlocks), out(kMapBlocks * kMapBlocks);
    const auto low = [](s32 x, s32 y) { return sWater[y][x] ? static_cast<s8>(127) : sHeights[y][x]; };
    for (s32 y = 0; y < kMapBlocks; y++)
    {
        for (s32 x = 0; x < kMapBlocks; x++)
        {
            s8 m = 127;
            for (s32 k = (x < kGroundRadius ? 0 : x - kGroundRadius); k <= x + kGroundRadius && k < kMapBlocks; k++)
            {
                m = low(k, y) < m ? low(k, y) : m;
            }
            across[y * kMapBlocks + x] = m;
        }
    }
    for (s32 y = 0; y < kMapBlocks; y++)
    {
        for (s32 x = 0; x < kMapBlocks; x++)
        {
            s8 m = 127;
            for (s32 k = (y < kGroundRadius ? 0 : y - kGroundRadius); k <= y + kGroundRadius && k < kMapBlocks; k++)
            {
                m = across[k * kMapBlocks + x] < m ? across[k * kMapBlocks + x] : m;
            }
            out[y * kMapBlocks + x] = m;
        }
    }
    return out;
}

// Roads stay so at any height (bridges, raised highways); anything else above the street is drawn as a roof is, in its
// own colour (a station's platforms). Rails are where the traffic arrows (the low four bits) and the type disagree:
// roads without, fields with (Industrial).
Ground GroundAt(s32 bx, s32 by, s8 street)
{
    if (sWater[by][bx])
    {
        return kSea;
    }
    const s32 z = sHeights[by][bx];
    const gmp_block_info* pBlock = gMap_0x370->GetBlockOrNull(static_cast<u8>(bx), static_cast<u8>(by), static_cast<u8>(z < 0 ? 0 : z));
    const s32 type = pBlock ? pBlock->mSlopeType & 3 : PAVEMENT;
    const bool arrows = pBlock && (pBlock->mArrows & 0x0F);
    if (type == ROAD || (type == FIELD && arrows))
    {
        return type == ROAD && arrows ? kRoad : kRail;
    }
    if (z > street)
    {
        return kRoof;
    }
    return type == PAVEMENT ? kPavement : kField;
}

// Saturation times sat round its grey, then times gain.
void Boost(const f32* pIn, f32 gain, f32 sat, f32* pOut)
{
    const f32 grey = 0.3f * pIn[0] + 0.55f * pIn[1] + 0.15f * pIn[2];
    for (s32 j = 0; j < 3; j++)
    {
        pOut[j] = Clamp01((grey + sat * (pIn[j] - grey)) * gain);
    }
}

// Each block's flat colour, from the level's own lids: the ground the level's average for its kind, livelier (roads
// darker, pavements lighter), and each building (roof blocks joined at one level) its roof's average.
std::vector<f32> FlatColours()
{
    const Picture& map = sPictures[kMapSlot][0];
    std::vector<f32> block(kMapBlocks * kMapBlocks * 3), flat(block.size());
    std::vector<s8> ground(kMapBlocks * kMapBlocks);
    const std::vector<s8> street = StreetLevels();
    for (s32 b = 0; b < kMapBlocks * kMapBlocks; b++)
    {
        const s32 bx = b % kMapBlocks, by = b / kMapBlocks;
        for (s32 t = 0; t < kTexelsPerBlock * kTexelsPerBlock; t++)
        {
            const u32 c = map.mPixels[static_cast<size_t>(by * kTexelsPerBlock + t / kTexelsPerBlock) * kMapTexels + bx * kTexelsPerBlock + t % kTexelsPerBlock];
            for (s32 j = 0; j < 3; j++)
            {
                block[b * 3 + j] += Channel(c, j) / (kTexelsPerBlock * kTexelsPerBlock);
            }
        }
        ground[b] = static_cast<s8>(GroundAt(bx, by, street[b]));
    }
    // Each patch of side by side blocks where in(block) holds, all of one kind, handed to use.
    std::vector<bool> visited(ground.size());
    std::vector<s32> todo, patch;
    const auto patches = [&](const auto& in, const auto& use) {
        visited.assign(ground.size(), false);
        for (s32 b = 0; b < kMapBlocks * kMapBlocks; b++)
        {
            if (visited[b] || !in(b))
            {
                continue;
            }
            patch.clear();
            todo.push_back(b);
            visited[b] = true;
            while (!todo.empty())
            {
                const s32 at = todo.back();
                todo.pop_back();
                patch.push_back(at);
                const s32 x = at % kMapBlocks, y = at / kMapBlocks;
                const s32 next[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
                for (const auto& q : next)
                {
                    const s32 nb = q[1] * kMapBlocks + q[0];
                    if (q[0] >= 0 && q[1] >= 0 && q[0] < kMapBlocks && q[1] < kMapBlocks && !visited[nb] && ground[nb] == ground[b] && in(nb))
                    {
                        visited[nb] = true;
                        todo.push_back(nb);
                    }
                }
            }
            use(patch);
        }
    };
    // Rails run long: a short stretch is a dead end, a road.
    const size_t kMinRail = 12;
    patches([&](s32 b) { return ground[b] == kRail; },
            [&](const std::vector<s32>& p) {
                for (s32 at : p)
                {
                    ground[at] = p.size() < kMinRail ? static_cast<s8>(kRoad) : ground[at];
                }
            });
    f32 sum[kNumGrounds][4] = {};
    const auto move = [&](s32 b, s32 kind) {
        for (s32 j = 0; j < 4; j++)
        {
            const f32 v = j < 3 ? block[b * 3 + j] : 1.0f;
            if (ground[b] >= 0)
            {
                sum[ground[b]][j] -= v;
            }
            sum[kind][j] += v;
        }
        ground[b] = static_cast<s8>(kind);
    };
    const std::vector<s8> typed = ground;
    for (s32 b = 0; b < kMapBlocks * kMapBlocks; b++)
    {
        ground[b] = -1;
        move(b, typed[b]);
    }
    // Levels also mark car parks as fields (Residential): a field as dark as the roads is one, the two kinds' colours
    // settling over a few rounds; a patch smaller than a few blocks stays a field.
    const f32 kRetype = 0.55f;
    const size_t kMinPatch = 4;
    for (s32 round = 0; round < 4; round++)
    {
        f32 mean[2][3];
        for (s32 j = 0; j < 3; j++)
        {
            mean[0][j] = sum[kRoad][3] ? sum[kRoad][j] / sum[kRoad][3] : 0.0f;
            mean[1][j] = sum[kField][3] ? sum[kField][j] / sum[kField][3] : 0.0f;
        }
        for (s32 b = 0; b < kMapBlocks * kMapBlocks; b++)
        {
            if (typed[b] != kField || !sum[kRoad][3])
            {
                continue;
            }
            f32 d[2];
            for (s32 k = 0; k < 2; k++)
            {
                const f32 dr = block[b * 3] - mean[k][0], dg = block[b * 3 + 1] - mean[k][1], db = block[b * 3 + 2] - mean[k][2];
                d[k] = dr * dr + dg * dg + db * db;
            }
            move(b, d[0] < kRetype * d[1] ? kRoad : kField);
        }
    }
    patches([&](s32 b) { return typed[b] == kField && ground[b] == kRoad; },
            [&](const std::vector<s32>& p) {
                for (s32 at : p)
                {
                    move(at, p.size() < kMinPatch ? kField : kRoad);
                }
            });
    static const f32 kGain[kNumGrounds] = {0.85f, 0.8f, 1.2f, 1.0f, 0.5f, 1.0f};
    f32 kinds[kNumGrounds][3];
    for (s32 k = 0; k < kNumGrounds; k++)
    {
        const f32 average[3] = {sum[k][3] ? sum[k][0] / sum[k][3] : 0.2f, sum[k][3] ? sum[k][1] / sum[k][3] : 0.2f, sum[k][3] ? sum[k][2] / sum[k][3] : 0.2f};
        Boost(average, kGain[k], 1.8f, kinds[k]);
    }
    std::vector<bool> seen(ground.size(), false);
    std::vector<s32> stack, building;
    for (s32 b = 0; b < kMapBlocks * kMapBlocks; b++)
    {
        if (ground[b] != kRoof)
        {
            memcpy(&flat[b * 3], kinds[ground[b]], sizeof(kinds[0]));
            continue;
        }
        if (seen[b])
        {
            continue;
        }
        // The building: its roof blocks at this level, side by side.
        const s8 level = sHeights[b / kMapBlocks][b % kMapBlocks];
        f32 c[3] = {0, 0, 0};
        building.clear();
        stack.push_back(b);
        seen[b] = true;
        while (!stack.empty())
        {
            const s32 at = stack.back();
            stack.pop_back();
            building.push_back(at);
            for (s32 j = 0; j < 3; j++)
            {
                c[j] += block[at * 3 + j];
            }
            const s32 x = at % kMapBlocks, y = at / kMapBlocks;
            const s32 next[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
            for (const auto& q : next)
            {
                const s32 nb = q[1] * kMapBlocks + q[0];
                if (q[0] >= 0 && q[1] >= 0 && q[0] < kMapBlocks && q[1] < kMapBlocks && !seen[nb] && ground[nb] == kRoof &&
                    sHeights[q[1]][q[0]] == level)
                {
                    seen[nb] = true;
                    stack.push_back(nb);
                }
            }
        }
        for (f32& v : c)
        {
            v /= building.size();
        }
        f32 roof[3];
        Boost(c, 1.0f, 1.5f, roof);
        for (s32 at : building)
        {
            memcpy(&flat[at * 3], roof, sizeof(roof));
        }
    }
    return flat;
}

// x to the 28th power, as powf gives it to within a rounding or two: the highlight's sharpness, met for every texel.
f32 Pow28(f32 x)
{
    const f32 x2 = x * x, x4 = x2 * x2, x8 = x4 * x4, x16 = x8 * x8;
    return x16 * x8 * x4;
}

// What the screen's texels are worked out from (BuildScreen), and the rows of them one part works out.
struct ScreenRows
{
    const f32* pFlat;  // each block's flat colour (FlatColours)
    const f32* pH;     // each texel's height (TexelHeights)
    const f32* pBevel; // those a little blurred, for the roofs' bevelled edges
    const f32* pWide;  // and much blurred, for the ground's darkening by the walls
    u32* pOut;
    s32 mTop, mBottom;
};

// Light from the top left, a little raised; the flat ground lit at 1.
const f32 kLightX = -0.55f, kLightY = -0.55f, kLightZ = 0.63f;
// How far to the top left what stands higher shades, in texels.
const s32 kShadowReach = 14;

void ShadeRows(const ScreenRows& rows)
{
    const s32 n = kMapTexels;
    const f32* h = rows.pH;
    const f32* bevel = rows.pBevel;
    const f32 lx = kLightX, ly = kLightY, lz = kLightZ;
    const f32 hx = lx, hy = ly, hz = lz + 1.0f, hl = sqrtf(hx * hx + hy * hy + hz * hz);
    const f32 flatSpec = Pow28(hz / hl);
    // How much more what stands k texels to the top left must rise to shade.
    f32 drop[kShadowReach + 1];
    for (s32 k = 0; k <= kShadowReach; k++)
    {
        drop[k] = k * 0.3f;
    }
    for (s32 y = rows.mTop; y < rows.mBottom; y++)
    {
        for (s32 x = 0; x < n; x++)
        {
            const size_t i = static_cast<size_t>(y) * n + x;
            const auto b = [&](s32 dx, s32 dy) {
                const s32 xx = x + dx < 0 ? 0 : (x + dx >= n ? n - 1 : x + dx);
                const s32 yy = y + dy < 0 ? 0 : (y + dy >= n ? n - 1 : y + dy);
                return bevel[static_cast<size_t>(yy) * n + xx];
            };
            const f32 nx = (b(-1, 0) - b(1, 0)) * 1.3f, ny = (b(0, -1) - b(0, 1)) * 1.3f;
            const f32 nl = sqrtf(nx * nx + ny * ny + 1.0f);
            const f32 diffuse = MaxF((nx * lx + ny * ly + lz) / nl, 0.0f) / lz;
            const f32 spec = 0.5f * MaxF(Pow28(MaxF((nx * hx + ny * hy + hz) / (nl * hl), 0.0f)) - flatSpec, 0.0f);
            // What stands higher to the top left shades this texel, the further the more it must rise: by the most it
            // rises over that, clamped (as clamped, then the most).
            const s32 reach = x < y ? (x < kShadowReach ? x : kShadowReach) : (y < kShadowReach ? y : kShadowReach);
            f32 rises = -1.0f;
            for (s32 k = 1; k <= reach; k++)
            {
                rises = MaxF(rises, h[i - static_cast<size_t>(k) * (n + 1)] - h[i] - drop[k]);
            }
            const f32 shadow = reach ? Clamp01(rises * 1.5f) : 0.0f;
            const f32 occlusion = Clamp01((rows.pWide[i] - h[i]) * 0.22f);
            const f32 edge = x > 0 && x < n - 1 && y > 0 && y < n - 1
                                 ? Clamp01(MaxF(MaxF(h[i] - h[i - 1], h[i] - h[i + 1]), MaxF(h[i] - h[i - n], h[i] - h[i + n])))
                                 : 0.0f;
            const f32 rise = h[i] > 3.0f ? MinF(h[i] - 3.0f, 5.0f) : 0.0f;
            const f32 light = (0.6f + 0.4f * diffuse) * (1.0f - 0.38f * shadow) * (1.0f - occlusion) * (1.0f + 0.04f * rise) * (1.0f - 0.35f * edge);
            const f32* c = &rows.pFlat[((y / kTexelsPerBlock) * kMapBlocks + x / kTexelsPerBlock) * 3];
            const f32 rgb[3] = {c[0] * light + spec * 0.55f, c[1] * light + spec * 0.5f, c[2] * light + spec * 0.4f};
            const f32 grey = 0.3f * rgb[0] + 0.55f * rgb[1] + 0.15f * rgb[2];
            const auto fade = [&](f32 v) {
                const f32 m = MinF(grey + 0.9f * (v - grey), 1.0f);
                return 0.035f + 0.965f * m / (1.0f + 0.2f * m);
            };
            rows.pOut[i] = Rgba(fade(rgb[0]), fade(rgb[1]), fade(rgb[2]), 1.0f);
        }
    }
}

// Part `part` of `parts` of the screen's rows (PortWorkers::Job)
void ShadeRowsPart(void* pRows, s32 part, s32 parts)
{
    ScreenRows rows = *static_cast<const ScreenRows*>(pRows);
    rows.mTop = kMapTexels * part / parts;
    rows.mBottom = kMapTexels * (part + 1) / parts;
    ShadeRows(rows);
}

// The map as a lit model: each block flat in its colour (FlatColours), roof edges bevelled and lit from the top left
// with an outline on their higher side, shadows cast to the bottom right, darker where walls meet the ground; a little
// faded, blacks lifted, as an old monitor shows it. Built while the level loads: its million texels in bands of rows
// on the three cores (PortWorkers), each texel's sum the same as on one; the times logged.
void BuildScreen()
{
    const Uint64 start = SDL_GetTicksNS();
    const Picture& map = sPictures[kMapSlot][0];
    Picture& out = sPictures[kScreenSlot][0];
    const std::vector<f32> flat = FlatColours();
    const std::vector<f32> h = TexelHeights();
    const std::vector<f32> bevel = Blur(h, 1);
    const std::vector<f32> wide = Blur(h, 6);
    const s32 n = kMapTexels;
    out.mWidth = out.mHeight = n;
    out.mPixels.resize(map.mPixels.size());
    const Uint64 prepared = SDL_GetTicksNS();
    ScreenRows rows{flat.data(), h.data(), bevel.data(), wide.data(), out.mPixels.data(), 0, n};
    PortWorkers::Run(ShadeRowsPart, &rows, PortWorkers::kMaxParts);
    out.mVersion++;
    PortWorkers::Part parts[PortWorkers::kMaxParts];
    const s32 count = PortWorkers::LastParts(parts);
    char text[200];
    s32 at = snprintf(text, sizeof(text), "minimap screen: made ready in %.0f ms, shaded in %.0f ms; its parts", (prepared - start) / 1e6,
                      (SDL_GetTicksNS() - prepared) / 1e6);
    for (s32 p = 0; p < count && at > 0 && static_cast<size_t>(at) < sizeof(text); p++)
    {
        at += snprintf(text + at, sizeof(text) - at, "%s %.0f ms on core %d", p ? "," : "", parts[p].mUs / 1e3, static_cast<int>(parts[p].mCpu));
    }
    SDL_Log("%s", text);
}

// Glass over the map, in the HUD's manner: a soft highlight to the top left with a bright spot, a dark rim inside the
// frame deeper at the bottom right, and a thin glint along that edge. Shaped by the frame's own opening (frame, its hole
// inset texels in at 1x): each texel's distance to the frame, rounded corners and all.
void BuildGlass(Slot frame, f32 inset, f32 rim)
{
    for (s32 s = 0; s < 2; s++)
    {
        const Picture& f = sPictures[frame][s];
        Picture& p = sPictures[kGlassSlot][s];
        const s32 w = f.mWidth, h = f.mHeight, hole = static_cast<s32>(inset * (s + 1) + 0.5f);
        const s32 size = w - 2 * hole;
        if (size <= 0 || h != w)
        {
            continue;
        }
        // Distance to the frame's opaque texels, in texels (a chamfer transform, two passes).
        std::vector<f32> dist(static_cast<size_t>(w) * h);
        for (s32 i = 0; i < w * h; i++)
        {
            dist[i] = (f.mPixels[i] >> 24) >= 128 ? 0.0f : 1e6f;
        }
        const f32 kDiagonal = 1.41421f;
        const auto relax = [&](s32 x, s32 y, s32 dx, s32 dy, f32 cost) {
            const s32 nx = x + dx, ny = y + dy;
            if (nx >= 0 && ny >= 0 && nx < w && ny < h)
            {
                f32& d = dist[static_cast<size_t>(y) * w + x];
                d = MinF(d, dist[static_cast<size_t>(ny) * w + nx] + cost);
            }
        };
        for (s32 y = 0; y < h; y++)
        {
            for (s32 x = 0; x < w; x++)
            {
                relax(x, y, -1, 0, 1.0f), relax(x, y, 0, -1, 1.0f), relax(x, y, -1, -1, kDiagonal), relax(x, y, 1, -1, kDiagonal);
            }
        }
        for (s32 y = h - 1; y >= 0; y--)
        {
            for (s32 x = w - 1; x >= 0; x--)
            {
                relax(x, y, 1, 0, 1.0f), relax(x, y, 0, 1, 1.0f), relax(x, y, 1, 1, kDiagonal), relax(x, y, -1, 1, kDiagonal);
            }
        }
        // One HUD pixel more each side, as the map bleeds under the frame (View::mBleed).
        const s32 margin = s + 1, outer = size + 2 * margin;
        p.mWidth = p.mHeight = outer;
        p.mPixels.assign(static_cast<size_t>(outer) * outer, 0);
        for (s32 y = 0; y < outer; y++)
        {
            for (s32 x = 0; x < outer; x++)
            {
                const f32 d = dist[static_cast<size_t>(y + hole - margin) * w + x + hole - margin];
                if (d <= 0.0f)
                {
                    continue;
                }
                const f32 u = (x - margin + 0.5f) / size * 2.0f - 1.0f, v = (y - margin + 0.5f) / size * 2.0f - 1.0f;
                const f32 edge = (d - 0.5f) / (size / 2.0f);
                // The highlight: a tilted ellipse toward the top left, and a small spot in it.
                const f32 a = -0.6f, cu = u + 0.32f, cv = v + 0.42f;
                const f32 eu = (cu * cosf(a) - cv * sinf(a)) / 0.78f, ev = (cu * sinf(a) + cv * cosf(a)) / 0.36f;
                const f32 band = 0.13f * (1.0f - Smooth(0.55f, 1.0f, sqrtf(eu * eu + ev * ev)));
                const f32 su = u + 0.55f, sv = v + 0.6f;
                const f32 spot = 0.22f * (1.0f - Smooth(0.0f, 0.1f, sqrtf(su * su + sv * sv)));
                const f32 glint = 0.15f * (1.0f - Smooth(0.0f, 0.05f, fabsf(edge - 0.035f))) * Smooth(0.2f, 0.9f, (u + v) * 0.5f + 0.5f);
                const f32 white = Clamp01(band + spot + glint);
                // The rim: darker toward the bottom right, where the frame's shadow falls.
                const f32 depth = rim * (1.0f - Smooth(0.0f, 0.2f + 0.1f * (u + v), edge)) * (0.75f + 0.25f * (u + v));
                const f32 dark = Clamp01(depth) * (1.0f - white);
                const f32 alpha = Clamp01(white + dark);
                const f32 grey = alpha > 0.0f ? white / alpha : 0.0f;
                p.mPixels[static_cast<size_t>(y) * outer + x] = Rgba(grey, grey, grey * 0.97f, alpha);
            }
        }
        p.mVersion++;
    }
}

// A soft round glow, premultiplied (white times its strength), for the additive glows.
void BuildHalo()
{
    for (s32 s = 0; s < 2; s++)
    {
        Picture& p = sPictures[kHaloSlot][s];
        const s32 size = 16 * (s + 1);
        p.mWidth = p.mHeight = size;
        p.mPixels.resize(static_cast<size_t>(size) * size);
        for (s32 y = 0; y < size; y++)
        {
            for (s32 x = 0; x < size; x++)
            {
                const f32 u = (x + 0.5f) / size * 2.0f - 1.0f, v = (y + 0.5f) / size * 2.0f - 1.0f;
                const f32 r = sqrtf(u * u + v * v);
                const f32 g = r >= 1.0f ? 0.0f : powf(1.0f - r, 2.2f);
                p.mPixels[static_cast<size_t>(y) * size + x] = Rgba(g, g, g, g);
            }
        }
        p.mVersion++;
    }
}

// A small lamp as on the HUD: a bronze ring lit from the top left, a dithered grey cap to tint, and its highlight.
void BuildBead()
{
    static const f32 kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    for (s32 s = 0; s < 2; s++)
    {
        Picture& body = sPictures[kBeadSlot][s];
        Picture& shine = sPictures[kBeadShineSlot][s];
        Picture& ring = sPictures[kBeadRimSlot][s];
        const s32 size = 8 * (s + 1);
        for (Picture* p : {&body, &shine, &ring})
        {
            p->mWidth = p->mHeight = size;
            p->mPixels.assign(static_cast<size_t>(size) * size, 0);
        }
        for (s32 y = 0; y < size; y++)
        {
            for (s32 x = 0; x < size; x++)
            {
                const f32 u = (x + 0.5f) / size * 2.0f - 1.0f, v = (y + 0.5f) / size * 2.0f - 1.0f;
                const f32 r = sqrtf(u * u + v * v);
                if (r > 1.05f)
                {
                    continue;
                }
                const u32 hash = (x * 73856093u) ^ (y * 19349663u) ^ (s * 83492791u);
                const f32 grain = ((hash >> 7) % 100) / 100.0f * 0.16f - 0.08f;
                const f32 dither = kBayer[y & 3][x & 3] / 16.0f;
                const size_t i = static_cast<size_t>(y) * size + x;
                if (r > 0.68f)
                {
                    // Bronze to khaki as it faces the light (top left), with a dark outer edge.
                    const f32 lit = Clamp01(0.5f - 0.45f * (u + v) / r + grain) * (r > 0.92f ? 0.45f : 1.0f);
                    const f32 t = floorf(lit * 4.0f + dither) / 4.0f;
                    ring.mPixels[i] = Rgba(0.27f + 0.32f * t, 0.21f + 0.35f * t, 0.14f + 0.32f * t, 1.0f);
                    continue;
                }
                const f32 nu = u / 0.68f, nv = v / 0.68f, nz = sqrtf(MaxF(1.0f - nu * nu - nv * nv, 0.0f));
                const f32 lit = Clamp01(0.4f + 0.6f * (-0.5f * nu - 0.55f * nv + 0.67f * nz) + grain);
                const f32 shade = floorf(lit * 4.0f + dither) / 4.0f;
                body.mPixels[i] = Rgba(0.25f + 0.75f * shade, 0.25f + 0.75f * shade, 0.25f + 0.75f * shade, 1.0f);
                const f32 du = nu + 0.4f, dv = nv + 0.45f, d = sqrtf(du * du + dv * dv);
                if (d < 0.38f)
                {
                    shine.mPixels[i] = Rgba(1, 0.96f, 0.85f, d < 0.2f ? 0.8f : 0.35f);
                }
            }
        }
        body.mVersion++;
        shine.mVersion++;
        ring.mVersion++;
    }
}

// The art drawn in code, once.
void ReadyArt()
{
    if (!sPictures[kHaloSlot][0].mWidth)
    {
        BuildHalo();
        BuildBead();
    }
}

f32 HalfSize(const View& v)
{
    return (v.mHole[2] - v.mHole[0]) / 2;
}

// The lens's mesh, the same each frame while the hole's size, the lens and the shape stay: per vertex its offset from
// the middle on screen, and that offset with the lens undone (in screen pixels, to divide by the pixels per block).
struct LensMesh
{
    f32 mHalf = -1.0f, mLens = -1.0f, mReach = -1.0f;
    bool mRound = false;
    std::vector<f32> mOffsets; // sx, sy, sx * f, sy * f
    std::vector<f32> mXyuv;
    std::vector<u32> mColours;
};
LensMesh sLensMesh;

const LensMesh& ReadyLensMesh(const View& v)
{
    LensMesh& m = sLensMesh;
    const f32 half = HalfSize(v), k = v.mLens;
    // Square: cells a little past the hole, under the frame. Round: rings round the middle, the last a little past the
    // hole to slide under the frame.
    const f32 reach = v.mRound ? half + 0.5f * v.mUi : half + v.mBleed;
    if (m.mHalf == half && m.mLens == k && m.mReach == reach && m.mRound == v.mRound)
    {
        return m;
    }
    m.mHalf = half, m.mLens = k, m.mReach = reach, m.mRound = v.mRound;
    m.mOffsets.clear();
    // The flat offset shown at screen offset (sx, sy): the lens undone.
    const auto vertex = [&](f32 sx, f32 sy) {
        const f32 s = sqrtf(sx * sx + sy * sy) / half;
        const f32 f = 1.0f / ((1.0f + k) - k * s);
        const f32 p[4] = {sx, sy, sx * f, sy * f};
        m.mOffsets.insert(m.mOffsets.end(), p, p + 4);
    };
    if (v.mRound)
    {
        const s32 kRings = 10, kSides = 48;
        for (s32 r = 0; r < kRings; r++)
        {
            const f32 r0 = reach * r / kRings, r1 = reach * (r + 1) / kRings;
            for (s32 i = 0; i < kSides; i++)
            {
                const f32 a0 = 2 * kPi * i / kSides, a1 = 2 * kPi * (i + 1) / kSides;
                const f32 q[4][2] = {{r0 * cosf(a0), r0 * sinf(a0)}, {r1 * cosf(a0), r1 * sinf(a0)}, {r1 * cosf(a1), r1 * sinf(a1)}, {r0 * cosf(a1), r0 * sinf(a1)}};
                for (s32 c : {0, 1, 2, 0, 2, 3})
                {
                    vertex(q[c][0], q[c][1]);
                }
            }
        }
    }
    else
    {
        const s32 kCells = 16;
        for (s32 j = 0; j < kCells; j++)
        {
            for (s32 i = 0; i < kCells; i++)
            {
                const f32 x0 = -reach + 2 * reach * i / kCells, x1 = -reach + 2 * reach * (i + 1) / kCells;
                const f32 y0 = -reach + 2 * reach * j / kCells, y1 = -reach + 2 * reach * (j + 1) / kCells;
                const f32 q[4][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
                for (s32 c : {0, 1, 2, 0, 2, 3})
                {
                    vertex(q[c][0], q[c][1]);
                }
            }
        }
    }
    m.mXyuv.resize(m.mOffsets.size());
    m.mColours.resize(m.mOffsets.size() / 4);
    return m;
}

// The map as a mesh through the lens: each vertex shows the world where the lens puts it.
void DrawLensMap(const View& v, Slot slot)
{
    const LensMesh& mesh = ReadyLensMesh(v);
    const f32 ppb = v.mPixelsPerBlock;
    const s32 count = static_cast<s32>(mesh.mColours.size());
    f32* pXyuv = sLensMesh.mXyuv.data();
    const f32* pOffset = mesh.mOffsets.data();
    for (s32 i = 0; i < count; i++, pXyuv += 4, pOffset += 4)
    {
        pXyuv[0] = v.mCentreX + pOffset[0];
        pXyuv[1] = v.mCentreY + pOffset[1];
        pXyuv[2] = (v.mPlayerX + pOffset[2] / ppb) / kMapBlocks;
        pXyuv[3] = (v.mPlayerY + pOffset[3] / ppb) / kMapBlocks;
    }
    const u32 white = Rgba(1, 1, 1, v.mAlpha);
    for (u32& c : sLensMesh.mColours)
    {
        c = white;
    }
    if (!v.mRound)
    {
        DrawRect(v.mHole[0] - v.mBleed, v.mHole[1] - v.mBleed, v.mHole[2] + v.mBleed, v.mHole[3] + v.mBleed, Rgba(0.04f, 0.06f, 0.08f, v.mAlpha));
    }
    DrawPicture(slot, 0, mesh.mXyuv.data(), mesh.mColours.data(), count);
}

// Now and then a pulse, a pale ring growing from the player to the edge, its inside lit faintly behind it: in one draw.
void DrawPulse(const View& v)
{
    if (sPulseTime > kPulseSeconds)
    {
        return;
    }
    const s32 kSides = 64;
    static f32 sSin[kSides + 1], sCos[kSides + 1];
    if (sCos[0] != 1.0f)
    {
        for (s32 i = 0; i <= kSides; i++)
        {
            const f32 a = 2 * kPi * i / kSides;
            sSin[i] = sinf(a);
            sCos[i] = cosf(a);
        }
    }
    const f32 t = sPulseTime / kPulseSeconds;
    const f32 reach = HalfSize(v) * 1.42f;
    const f32 r = reach * t, w = MaxF(2.5f * v.mUi, r * 0.18f);
    const f32 fade = (1.0f - t) * (1.0f - t) * v.mAlpha;
    const f32 rr[3] = {MaxF(r - w * 4.0f, 0.0f), MaxF(r - w, 0.0f), r};
    const f32 glow[3] = {0.0f, 0.06f * fade, 0.3f * fade};
    u32 shades[3];
    for (s32 k = 0; k < 3; k++)
    {
        shades[k] = Rgba(0.8f * glow[k], 0.9f * glow[k], glow[k], 1);
    }
    static f32 sXyuv[kSides * 2 * 24];
    static u32 sColours[kSides * 2 * 6];
    f32* pXyuv = sXyuv;
    u32* pColours = sColours;
    for (s32 i = 0; i < kSides; i++)
    {
        for (s32 k = 0; k < 2; k++)
        {
            const f32 q[4][2] = {{rr[k] * sSin[i], -rr[k] * sCos[i]}, {rr[k + 1] * sSin[i], -rr[k + 1] * sCos[i]},
                                 {rr[k + 1] * sSin[i + 1], -rr[k + 1] * sCos[i + 1]}, {rr[k] * sSin[i + 1], -rr[k] * sCos[i + 1]}};
            const u32 g[4] = {shades[k], shades[k + 1], shades[k + 1], shades[k]};
            for (s32 c : {0, 1, 2, 0, 2, 3})
            {
                pXyuv[0] = v.mCentreX + q[c][0];
                pXyuv[1] = v.mCentreY + q[c][1];
                pXyuv[2] = pXyuv[3] = 0;
                *pColours++ = g[c];
                pXyuv += 4;
            }
        }
    }
    port_AddMinimap(true);
    port_DrawMinimap(-1, 0, 0, NULL, 0, sXyuv, sColours, kSides * 2 * 6);
    port_AddMinimap(false);
}

// Dark lines across the screen, every other screen pixel or so: in one draw.
void DrawScanlines(const View& v, f32 strength)
{
    static std::vector<f32> sXyuv;
    static std::vector<u32> sColours;
    sXyuv.clear();
    const f32 step = MaxF(2.0f, floorf(v.mUi * 1.5f + 0.5f));
    for (f32 y = floorf(v.mHole[1]); y < v.mHole[3]; y += step)
    {
        const f32 l = v.mHole[0], t = y, r = v.mHole[2], b = y + step * 0.5f;
        const f32 rect[24] = {l, t, 0, 0, r, t, 0, 0, r, b, 0, 0, l, t, 0, 0, r, b, 0, 0, l, b, 0, 0};
        sXyuv.insert(sXyuv.end(), rect, rect + 24);
    }
    sColours.assign(sXyuv.size() / 4, Rgba(0, 0.02f, 0, strength * v.mAlpha));
    port_DrawMinimap(-1, 0, 0, NULL, 0, sXyuv.data(), sColours.data(), static_cast<s32>(sColours.size()));
}
} // namespace

void ReadyGlass(Slot frame, f32 inset)
{
    static Slot sFrame = kNumSlots;
    if (sFrame != frame)
    {
        sFrame = frame;
        BuildGlass(frame, inset, 0.7f);
    }
}

void ReadyScreen()
{
    static u32 sBuiltFrom; // the map's version the screen was built from, plus one
    const u32 version = sPictures[kMapSlot][0].mVersion + 1;
    ReadyArt();
    if (sBuiltFrom != version && !sPictures[kMapSlot][0].mPixels.empty())
    {
        sBuiltFrom = version;
        BuildScreen();
    }
}

f32 ScreenLens()
{
    return Monitor() ? kScreenLens : 0.0f;
}

void Lens(const View& v, f32* pDx, f32* pDy)
{
    if (v.mLens <= 0.0f)
    {
        return;
    }
    const f32 r = sqrtf(*pDx * *pDx + *pDy * *pDy) / HalfSize(v);
    const f32 f = (1.0f + v.mLens) / (1.0f + v.mLens * r);
    *pDx *= f;
    *pDy *= f;
}

void StepScreen()
{
    static Uint64 sLast;
    const Uint64 now = SDL_GetTicks();
    const f32 dt = sLast ? MinF((now - sLast) / 1000.0f, 0.1f) : 0.0f;
    sLast = now;
    sPulseTime = fmodf(sPulseTime + dt, kPulseEvery);
    sRollTime = fmodf(sRollTime + dt, kRollEvery);
    // A faint flicker: a new brightness some twenty times a second.
    static u32 sSeed = 1;
    static Uint64 sNextFlicker;
    if (now >= sNextFlicker)
    {
        sNextFlicker = now + 50;
        sSeed = sSeed * 1664525u + 1013904223u;
        sFlicker = kFlicker * ((sSeed >> 8) & 0xFF) / 255.0f;
    }
}

void DrawScreenMap(const View& v)
{
    ReadyScreen();
    DrawLensMap(v, kScreenSlot);
    if (!Monitor())
    {
        return;
    }
    // The rolling band: the map again inside it, shifted.
    if (sRollTime < kRollSeconds)
    {
        const f32 h = v.mHole[3] - v.mHole[1], top = v.mHole[1] - kRollHeight * h + (1.0f + kRollHeight) * h * sRollTime / kRollSeconds;
        const f32 band[4] = {v.mHole[0], MaxF(top, v.mHole[1]), v.mHole[2], MinF(top + kRollHeight * h, v.mHole[3])};
        if (band[3] > band[1])
        {
            View shifted = v;
            shifted.mCentreX += kRollShift * v.mUi;
            port_ClipMinimap(band);
            DrawLensMap(shifted, kScreenSlot);
            const f32 clip[4] = {v.mHole[0] - v.mBleed, v.mHole[1] - v.mBleed, v.mHole[2] + v.mBleed, v.mHole[3] + v.mBleed};
            port_ClipMinimap(clip);
        }
    }
    DrawPulse(v);
}

void DrawScreenOver(const View& screen)
{
    if (!Monitor())
    {
        return;
    }
    // Over the map's bleed too, so no strip of it shows untouched where the frame's edge falls between pixels.
    View v = screen;
    v.mHole[0] -= v.mBleed, v.mHole[1] -= v.mBleed, v.mHole[2] += v.mBleed, v.mHole[3] += v.mBleed;
    DrawScanlines(v, 0.16f);
    DrawRect(v.mHole[0], v.mHole[1], v.mHole[2], v.mHole[3], Rgba(0, 0, 0, sFlicker * v.mAlpha));
    if (sRollTime < kRollSeconds)
    {
        const f32 h = v.mHole[3] - v.mHole[1], top = v.mHole[1] - kRollHeight * h + (1.0f + kRollHeight) * h * sRollTime / kRollSeconds;
        port_AddMinimap(true);
        const f32 g = 0.05f * v.mAlpha, edge = 0.1f * v.mAlpha;
        DrawRect(v.mHole[0], MaxF(top, v.mHole[1]), v.mHole[2], MinF(top + kRollHeight * h, v.mHole[3]), Rgba(g, g, g, 1));
        const f32 line = top + kRollHeight * h;
        if (line > v.mHole[1] && line < v.mHole[3])
        {
            DrawRect(v.mHole[0], line - v.mUi * 0.7f, v.mHole[2], line, Rgba(edge, edge, edge, 1));
        }
        port_AddMinimap(false);
    }
    const f32 xyuv[24] = {v.mHole[0], v.mHole[1], 0, 0, v.mHole[2], v.mHole[1], 1, 0, v.mHole[2], v.mHole[3], 1, 1,
                          v.mHole[0], v.mHole[1], 0, 0, v.mHole[2], v.mHole[3], 1, 1, v.mHole[0], v.mHole[3], 0, 1};
    const u32 c = Rgba(1, 1, 1, v.mAlpha);
    const u32 colours[6] = {c, c, c, c, c, c};
    DrawPicture(kGlassSlot, v.mScale, xyuv, colours, 6);
}

void DrawBeadLayer(const View& v, s32 layer, f32 x, f32 y, f32 size, const f32* pRgb, f32 alpha)
{
    ReadyArt();
    const f32 k = floorf(size + 0.5f) / 8.0f;
    switch (layer)
    {
        case 0:
            DrawIcon(v, kBeadRimSlot, x, y, Rgba(1, 1, 1, alpha), k);
            break;
        case 1:
            DrawIcon(v, kBeadSlot, x, y, Rgba(pRgb[0], pRgb[1], pRgb[2], alpha), k);
            break;
        default:
            DrawIcon(v, kBeadShineSlot, x, y, Rgba(1, 1, 1, alpha), k);
            break;
    }
}

void DrawBead(const View& v, f32 x, f32 y, f32 size, const f32* pRgb, f32 alpha)
{
    for (s32 layer = 0; layer < kBeadLayers; layer++)
    {
        DrawBeadLayer(v, layer, x, y, size, pRgb, alpha);
    }
}

void DrawGlow(const View& v, f32 x, f32 y, f32 size, f32 r, f32 g, f32 b)
{
    ReadyArt();
    port_AddMinimap(true);
    DrawIcon(v, kHaloSlot, x, y, Rgba(r, g, b, 1.0f), size / 16.0f * (v.mScale + 1));
    port_AddMinimap(false);
}
} // namespace PortMinimap
#endif
