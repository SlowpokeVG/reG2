#include "pause_modern.hpp"
#if defined(GTA2_PORT_SDL)
#include "minimap.hpp"
#include "minimap_internal.hpp"
#include "settings.hpp"
#include "Camera.hpp"
#include "Draw.hpp"
#include "Frontend.hpp"
#include "Game.hpp"
#include "GameSession.hpp"
#include "Gang.hpp"
#include "Globals.hpp"
#include "Ped.hpp"
#include "Player.hpp"
#include "PlayerCrimeStats.hpp"
#include "ScriptManager.hpp"
#include "TextTable.hpp"
#include "debug.hpp"
#include "map_0x370.hpp"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

bool port_TakeMouse(float* pX, float* pY, int* pLeft, int* pRight, int* pWheel);
#endif

namespace PortPauseModern
{
#if defined(GTA2_PORT_SDL)
namespace
{
using PortMinimap::DrawRect;
using PortMinimap::Rgba;

// The screen as a frame 480 units high inside the safe area: sScale pixels a unit from (sLeft, sTop), sWidth units
// wide (847 on a 16:9 screen, 640 on a 4:3 one).
f32 sScale;
f32 sLeft;
f32 sTop;
f32 sWidth;

f32 X(f32 u)
{
    return sLeft + u * sScale;
}

f32 Y(f32 u)
{
    return sTop + u * sScale;
}

// A rectangle in units, rgba as Rgba packs it.
void Box(f32 l, f32 t, f32 r, f32 b, u32 rgba)
{
    DrawRect(X(l), Y(t), X(r), Y(b), rgba);
}

// Its outline, w units thick.
void Outline(f32 l, f32 t, f32 r, f32 b, f32 w, u32 rgba)
{
    Box(l, t, r, t + w, rgba);
    Box(l, b - w, r, b, rgba);
    Box(l, t + w, l + w, b - w, rgba);
    Box(r - w, t + w, r, b - w, rgba);
}

// Text already in the player's language, at a size (1 the font's own in the frame), the menu's font unless another; its
// width in units. Needs the frontend's style.
f32 Text(const wchar_t* pText, f32 x, f32 y, f32 size, s16 font = 0, u16 remap = 0, bool dim = false, bool draw = true)
{
    return PortMenu::PlainText(pText, X(x), Y(y), sScale * size, font, remap, dim, draw) / sScale;
}

f32 TextWidth(const wchar_t* pText, f32 size, s16 font = 0)
{
    return Text(pText, 0, 0, size, font, 0, false, false);
}

void TextRight(const wchar_t* pText, f32 right, f32 y, f32 size, s16 font = 0, u16 remap = 0, bool dim = false)
{
    Text(pText, right - TextWidth(pText, size, font), y, size, font, remap, dim);
}

// No larger than fits in width.
f32 Fit(const wchar_t* pText, f32 size, f32 width, s16 font = 0)
{
    const f32 w = TextWidth(pText, size, font);
    return w > width && w > 0 ? size * width / w : size;
}

const wchar_t* Tr(const wchar_t* pEnglish)
{
    return PortSettings::Translate(pEnglish);
}

// The frame's parts, in units.
const f32 kMargin = 18;
const f32 kHeaderTop = 12;
const f32 kRuleTop = 50;
const f32 kColumnRight = 212;
const f32 kColumnTop = 62;
const f32 kPanelLeft = 224;
const f32 kPanelTop = 60;
const f32 kPanelBottom = 438;
const f32 kTabsHeight = 24;
const f32 kContentTop = kPanelTop + kTabsHeight + 10;
const f32 kHintsTop = 448;
// The column's lines: a name, the details under it, a gap above a line set apart.
const f32 kNameStep = 22;
const f32 kDetailStep = 11;
const f32 kGapStep = 8;
const f32 kNameSize = 1.1f;
// The district's name in the font_remaps palette's yellow.
const u16 kZoneRemap = 12;
const f32 kDetailSize = 0.9f;

f32 PanelRight()
{
    return sWidth - kMargin;
}

f32 PanelCentre()
{
    return (kPanelLeft + PanelRight()) / 2;
}

u32 Red(f32 alpha = 1.0f)
{
    return Rgba(0.74f, 0.03f, 0.09f, alpha);
}

struct Column
{
    s32 mCount;
    PortMenu::ColumnLine mLines[PortMenu::kMaxColumnLines];
    f32 mTop[PortMenu::kMaxColumnLines];
    f32 mBottom[PortMenu::kMaxColumnLines];
};

void LayColumn(Column* pColumn)
{
    pColumn->mCount = PortMenu::ColumnLines(pColumn->mLines);
    f32 y = kColumnTop;
    for (s32 i = 0; i < pColumn->mCount; i++)
    {
        const PortMenu::ColumnLine& line = pColumn->mLines[i];
        y += line.mGap ? kGapStep : 0;
        pColumn->mTop[i] = y;
        y += kNameStep;
        for (const wchar_t* pDetail : line.mDetails)
        {
            y += pDetail[0] ? kDetailStep : 0;
        }
        y += line.mDetails[0][0] ? 4 : 0;
        pColumn->mBottom[i] = y;
    }
}

// The line chosen marked: a light bar with a red edge, brighter while the column has the keys.
void DrawColumnMarks(const Column& column)
{
    const s32 chosen = PortMenu::ColumnChosen();
    if (chosen >= 0 && chosen < column.mCount)
    {
        const bool focused = PortMenu::ColumnFocused();
        Box(kMargin, column.mTop[chosen], kColumnRight, column.mBottom[chosen], Rgba(1, 1, 1, focused ? 0.12f : 0.06f));
        Box(kMargin, column.mTop[chosen], kMargin + 3, column.mBottom[chosen], Red());
    }
}

void DrawColumnTexts(const Column& column)
{
    const s32 chosen = PortMenu::ColumnChosen();
    const bool focused = PortMenu::ColumnFocused();
    const f32 left = kMargin + 10, width = kColumnRight - left - 4;
    for (s32 i = 0; i < column.mCount; i++)
    {
        const PortMenu::ColumnLine& line = column.mLines[i];
        const bool on = i == chosen;
        Text(line.mName, left, column.mTop[i] + 4, Fit(line.mName, kNameSize, width), 0, on && focused ? PortMenu::kRedRemap : 0,
             line.mDim);
        f32 y = column.mTop[i] + kNameStep - 2;
        for (const wchar_t* pDetail : line.mDetails)
        {
            if (pDetail[0])
            {
                Text(pDetail, left, y, Fit(pDetail, kDetailSize, width, PortSettings::TitleFont()), PortSettings::TitleFont(), 0, !on);
                y += kDetailStep;
            }
        }
    }
}

// The panel's top row: the tabs of SETTINGS and CHEATS, else the page's name.
struct Tabs
{
    s32 mCount;
    s32 mOpen;
    const wchar_t* mNames[PortMenu::kMaxTabs];
    f32 mLeft[PortMenu::kMaxTabs];
    f32 mRight[PortMenu::kMaxTabs];
    f32 mSize;
};

const f32 kTabGap = 18;

// Needs the frontend's style.
void LayTabs(Tabs* pTabs)
{
    pTabs->mCount = PortMenu::PanelTabs(pTabs->mNames, &pTabs->mOpen);
    f32 total = 0;
    for (s32 i = 0; i < pTabs->mCount; i++)
    {
        total += TextWidth(pTabs->mNames[i], 1.0f) + (i ? kTabGap : 0);
    }
    const f32 room = PanelRight() - kPanelLeft - 24;
    pTabs->mSize = total > room ? room / total : 1.0f;
    f32 x = kPanelLeft + 12;
    for (s32 i = 0; i < pTabs->mCount; i++)
    {
        pTabs->mLeft[i] = x;
        x += TextWidth(pTabs->mNames[i], pTabs->mSize);
        pTabs->mRight[i] = x;
        x += kTabGap * pTabs->mSize;
    }
}

const wchar_t* PanelTitle(PortMenu::Panel panel)
{
    switch (panel)
    {
        case PortMenu::kMapPanel:
            return Tr(L"MAP");
        case PortMenu::kProgressPanel:
            return Tr(L"PROGRESS");
        case PortMenu::kMessagesPanel:
            return Tr(L"MESSAGES");
        default:
            return PortMenu::Title();
    }
}

// The panel has the keys: a page of its own is open.
bool PanelFocused()
{
    return !PortMenu::ColumnFocused();
}

void DrawTabs(const Tabs& tabs, PortMenu::Panel panel)
{
    const f32 y = kPanelTop + 6;
    if (!tabs.mCount)
    {
        Text(PanelTitle(panel), kPanelLeft + 12, y, 1.0f, 0, PanelFocused() ? PortMenu::kRedRemap : 0);
        return;
    }
    for (s32 i = 0; i < tabs.mCount; i++)
    {
        const bool open = i == tabs.mOpen;
        Text(tabs.mNames[i], tabs.mLeft[i], y, tabs.mSize, 0, open && PanelFocused() ? PortMenu::kRedRemap : 0, !open);
    }
}

void DrawTabMarks(const Tabs& tabs)
{
    if (tabs.mCount && tabs.mOpen >= 0 && tabs.mOpen < tabs.mCount)
    {
        Box(tabs.mLeft[tabs.mOpen], kPanelTop + kTabsHeight - 3, tabs.mRight[tabs.mOpen], kPanelTop + kTabsHeight - 1, Red());
    }
    Box(kPanelLeft + 1, kPanelTop + kTabsHeight, PanelRight() - 1, kPanelTop + kTabsHeight + 1, Rgba(1, 1, 1, 0.18f));
}

// PAUSED, the game's word, and the district beside it; the player's place on the right, on foot or in a car.
void DrawHeader()
{
    const s16 heading = gFrontendHeadingFont;
    wchar_t paused[64] = L"PAUSED";
    const wchar_t* pPause = gText_0x14 ? gText_0x14->Find("pause") : NULL;
    if (pPause)
    {
        wcsncpy(paused, pPause, GTA2_COUNTOF(paused) - 1);
        gText_0x14->StrToUpper(paused);
    }
    const f32 width = Text(paused, kMargin, kHeaderTop, 1.0f, heading);
    const Player* pPlayer = gGame_0x40->mLocalPlayer;
    const Ped* pPed = pPlayer ? pPlayer->GetActivePed() : NULL;
    if (!pPed)
    {
        return;
    }
    u8 x, y, z;
    gGame_0x40->mLocalPlayer->GetPosU8(x, y, z);
    // As the HUD names it: the local zone's name, else the district's (a zone's name is in the text only if 3 letters).
    const wchar_t* pZoneName = NULL;
    for (u8 type : {static_cast<u8>(Local_Navigation_15), static_cast<u8>(Navigation_1)})
    {
        gmp_map_zone* pZone = gMap_0x370 && !pZoneName ? gMap_0x370->GetZoneAtPosOfType(x, y, type) : NULL;
        pZoneName = pZone ? pZone->get_zone_str() : pZoneName;
    }
    if (pZoneName)
    {
        wchar_t zone[64];
        wcsncpy(zone, pZoneName, GTA2_COUNTOF(zone) - 1);
        zone[GTA2_COUNTOF(zone) - 1] = 0;
        gText_0x14->StrToUpper(zone);
        const f32 left = kMargin + width + 16;
        Text(zone, left, kHeaderTop + 12, Fit(zone, 1.1f, sWidth * 0.62f - left), 0, kZoneRemap);
    }
    wchar_t place[48];
    swprintf(place, L"X %.1f  Y %.1f  Z %.1f", pPed->get_cam_x().ToFloat(), pPed->get_cam_y().ToFloat(),
             pPed->get_cam_z().ToFloat());
    TextRight(place, sWidth - kMargin, kHeaderTop + 4, 1.0f);
    TextRight(Tr(pPed->mCar ? L"IN A CAR" : L"ON FOOT"), sWidth - kMargin, kHeaderTop + 21, kDetailSize, PortSettings::TitleFont(),
              0, true);
}

// THE MAP: the city above its key, the zoom buttons in its corner.
struct Key
{
    s32 mCount;
    s32 mRows;
    f32 mSize;
    f32 mX[32];
    s32 mRow[32];
};

const f32 kKeyRowStep = 15;
const f32 kKeyIcon = 16;

f32 KeyTop(const Key& key)
{
    return kPanelBottom - 6 - key.mRows * kKeyRowStep;
}

// Rows from the left, as many as the names need, smaller if they would take more than three. Needs the frontend's style.
void LayKey(Key* pKey)
{
    pKey->mCount = 0;
    while (pKey->mCount < 32 && PortMinimap::LegendName(pKey->mCount))
    {
        pKey->mCount++;
    }
    const f32 left = kPanelLeft + 10, right = PanelRight() - 10;
    for (f32 size = 0.85f;; size *= 0.88f)
    {
        pKey->mSize = size;
        pKey->mRows = pKey->mCount ? 1 : 0;
        f32 x = left;
        for (s32 i = 0; i < pKey->mCount; i++)
        {
            const f32 w = kKeyIcon + 3 + TextWidth(Tr(PortMinimap::LegendName(i)), size, PortSettings::TitleFont());
            if (x + w > right && x > left)
            {
                x = left;
                pKey->mRows++;
            }
            pKey->mX[i] = x;
            pKey->mRow[i] = pKey->mRows - 1;
            x += w + 12 * size;
        }
        if (pKey->mRows <= 3 || size < 0.6f)
        {
            return;
        }
    }
}

f32 MapBottom(const Key& key)
{
    return KeyTop(key) - 5;
}

void DrawMap(const Key& key, bool keys, f32 mouseX, f32 mouseY, s32 leftClicks, s32 wheel)
{
    const f32 left = kPanelLeft + 1, right = PanelRight() - 1, top = kPanelTop + kTabsHeight + 1;
    const f32 buttons[4] = {X(right - 6 - 66), Y(top + 6), X(right - 6), Y(top + 28)};
    PortMinimap::FeedCityInput(keys, mouseX, mouseY, leftClicks, wheel);
    PortMinimap::DrawCityBase(X(left), Y(top), X(right), Y(MapBottom(key)), sScale * 1.25f, buttons);
    PortMinimap::DrawCityMarkers();
    Box(left, MapBottom(key), right, MapBottom(key) + 1, Rgba(1, 1, 1, 0.18f));
    for (s32 i = 0; i < key.mCount; i++)
    {
        PortMinimap::DrawLegendIcon(i, X(key.mX[i] + kKeyIcon / 2), Y(KeyTop(key) + key.mRow[i] * kKeyRowStep + 6), sScale * key.mSize);
    }
}

void DrawKeyTexts(const Key& key)
{
    for (s32 i = 0; i < key.mCount; i++)
    {
        Text(Tr(PortMinimap::LegendName(i)), key.mX[i] + kKeyIcon + 3, KeyTop(key) + key.mRow[i] * kKeyRowStep + 1, key.mSize,
             PortSettings::TitleFont());
    }
}

// PROGRESS: how far the city's game is, the gangs' respect and jobs, and the crimes so far. Drawn twice: the bars and
// icons in the game's style (texts false), then the texts in the frontend's.
const f32 kBarHeight = 5;

void Bar(f32 left, f32 top, f32 right, f32 fraction)
{
    fraction = fraction < 0 ? 0 : (fraction > 1 ? 1 : fraction);
    Box(left, top, right, top + kBarHeight, Rgba(1, 1, 1, 0.14f));
    if (fraction > 0)
    {
        Box(left, top, left + (right - left) * fraction, top + kBarHeight, fraction >= 1 ? Rgba(0.3f, 0.8f, 0.35f, 1) : Red());
    }
}

// Respect from -100 to 100, from the bar's middle: green to the right, red to the left.
void RespectBar(f32 left, f32 top, f32 right, s32 respect)
{
    const f32 middle = (left + right) / 2, half = (right - left) / 2;
    const f32 f = (respect < -100 ? -100 : (respect > 100 ? 100 : respect)) / 100.0f;
    Box(left, top, right, top + kBarHeight, Rgba(1, 1, 1, 0.14f));
    if (f > 0)
    {
        Box(middle, top, middle + half * f, top + kBarHeight, Rgba(0.3f, 0.8f, 0.35f, 1));
    }
    else if (f < 0)
    {
        Box(middle + half * f, top, middle, top + kBarHeight, Rgba(0.85f, 0.15f, 0.12f, 1));
    }
    Box(middle - 0.5f, top - 2, middle + 0.5f, top + kBarHeight + 2, Rgba(1, 1, 1, 0.6f));
}

// Money with its thousands apart: by commas where the font has them, else by spaces.
void Money(s32 value, bool commas, wchar_t* pOut, size_t size)
{
    wchar_t digits[16];
    swprintf(digits, L"%d", value < 0 ? -value : value);
    const s32 n = static_cast<s32>(wcslen(digits));
    size_t o = 0;
    pOut[o++] = value < 0 ? L'-' : L'$';
    if (value < 0)
    {
        pOut[o++] = L'$';
    }
    for (s32 i = 0; i < n && o + 2 < size; i++)
    {
        if (i && (n - i) % 3 == 0)
        {
            pOut[o++] = commas ? L',' : L' ';
        }
        pOut[o++] = digits[i];
    }
    pOut[o] = 0;
}

bool HasGlyph(s16 font, wchar_t c)
{
    return GetCharWidthFromFontType(static_cast<u16>(font), c) >= 3;
}

s32 Passed(const s32* pFlag)
{
    return pFlag ? *pFlag : 0;
}

void DrawProgress(bool texts)
{
    Player* pPlayer = gGame_0x40->mLocalPlayer;
    if (!pPlayer || !gScriptManager)
    {
        return;
    }
    const f32 left = kPanelLeft + 16, right = PanelRight() - 16, middle = (left + right) / 2;
    const f32 aRight = middle - 14, bLeft = middle + 14;
    const f32 top = kContentTop;
    const ScriptManager& s = *gScriptManager;
    const s16 small = PortSettings::TitleFont();
    wchar_t text[96];

    // The city's goals, a bar each: the money to finish it, the jobs, the kill frenzies and the tokens.
    f32 y = top;
    const auto row = [&](const wchar_t* pName, const wchar_t* pValue, f32 fraction, bool bar) {
        if (texts)
        {
            Text(Tr(pName), left, y, 1.0f);
            TextRight(pValue, aRight, y, 1.0f);
        }
        else if (bar)
        {
            Bar(left, y + 17, aRight, fraction);
        }
        y += bar ? 36 : 24;
    };
    const s32 money = pPlayer->GetScore();
    wchar_t have[24], need[24];
    const bool commas = HasGlyph(gFrontendScoreFont, L',');
    Money(money, commas, have, GTA2_COUNTOF(have));
    if (s.mFinishScore > 0)
    {
        Money(s.mFinishScore, commas, need, GTA2_COUNTOF(need));
        swprintf(text, L"%ls / %ls", have, need);
        row(L"MONEY", text, static_cast<f32>(money) / s.mFinishScore, true);
    }
    else
    {
        row(L"MONEY", have, 0, false);
    }
    if (s.mTotalMissions > 0)
    {
        swprintf(text, L"%d / %d", Passed(s.mPassedFlag), s.mTotalMissions);
        row(L"JOBS", text, static_cast<f32>(Passed(s.mPassedFlag)) / s.mTotalMissions, true);
    }
    if (s.mTotalSecrets > 0)
    {
        swprintf(text, L"%d / %u", Passed(s.mSecretsPassed), s.mTotalSecrets);
        row(L"KILL FRENZIES", text, static_cast<f32>(Passed(s.mSecretsPassed)) / s.mTotalSecrets, true);
    }
    const s32 tokens = gGameSession.get_secret_tokens_collected();
    swprintf(text, L"%d / %d", tokens, 50);
    row(L"GTA2 TOKENS", text, tokens / 50.0f, true);

    // Lives, the multiplier and the wanted level, side by side.
    y += 4;
    const Ped* pPed = pPlayer->GetActivePed();
    const s32 values[3] = {pPlayer->get_lives(), pPlayer->get_multiplier(), pPed ? pPed->get_wanted_star_count() : 0};
    const wchar_t* const kNames[3] = {L"LIVES", L"MULTIPLIER", L"WANTED"};
    const f32 tile = (aRight - left) / 3;
    for (s32 i = 0; i < 3; i++)
    {
        const f32 x = left + i * tile;
        if (texts)
        {
            Text(Tr(kNames[i]), x, y, kDetailSize, small, 0, true);
            swprintf(text, i == 1 ? L"X%d" : L"%d", values[i]);
            Text(text, x, y + 12, 1.5f);
        }
        else
        {
            Box(x, y - 4, x + 1, y + 34, Rgba(1, 1, 1, 0.18f));
        }
    }
    const f32 aBottom = y + 40;

    // The gangs: icon, name, their jobs done, the respect for the player.
    y = top;
    if (texts)
    {
        Text(Tr(L"GANGS"), bLeft, y, kDetailSize, small, 0, true);
    }
    y += 16;
    const s32 totals[3] = {s.mGang1MissionsTotal, s.mGang2MissionsTotal, s.mGang3MissionsTotal};
    const s32* const passed[3] = {s.m1PassedFlag, s.m2PassedFlag, s.m3PassedFlag};
    Gang* pGang = gGangPool_CA8 ? gGangPool_CA8->FirstGang() : NULL;
    for (s32 g = 0; g < 3 && pGang; g++, pGang = gGangPool_CA8->NextGang())
    {
        const s32 respect = pGang->GetRespectForPlayer(pPlayer->mPlayerIdx);
        const f32 nameLeft = bLeft + 22;
        if (texts)
        {
            // Their jobs on the right, the name in what that leaves.
            f32 jobsLeft = right;
            if (totals[g] > 0)
            {
                swprintf(text, L"%ls %d / %d", Tr(L"JOBS"), Passed(passed[g]), totals[g]);
                jobsLeft -= TextWidth(text, 0.85f);
                Text(text, jobsLeft, y + 1, 0.85f, 0, 0, true);
            }
            const wchar_t* pName = pGang->GetArrowColourText();
            if (pName)
            {
                wcsncpy(text, pName, GTA2_COUNTOF(text) - 1);
                text[GTA2_COUNTOF(text) - 1] = 0;
                gText_0x14->StrToUpper(text);
                Text(text, nameLeft, y, Fit(text, 1.0f, jobsLeft - 8 - nameLeft));
            }
            swprintf(text, respect > 0 ? L"+%d" : L"%d", respect);
            TextRight(text, right, y + 17, 0.85f);
        }
        else
        {
            PortMinimap::DrawGangIcon(PortMinimap::IconView(sScale), pGang->mArrowColour, X(bLeft + 8), Y(y + 9), 16.0f);
            RespectBar(nameLeft, y + 20, right - 40, respect);
        }
        y += 44;
    }

    // The crimes, as the city's end shows them, in the game's words (the French without the police killed).
    y = (aBottom > y ? aBottom : y) + 8;
    if (!texts)
    {
        Box(left, y, right, y + 1, Rgba(1, 1, 1, 0.18f));
        return;
    }
    y += 6;
    Text(Tr(L"STATISTICS"), left, y, kDetailSize, small, 0, true);
    y += 16;
    const PlayerCrimeStats& crimes = pPlayer->mCrimeStats;
    struct Line
    {
        const char* mKey;
        s32 mValue;
        bool mMoney;
    };
    const Line kLines[] = {{"carjack", static_cast<s32>(crimes.mCrimeCountList[crime_stats_type::vehicles_hijacked_5]), false},
                           {"car_cst", crimes.mCarDamageCost, true},
                           {"run_ovr", static_cast<s32>(crimes.mCrimeCountList[crime_stats_type::civilians_run_down_6]), false},
                           {"murder", static_cast<s32>(crimes.mCrimeCountList[crime_stats_type::civilians_murdered_7]), false},
                           {"cop_kl", static_cast<s32>(crimes.mCrimeCountList[crime_stats_type::lawmen_killed_8]), false},
                           {"gng_kl", static_cast<s32>(crimes.mCrimeCountList[crime_stats_type::gang_members_killed_9]), false}};
    s32 n = 0;
    for (const Line& line : kLines)
    {
        const wchar_t* pName = gText_0x14->Find(line.mKey);
        if (!pName || (bIsFrench && !strcmp(line.mKey, "cop_kl")))
        {
            continue;
        }
        wcsncpy(text, pName, GTA2_COUNTOF(text) - 1);
        text[GTA2_COUNTOF(text) - 1] = 0;
        gText_0x14->StrToUpper(text);
        const f32 x = n % 2 ? bLeft : left, r = n % 2 ? right : aRight, rowY = y + (n / 2) * 19;
        wchar_t value[24];
        if (line.mMoney)
        {
            Money(line.mValue, commas, value, GTA2_COUNTOF(value));
        }
        else
        {
            swprintf(value, L"%d", line.mValue);
        }
        const f32 valueWidth = TextWidth(value, 0.95f);
        Text(text, x, rowY, Fit(text, 0.95f, r - x - valueWidth - 10));
        TextRight(value, r, rowY, 0.95f);
        n++;
    }
}

// The mouse, taken once a frame (port_TakeMouse): the column's lines, the tabs, the list's page; the map takes its own
// with the frame's (DrawMap). True when it closed the menu.
bool Mouse(const Hooks& hooks, const Column& column, const Tabs& tabs, f32 listScale, f32 frameX, f32 frameY, bool moved,
           s32 leftClicks, s32 rightClicks, s32 wheel)
{
    const f32 x = (frameX - sLeft) / sScale, y = (frameY - sTop) / sScale;
    const bool list = PortMenu::ShownPanel() == PortMenu::kListPanel;
    const bool listOpen = list && PanelFocused();
    s32 line = -1;
    for (s32 i = 0; i < column.mCount && x >= kMargin && x < kColumnRight + 6; i++)
    {
        line = y >= column.mTop[i] && y < column.mBottom[i] ? i : line;
    }
    if (rightClicks && !listOpen)
    {
        return PortMenu::OnMap() ? hooks.mLeaveMap() : hooks.mApply(PortMenu::HandleInput(PortMenu::kCancel));
    }
    if (line >= 0)
    {
        if (moved)
        {
            PortMenu::PointColumn(line, false);
        }
        return leftClicks ? hooks.mApply(PortMenu::PointColumn(line, true)) : false;
    }
    for (s32 i = 0; i < tabs.mCount && leftClicks && y >= kPanelTop && y < kPanelTop + kTabsHeight; i++)
    {
        if (x >= tabs.mLeft[i] - kTabGap / 2 && x < tabs.mRight[i] + kTabGap / 2)
        {
            // A tab of a page not open yet: that tab, then the page.
            const PortMenu::Result result = PortMenu::ChangePanelTab(i, 0);
            return hooks.mApply(PortMenu::ColumnFocused() ? PortMenu::PointColumn(PortMenu::ColumnChosen(), true) : result);
        }
    }
    if (listOpen)
    {
        return hooks.mApply(PortMenu::PanelMouse(frameX, frameY, moved, leftClicks, rightClicks, wheel, listScale, X(PanelCentre()),
                                                 Y(kContentTop), Y(kPanelBottom - 4)));
    }
    const bool inPanel = x >= kPanelLeft && x < PanelRight() && y >= kPanelTop && y < kPanelBottom;
    if (list && inPanel && leftClicks)
    {
        return hooks.mApply(PortMenu::PointColumn(PortMenu::ColumnChosen(), true));
    }
    return false;
}

} // namespace

void Open()
{
    PortMinimap::OpenCityMap();
}

void Draw(const Hooks& hooks)
{
    const f32 screenWidth = static_cast<f32>(gViewCamera->mScreenPxWidth), screenHeight = static_cast<f32>(gViewCamera->mScreenPxHeight);
    const f32 safe = PortSettings::SafeArea();
    sScale = screenHeight * (1 - 2 * safe) / 480;
    sLeft = screenWidth * safe;
    sTop = screenHeight * safe;
    sWidth = screenWidth * (1 - 2 * safe) / sScale;
    // The pages a little smaller than the column: the longest have about 20 lines.
    const f32 listScale = sScale * PortMinimap::MinF(0.92f, (PanelRight() - kPanelLeft - 16) / 580);

    // The mouse first, what it chose drawn the same frame.
    Column column;
    Tabs tabs;
    LayColumn(&column);
    hooks.mFrontendStyle();
    LayTabs(&tabs);
    hooks.mGameStyle();
    float frameX, frameY;
    int leftClicks, rightClicks, wheel;
    const bool moved = port_TakeMouse(&frameX, &frameY, &leftClicks, &rightClicks, &wheel);
    if (Mouse(hooks, column, tabs, listScale, frameX, frameY, moved, leftClicks, rightClicks, wheel))
    {
        return;
    }
    LayColumn(&column);
    const PortMenu::Panel panel = PortMenu::ShownPanel();
    Key key = {};
    hooks.mFrontendStyle();
    LayTabs(&tabs);
    if (panel == PortMenu::kMapPanel)
    {
        LayKey(&key);
    }
    hooks.mGameStyle();

    // The shade over the game, the column's mark, the panel; the map, bars and icons in the game's style.
    DrawRect(0, 0, screenWidth, screenHeight, Rgba(0, 0, 0, 0.74f));
    Box(kMargin, kRuleTop, sWidth - kMargin, kRuleTop + 1.5f, Red());
    DrawColumnMarks(column);
    Box(kPanelLeft, kPanelTop, PanelRight(), kPanelBottom, Rgba(0.02f, 0.02f, 0.03f, 0.75f));
    Outline(kPanelLeft, kPanelTop, PanelRight(), kPanelBottom, 1, PanelFocused() ? Red(0.9f) : Rgba(1, 1, 1, 0.22f));
    DrawTabMarks(tabs);
    f32 messages = 0;
    switch (panel)
    {
        case PortMenu::kMapPanel:
            DrawMap(key, PortMenu::OnMap(), frameX, frameY, leftClicks, wheel);
            break;
        case PortMenu::kProgressPanel:
            DrawProgress(false);
            break;
        case PortMenu::kMessagesPanel:
        {
            // The briefs, their faces 12 in from the panel's left.
            const f32 scale = sScale * 0.95f;
            messages = hooks.mTranscript(0, (kPanelBottom - 8 - kContentTop) * sScale / scale, scale, X(kPanelLeft + 12) - 50 * scale,
                                         Y(kContentTop));
            break;
        }
        default:
            break;
    }

    hooks.mFrontendStyle();
    DrawHeader();
    DrawColumnTexts(column);
    DrawTabs(tabs, panel);
    switch (panel)
    {
        case PortMenu::kMapPanel:
            DrawKeyTexts(key);
            break;
        case PortMenu::kProgressPanel:
            DrawProgress(true);
            break;
        case PortMenu::kMessagesPanel:
            if (messages <= 0)
            {
                const wchar_t* pEmpty = Tr(L"NO MESSAGES YET");
                Text(pEmpty, PanelCentre() - TextWidth(pEmpty, 1.0f) / 2, kContentTop + 20, 1.0f, 0, 0, true);
            }
            break;
        default:
            PortMenu::DrawPanelList(listScale, X(PanelCentre()), Y(kContentTop), Y(kPanelBottom - 4));
            break;
    }
    PortMenu::DrawModernHints(sScale, X(sWidth / 2), Y(kHintsTop), X(sWidth - kMargin));
    hooks.mGameStyle();
}
#else
void Open()
{
}

void Draw(const Hooks& hooks)
{
    (void)hooks;
}
#endif
} // namespace PortPauseModern
