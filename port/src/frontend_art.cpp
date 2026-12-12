#include "frontend_art.hpp"
#include "Frontend.hpp"
#include "gbh_graphics.hpp"
#include "menu.hpp"
#include "png.hpp"
#include "settings.hpp"
#include <math.h>
#include <string.h>
#include <vector>
#if defined(GTA2_PORT_SDL)
#include <SDL3/SDL.h>
#endif

#if defined(GTA2_PORT_SDL)
int port_SetFrameWidth(bool wide);
float port_PixelScale();
void port_DrawPicture(s32 slot, s32 width, s32 height, const u32* pRgba, const f32* pXyuv, const u32* pColours, s32 count, bool nearest);
void port_FreeMenuPictures();
bool port_HasPicture(s32 slot);
void port_SetDrawOffset(f32 dx);
void port_SetPointerOffset(float dx);
#endif

namespace PortFrontendArt
{
#if defined(GTA2_PORT_SDL)
namespace
{
// The pictures, sized for the Vita's 544 lines: photos in JPEG, the logos in PNG with their transparency.
const unsigned char kLogo[] = {
#embed "../resources/menu/Logo.png"
};
const unsigned char kDma[] = {
#embed "../resources/menu/Dma.png"
};
const unsigned char kRockstar[] = {
#embed "../resources/menu/Rockstar.png"
};
const unsigned char kRip[] = {
#embed "../resources/menu/Rip.png"
};
const unsigned char kPlay[] = {
#embed "../resources/menu/1_Play.jpg"
};
const unsigned char kOptions[] = {
#embed "../resources/menu/1_Options.jpg"
};
const unsigned char kQuit[] = {
#embed "../resources/menu/1_Quit.jpg"
};
const unsigned char kBonus1[] = {
#embed "../resources/menu/2_Bonus1.jpg"
};
const unsigned char kBonus2[] = {
#embed "../resources/menu/2_Bonus2.jpg"
};
const unsigned char kBonus3[] = {
#embed "../resources/menu/2_Bonus3.jpg"
};
const unsigned char kLeague[] = {
#embed "../resources/menu/2_League.jpg"
};
const unsigned char kLevel1[] = {
#embed "../resources/menu/2_Level1.jpg"
};
const unsigned char kLevel2[] = {
#embed "../resources/menu/2_Level2.jpg"
};
const unsigned char kLevel3[] = {
#embed "../resources/menu/2_Level3.jpg"
};
const unsigned char kName[] = {
#embed "../resources/menu/2_Name.jpg"
};
const unsigned char kRestart[] = {
#embed "../resources/menu/2_Restart.jpg"
};
const unsigned char kTables[] = {
#embed "../resources/menu/3_Tables.jpg"
};
const unsigned char kCredits1[] = {
#embed "../resources/menu/Credits1.jpg"
};
const unsigned char kCredits2[] = {
#embed "../resources/menu/Credits2.jpg"
};
const unsigned char kCompleteLeft[] = {
#embed "../resources/menu/GameCompleteLeft.jpg"
};
const unsigned char kCompleteRight[] = {
#embed "../resources/menu/GameCompleteRight.jpg"
};

// In the order they are decoded: what the first screen shows first.
enum Art
{
    kLogoArt,
    kDmaArt,
    kRockstarArt,
    kPlayArt,
    kOptionsArt,
    kQuitArt,
    kBonus1Art,
    kBonus2Art,
    kBonus3Art,
    kLeagueArt,
    kLevel1Art,
    kLevel2Art,
    kLevel3Art,
    kNameArt,
    kRestartArt,
    kTablesArt,
    kRipArt,
    kCredits1Art,
    kCredits2Art,
    kCompleteLeftArt,
    kCompleteRightArt,
    kNumArts,
    kNoArt = -1,
};

struct Source
{
    const unsigned char* mpData;
    size_t mSize;
    bool mJpeg;
};
#define ART(data, jpeg) {data, sizeof(data), jpeg}
const Source kSources[kNumArts] = {
    ART(kLogo, false),    ART(kDma, false),      ART(kRockstar, false), ART(kPlay, true),      ART(kOptions, true),
    ART(kQuit, true),     ART(kBonus1, true),    ART(kBonus2, true),    ART(kBonus3, true),    ART(kLeague, true),
    ART(kLevel1, true),   ART(kLevel2, true),    ART(kLevel3, true),    ART(kName, true),      ART(kRestart, true),
    ART(kTables, true),   ART(kRip, false),      ART(kCredits1, true),  ART(kCredits2, true),  ART(kCompleteLeft, true),
    ART(kCompleteRight, true),
};
#undef ART

// port_DrawPicture's slots for the main menu: after the 7 of the welcome screen, the prompts and the touch controls
// (gbh_api.cpp's kNumPictures), 24 of them.
const s32 kFirstSlot = 7;

s32 Slot(Art art)
{
    return kFirstSlot + art;
}

// A picture's pixels, decoded by the thread (Decoded set once they are there) and freed once uploaded; its size stays.
struct Picture
{
    std::vector<u32> mPixels; // bytes r, g, b, a
    s32 mWidth;
    s32 mHeight;
    SDL_AtomicInt mDecoded;
    // When its texture was uploaded, for it to fade in.
    Uint64 mShownAt;
};
Picture sPictures[kNumArts];
SDL_Thread* spThread;
SDL_AtomicInt sStop;

// A baseline or progressive JPEG's size, from its frame header.
bool JpegSize(const unsigned char* p, size_t size, s32* pWidth, s32* pHeight)
{
    size_t i = 2;
    while (i + 9 < size)
    {
        if (p[i] != 0xFF)
        {
            return false;
        }
        const u8 marker = p[i + 1];
        if (marker == 0xFF)
        {
            i++;
            continue;
        }
        const size_t length = (static_cast<size_t>(p[i + 2]) << 8) | p[i + 3];
        if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC)
        {
            *pHeight = (p[i + 5] << 8) | p[i + 6];
            *pWidth = (p[i + 7] << 8) | p[i + 8];
            return *pWidth > 0 && *pHeight > 0;
        }
        i += 2 + length;
    }
    return false;
}

bool Decode(Art art, Picture* pPicture)
{
    const Source& source = kSources[art];
    if (!source.mJpeg)
    {
        return PortPng::Decode(source.mpData, source.mSize, &pPicture->mPixels, &pPicture->mWidth, &pPicture->mHeight);
    }
    s32 width;
    s32 height;
    if (!JpegSize(source.mpData, source.mSize, &width, &height))
    {
        return false;
    }
    pPicture->mPixels.resize(static_cast<size_t>(width) * height);
    // SDL's stb_image: the JPEG's size in bytes in place of its pitch.
    if (!SDL_ConvertPixels(width, height, SDL_PIXELFORMAT_MJPG, source.mpData, static_cast<int>(source.mSize), SDL_PIXELFORMAT_RGBA32,
                           pPicture->mPixels.data(), width * 4))
    {
        pPicture->mPixels.clear();
        return false;
    }
    pPicture->mWidth = width;
    pPicture->mHeight = height;
    return true;
}

// Off the main thread, in Art's order: the menu shows at once, each picture fading in once it is there.
int SDLCALL DecodeAll(void*)
{
    for (s32 i = 0; i < kNumArts && !SDL_GetAtomicInt(&sStop); i++)
    {
        Decode(static_cast<Art>(i), &sPictures[i]);
        SDL_SetAtomicInt(&sPictures[i].mDecoded, 1);
    }
    return 0;
}

void StopThread()
{
    if (spThread)
    {
        SDL_SetAtomicInt(&sStop, 1);
        SDL_WaitThread(spThread, NULL);
        spThread = NULL;
        SDL_SetAtomicInt(&sStop, 0);
    }
}

// The picture's texture is there: uploaded once decoded, its pixels then freed; decoded again here if the renderer
// lost it. False while the thread has not got to it.
bool Ready(Art art)
{
    if (art == kNoArt)
    {
        return false;
    }
    Picture& picture = sPictures[art];
    if (port_HasPicture(Slot(art)))
    {
        return true;
    }
    if (!SDL_GetAtomicInt(&picture.mDecoded))
    {
        if (!spThread)
        {
            spThread = SDL_CreateThread(DecodeAll, "menu art", NULL);
            if (!spThread)
            {
                // No thread: decode them all now.
                DecodeAll(NULL);
            }
        }
        if (!SDL_GetAtomicInt(&picture.mDecoded))
        {
            return false;
        }
    }
    if (picture.mPixels.empty() && !Decode(art, &picture))
    {
        return false;
    }
    port_DrawPicture(Slot(art), picture.mWidth, picture.mHeight, picture.mPixels.data(), NULL, NULL, 0, false);
    std::vector<u32>().swap(picture.mPixels);
    picture.mShownAt = SDL_GetTicks();
    return port_HasPicture(Slot(art));
}

// A picture the thread decoded uploaded ahead of its screen, one a frame: its first showing does not wait on it.
void UploadNext()
{
    for (s32 i = 0; i < kNumArts; i++)
    {
        const Picture& picture = sPictures[i];
        if (SDL_GetAtomicInt(&sPictures[i].mDecoded) && !picture.mPixels.empty() && !port_HasPicture(Slot(static_cast<Art>(i))))
        {
            Ready(static_cast<Art>(i));
            return;
        }
    }
}

bool sActive;
f32 sWidth = 640;
f32 sOffset;
f32 sScale = 1;
Art sPhoto = kNoArt;
Art sLastPhoto = kNoArt;
Uint64 sPhotoAt;

const f32 kHeight = 480;
// A picture fades in this long once uploaded, a photo over the one before as the screen changes.
const f32 kFadeMs = 150;
// The photos' soft right edge.
const f32 kPhotoEdge = 14;
// The original's GTA2 logo's white ring, centred on the page (LevelComplete.tga: x 147 to 492, y 53 to 142), and its
// DMA and Rockstar logos: DMA's bottom left 21 from the left and on line 462, Rockstar's top right 20 from the right and
// on line 406.
const f32 kLogoCentreY = 98;
const f32 kDmaLeft = 21;
const f32 kDmaBottom = 462;
const f32 kRockstarRight = 20;
const f32 kRockstarTop = 406;
// The red and blue of the original's bars.
const u32 kRed = 189 | (8 << 8) | (24 << 16);
const u32 kBlue = 57 | (156 << 8) | (255 << 16);

// On the target's pixels: pictures at the Vita's 544 lines texel for pixel there, the bars' edges sharp.
f32 Snap(f32 v)
{
    return roundf(v * sScale) / sScale;
}

u32 Alpha(u32 rgb, f32 alpha)
{
    const f32 a = alpha < 0 ? 0 : (alpha > 1 ? 1 : alpha);
    return (rgb & 0xFFFFFFu) | (static_cast<u32>(a * 255.0f + 0.5f) << 24);
}

// A picture's texels to the frame's pixels: made for the Vita's 544 lines.
f32 PictureScale(Art)
{
    return kHeight / 544;
}

f32 ArtWidth(Art art)
{
    return sPictures[art].mWidth * PictureScale(art);
}

f32 ArtHeight(Art art)
{
    return sPictures[art].mHeight * PictureScale(art);
}

// Its fade in, from its upload: 0 to 1. Unclamped it grew past 1 with time, and a photo's fade over the one before,
// multiplied by it, ended in a frame or two: the old photo flashed between the two pages.
f32 Shown(Art art)
{
    return SDL_min((SDL_GetTicks() - sPictures[art].mShownAt) / kFadeMs, 1.0f);
}

struct Vertex
{
    f32 mX;
    f32 mY;
    f32 mU;
    f32 mV;
    u32 mColour;
};

// Triangles of a picture's slot, or untextured for kNoArt.
void Triangles(Art art, const Vertex* pVertices, s32 count)
{
    static std::vector<f32> sXyuv;
    static std::vector<u32> sColours;
    sXyuv.resize(static_cast<size_t>(count) * 4);
    sColours.resize(static_cast<size_t>(count));
    for (s32 i = 0; i < count; i++)
    {
        sXyuv[i * 4] = pVertices[i].mX;
        sXyuv[i * 4 + 1] = pVertices[i].mY;
        sXyuv[i * 4 + 2] = pVertices[i].mU;
        sXyuv[i * 4 + 3] = pVertices[i].mV;
        sColours[i] = pVertices[i].mColour;
    }
    port_DrawPicture(art == kNoArt ? -1 : Slot(art), 0, 0, NULL, sXyuv.data(), sColours.data(), count, false);
}

// A quad with its texture's part (u0, v0 to u1, v1) and a colour for its left and right sides.
void Quad(Art art, f32 left, f32 top, f32 right, f32 bottom, f32 u0, f32 v0, f32 u1, f32 v1, u32 leftColour, u32 rightColour)
{
    const Vertex v[6] = {{left, top, u0, v0, leftColour},       {right, top, u1, v0, rightColour},
                         {right, bottom, u1, v1, rightColour}, {left, top, u0, v0, leftColour},
                         {right, bottom, u1, v1, rightColour}, {left, bottom, u0, v1, leftColour}};
    Triangles(art, v, 6);
}

void Rect(f32 left, f32 top, f32 right, f32 bottom, u32 colour)
{
    Quad(kNoArt, left, top, right, bottom, 0, 0, 1, 1, colour, colour);
}

// A picture at its size, its top left there (on the target's pixels).
void Image(Art art, f32 left, f32 top, f32 alpha)
{
    if (!Ready(art))
    {
        return;
    }
    const f32 l = Snap(left);
    const f32 t = Snap(top);
    const u32 colour = Alpha(0xFFFFFF, alpha * Shown(art));
    Quad(art, l, t, l + ArtWidth(art), t + ArtHeight(art), 0, 0, 1, 1, colour, colour);
}

// A photo the frame's height at x, its side towards the middle fading out (right: its right side).
void Photo(Art art, f32 left, bool fadeRight, f32 alpha)
{
    if (!Ready(art))
    {
        return;
    }
    const f32 width = ArtWidth(art);
    const f32 l = Snap(left);
    const f32 r = l + width;
    const f32 edge = kPhotoEdge / width;
    const u32 solid = Alpha(0xFFFFFF, alpha * Shown(art));
    const u32 clear = solid & 0xFFFFFFu;
    if (fadeRight)
    {
        Quad(art, l, 0, r - kPhotoEdge, kHeight, 0, 0, 1 - edge, 1, solid, solid);
        Quad(art, r - kPhotoEdge, 0, r, kHeight, 1 - edge, 0, 1, 1, solid, clear);
    }
    else
    {
        Quad(art, l, 0, l + kPhotoEdge, kHeight, 0, 0, edge, 1, clear, solid);
        Quad(art, l + kPhotoEdge, 0, r, kHeight, edge, 0, 1, 1, solid, solid);
    }
}

// The screen's photo at the left edge, faded in over the one before when it changes.
void LeftPhoto(Art art)
{
    if (art == kNoArt)
    {
        sPhoto = kNoArt;
        return;
    }
    if (art != sPhoto)
    {
        sLastPhoto = sPhoto;
        sPhoto = art;
        sPhotoAt = SDL_GetTicks();
    }
    if (!Ready(art))
    {
        // It fades in from when it is there.
        sPhotoAt = SDL_GetTicks();
    }
    const f32 fade = (SDL_GetTicks() - sPhotoAt) / kFadeMs;
    if (fade < 1 && sLastPhoto != kNoArt && port_HasPicture(Slot(sLastPhoto)))
    {
        Photo(sLastPhoto, 0, true, 1);
    }
    Photo(art, 0, true, fade);
}

// A photo at each side, their sides towards the middle fading out.
void SidePhotos(Art left, Art right)
{
    sPhoto = kNoArt;
    Photo(left, 0, true, 1);
    if (Ready(right))
    {
        Photo(right, sWidth - ArtWidth(right), false, 1);
    }
}

// The original's bar: rounded at the left, to the frame's right edge; its edges on the target's pixels, the rounded
// end's smoothed over one of them.
void Bar(f32 left, f32 top, f32 bottom, u32 rgb)
{
    const f32 t = Snap(top);
    const f32 b = Snap(bottom);
    const f32 radius = (b - t) / 2;
    const f32 centreX = Snap(left) + radius;
    const f32 centreY = t + radius;
    const f32 feather = 0.5f / sScale;
    const u32 solid = Alpha(rgb, 1);
    const u32 clear = Alpha(rgb, 0);
    Rect(centreX, t, sWidth, b, solid);
    const s32 kSteps = 24;
    Vertex v[kSteps * 9];
    s32 n = 0;
    for (s32 i = 0; i < kSteps; i++)
    {
        const f32 a0 = 3.14159265f * (0.5f + static_cast<f32>(i) / kSteps);
        const f32 a1 = 3.14159265f * (0.5f + static_cast<f32>(i + 1) / kSteps);
        const f32 c0 = cosf(a0), s0 = -sinf(a0), c1 = cosf(a1), s1 = -sinf(a1);
        // Inside, then the smoothed ring, kept between the bar's top and bottom.
        const f32 in = radius - feather;
        const f32 out = radius + feather;
        const Vertex i0 = {centreX + c0 * in, centreY + s0 * in, 0, 0, solid};
        const Vertex i1 = {centreX + c1 * in, centreY + s1 * in, 0, 0, solid};
        const Vertex o0 = {centreX + c0 * out, fminf(fmaxf(centreY + s0 * out, t), b), 0, 0, clear};
        const Vertex o1 = {centreX + c1 * out, fminf(fmaxf(centreY + s1 * out, t), b), 0, 0, clear};
        const Vertex centre = {centreX, centreY, 0, 0, solid};
        v[n++] = centre;
        v[n++] = i0;
        v[n++] = i1;
        v[n++] = i0;
        v[n++] = o0;
        v[n++] = o1;
        v[n++] = i0;
        v[n++] = o1;
        v[n++] = i1;
    }
    Triangles(kNoArt, v, n);
}

// The GTA2 logo (or the R.I.P. badge), its ring centred on the page as the original's.
void Logo(Art art)
{
    if (!Ready(art))
    {
        return;
    }
    // The badge's ring is inside its glow: 392 of its 400 texels across, from 5, and 100 of its 108 down, from 3.
    const f32 scale = PictureScale(art);
    const f32 ringCentreX = art == kRipArt ? 201.0f * scale : ArtWidth(art) / 2;
    const f32 ringCentreY = art == kRipArt ? 53.5f * scale : ArtHeight(art) / 2;
    Image(art, sWidth / 2 - ringCentreX, kLogoCentreY - ringCentreY, 1);
}

void CornerLogos()
{
    Image(kDmaArt, kDmaLeft, kDmaBottom - (Ready(kDmaArt) ? ArtHeight(kDmaArt) : 0), 1);
    Image(kRockstarArt, sWidth - kRockstarRight - (Ready(kRockstarArt) ? ArtWidth(kRockstarArt) : 0), kRockstarTop, 1);
}

// The frontend's left photo for the screen (Frontend::GetTgaIdxsForMenuScreen's left pictures).
Art PhotoFor(s32 screen)
{
    static const Art kPhotos[] = {kOptionsArt, kPlayArt,   kQuitArt,  kBonus1Art, kBonus2Art,  kBonus3Art,
                                  kLeagueArt,  kLevel1Art, kLevel2Art, kLevel3Art, kNameArt, kRestartArt};
    return screen >= 0 && screen < static_cast<s32>(sizeof(kPhotos) / sizeof(kPhotos[0])) ? kPhotos[screen] : kNoArt;
}

void SetWide(bool wide)
{
    if (wide == sActive)
    {
        return;
    }
    sActive = wide;
    if (!wide)
    {
        port_SetFrameWidth(false);
        port_SetPointerOffset(0);
        port_SetDrawOffset(0);
        sOffset = 0;
        sWidth = 640;
    }
}
} // namespace

bool DrawBackground(Frontend* pFrontend)
{
    if (!PortSettings::NewMainMenu())
    {
        SetWide(false);
        return false;
    }
    SetWide(true);
    sWidth = static_cast<f32>(port_SetFrameWidth(true));
    sOffset = floorf((sWidth - 640) / 2);
    sScale = port_PixelScale();
    port_SetPointerOffset(sOffset);
    pgbh_SetWindow(0, 0, sWidth, kHeight);
    // Frontend::Render clears 640 x 480 only: the rest kept the pages before.
    Rect(0, 0, sWidth, kHeight, Alpha(0, 1));
    UploadNext();

    const s32 screen = pFrontend->mMenuScreen;
    // The port's settings pages that need the logo's room (menu.cpp).
    const bool logo = !(pFrontend->mCurrentPageIdx == MENUPAGE_12 && PortMenu::CoversLogo());
    switch (screen)
    {
        case Options_0:
        case Play_1:
        case Quit_2:
            LeftPhoto(PhotoFor(screen));
            break;
        case HiScoresDisplay_12:
            LeftPhoto(kTablesArt);
            // From just right of the photo, as the original's from just right of its.
            Bar(Ready(kTablesArt) ? ArtWidth(kTablesArt) + 19 : 297, 14, 34, kRed);
            break;
        case GameOver_13:
        case BlueBar_14:
            // The thick bars, their titles on them, keep to the page's left.
            sPhoto = kNoArt;
            Bar(sOffset + 10, 9, 43, kBlue);
            break;
        case RedBar_16:
            sPhoto = kNoArt;
            Bar(sOffset + 15, 9, 44, kRed);
            break;
        case Loading_15:
            // GAME COMPLETE's collage at each side, its title and MAIN MENU between on black.
            SidePhotos(kCompleteLeftArt, kCompleteRightArt);
            break;
        case Credits_17:
            // As the original's: a back at each side; the logo over the lines, in DrawCreditsTop.
            SidePhotos(kCredits2Art, kCredits1Art);
            CornerLogos();
            return true;
        default:
            // The PLAY page's screens: the photo with the thin bar across it.
            LeftPhoto(PhotoFor(screen));
            Bar(17, 14, 34, kRed);
            break;
    }
    if (logo)
    {
        Logo(screen == GameOver_13 ? kRipArt : kLogoArt);
    }
    CornerLogos();
    return true;
}

void BeginPage()
{
    port_SetDrawOffset(sOffset);
}

void EndPage()
{
    port_SetDrawOffset(0);
}

bool DrawCreditsTop()
{
    if (!sActive)
    {
        return false;
    }
    port_SetDrawOffset(0);
    // Black between the backs down to the original's mask's 144 lines, the lines fading out above them.
    const f32 left = Ready(kCredits2Art) ? ArtWidth(kCredits2Art) : 120;
    const f32 right = sWidth - (Ready(kCredits1Art) ? ArtWidth(kCredits1Art) : 120);
    const u32 black = Alpha(0, 1);
    Rect(left, 0, right, 144, black);
    const Vertex fade[6] = {{left, 144, 0, 0, black},       {right, 144, 0, 0, black},  {right, 164, 0, 0, Alpha(0, 0)},
                            {left, 144, 0, 0, black},       {right, 164, 0, 0, Alpha(0, 0)}, {left, 164, 0, 0, Alpha(0, 0)}};
    Triangles(kNoArt, fade, 6);
    Logo(kLogoArt);
    port_SetDrawOffset(sOffset);
    return true;
}

bool Active()
{
    return sActive;
}

void Shutdown()
{
    StopThread();
    for (Picture& picture : sPictures)
    {
        std::vector<u32>().swap(picture.mPixels);
        picture.mWidth = 0;
        picture.mHeight = 0;
        SDL_SetAtomicInt(&picture.mDecoded, 0);
    }
    port_FreeMenuPictures();
    sPhoto = kNoArt;
    sLastPhoto = kNoArt;
    SetWide(false);
}
#else
bool DrawBackground(Frontend*)
{
    return false;
}

void BeginPage()
{
}

void EndPage()
{
}

bool DrawCreditsTop()
{
    return false;
}

bool Active()
{
    return false;
}

void Shutdown()
{
}
#endif
} // namespace PortFrontendArt

