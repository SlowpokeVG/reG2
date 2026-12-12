// The settings menu, the same in the frontend (options_menu.cpp) and in game (pause_menu.cpp): its
// pages, navigation, settings, key and pad bindings, and its drawing with the frontend's fonts.
#pragma once

#include "prompts.hpp"
#include "saves.hpp"
#include "types.hpp"

namespace PortMenu
{
enum Input
{
    kUp,
    kDown,
    kLeft,
    kRight,
    kSelect,
    kCancel,
};

// What an input did, numbered as the frontend's sounds up to kWentBack.
enum Result
{
    kNothing,
    kMovedUp,
    kMovedDown,
    kLowered,
    kRaised,
    kEntered,
    kWentBack,
    kClosed, // Back on the main page, BACK there, or RESUME
    kQuitGame,
    kLoadSave,
    kRetryCheckpoint,
    kSaveAndQuitGame,
    kPreviousStation,
    kNextStation,
    kReadyChosen,
    kVotedYes,
    kVotedNo,
};

// The gamepad gave the last input.
bool PadMode();
// What is printed on the key at that DIK code's position in the keyboard's layout (Q, E and M as on a US keyboard where
// it is unknown): the keys that work by position are labelled with it.
wchar_t KeyCap(s32 dik);

// On the main page; in game it starts with RESUME and ends with QUIT GAME.
void Open();
// In the frontend, on a settings or CONTROLS page: its list starts higher, where the GTA2 logo was.
bool CoversLogo();
// After Open in game: RETRY above RESUME, or RESTART while the job or frenzy runs, with the job's title and giver,
// the checkpoint's money and file time, selected or not.
void OfferRetry(PortSaves::Checkpoint kind, s32 money, long long time, const PortSaves::JobName& job, bool selected, bool restart);
// After Open in game: STATISTICS under RESUME, a page with that many rows of the original's pause screen.
void OfferStatistics(s32 rows);
// On that page: true, with the layout's top of its first row and the distance between rows.
bool OnStatistics(f32* pTop, f32* pStep);
// After Open in game: MAP above STATISTICS, the whole city (minimap.hpp), which the pause menu draws and moves.
void OfferMap();
bool OnMap();
// After Open in game and OfferMap: straight to the MAP (its key, M).
void ShowMap();
// A text in the pages' font (small: the frontend's smaller one), translated from its English, its top left at a screen
// position, at that scale; its width on the screen. Needs the frontend's style.
f32 ScreenText(const wchar_t* pEnglish, f32 x, f32 y, f32 scale, bool small, bool draw = true);
// Text already in the player's language at (x, y) on the screen in a frontend font (0 the menu's, its red one with the
// red remap), in a remap of the font_remaps palette (0 none), dim half transparent; its width there. Drawn if asked.
const u16 kRedRemap = 4;
f32 PlainText(const wchar_t* pText, f32 x, f32 y, f32 scale, s16 font, u16 remap, bool dim, bool draw = true);
// After Open in game: MISSION TRANSCRIPT under STATISTICS, a page with briefs of that height (0: NO MESSAGES YET).
void OfferTranscript(f32 height);
// On that page: true; either way the layout's top of the briefs and the height they may take.
bool OnTranscript(f32* pTop, f32* pRoom);
// After Open in game, again as the station changes: RADIO under RESUME with that station's name, left and right (or the
// line's arrows) giving kPreviousStation and kNextStation, Enter kNextStation; no line if NULL.
void OfferRadio(const wchar_t* pStation);
// A key (DIK code) in game: 1 if NEXT STATION's, 0 if PREVIOUS STATION's, else -1.
s32 StationKey(s32 dik);
// After Open in a network game, again as they change: no GAME page, PLAYERS, READY (1) or NOT READY (2) giving
// kReadyChosen (0: no line), the open vote's title with VOTE YES and NO (NULL: none), LEAVE GAME with a question giving
// kQuitGame, and the settings a network game turns off greyed.
void OfferNetwork(s32 ready, const wchar_t* pVote);
// On PLAYERS: a page with nothing of its own but BACK, which the netcode's scoreboard covers.
bool OnPlayers();
// On LEAVE GAME's question.
bool OnLeaveQuestion();
// The menu is gone: the settings changed in it are saved now rather than at each change.
void Close();

// The frontend's LOAD GAME page: the saves under a tab per city (unreached cities dim unless saved), on the newest
// save. Left and right change the city; Back closes it; a save chosen gives kLoadSave.
void OpenSaves(const PortSaves::Entry* pEntries, s32 count, const bool* pCities);
// After Open in game, with AUTOSAVE: QUIT GAME offers SAVE AND QUIT (kSaveAndQuitGame), greyed with that reason (English)
// if not NULL, QUIT and CANCEL.
void OfferQuitChoices(const wchar_t* pBlocked);
// After Open in game: LOAD GAME under STATISTICS if there is a save, a question then that page; Back goes back.
void OfferSaves(const PortSaves::Entry* pEntries, s32 count, const bool* pCities);
bool OnSaves();
const PortSaves::Entry& SelectedSave();

Result HandleInput(Input input);

// While waiting for a key or pad input to bind: every frame, as no input goes to HandleInput.
bool IsCapturing();
Result UpdateCapture();

// The mouse's moves, clicks and wheel since the last call, with the layout placed as Draw places it.
// Needs the frontend's style.
Result HandleMouse(f32 scale, f32 left, f32 top);

const wchar_t* Title();

// The 640x480 layout at that scale and screen position, on a black panel sized to the page if asked.
// Needs the frontend's style.
void Draw(f32 scale, f32 left, f32 top, bool panel);

// The pause menu's MODERN look (pause_modern.cpp: PAUSE MENU on MODERN, a single player game): the main page as a column
// on the left, the page it opens in a panel beside it, SETTINGS' pages and CHEATS' groups as tabs there.
bool Modern();
// What the panel shows: the page open, else what the column's chosen line opens, the MAP where that has no page of its own.
enum Panel
{
    kMapPanel,
    kProgressPanel, // STATISTICS' page, PROGRESS in the column
    kMessagesPanel, // MISSION TRANSCRIPT's, MESSAGES in the column
    kListPanel,     // a page of lines: the settings, the cheats, the saves, QUIT GAME's choices
};
Panel ShownPanel();
// The column: the main page's lines; the one chosen, or that opened the page open; whether the keys move in it (on the
// main page) or in the panel.
const s32 kColumnText = 64;
struct ColumnLine
{
    wchar_t mName[kColumnText];
    wchar_t mDetails[2][kColumnText]; // smaller under it: RETRY's job and checkpoint, the radio's station
    bool mDim;
    bool mGap; // set apart from the line above
};
const s32 kMaxColumnLines = 16;
s32 ColumnLines(ColumnLine* pLines);
s32 ColumnChosen();
bool ColumnFocused();
// The pointer over a column line: chosen on the main page; a click chooses it from any page, as Enter does.
Result PointColumn(s32 line, bool click);
// kListPanel's page in the panel, at that scale with the 640 layout's middle at centreX, its first line at top and its
// lines closer where they would reach bottom (screen y): the page open with its chosen line, or the one a chosen
// SETTINGS or CHEATS line opens, dim; and the mouse's input there, at the frame's x and y, as HandleMouse takes it.
void DrawPanelList(f32 scale, f32 centreX, f32 top, f32 bottom);
Result PanelMouse(f32 x, f32 y, bool moved, s32 leftClicks, s32 rightClicks, s32 wheel, f32 scale, f32 centreX, f32 top, f32 bottom);
// The panel's tabs: SETTINGS' pages or CHEATS' groups and MONEY AND RESPECT, none for other pages; their names in the
// game's language and the one open. ChangePanelTab opens a tab, or with a step the next one round them: on the page, or
// the one the main page's line shows.
const s32 kMaxTabs = 6;
s32 PanelTabs(const wchar_t** pNames, s32* pOpen);
Result ChangePanelTab(s32 tab, s32 step);
// The page's keys or buttons in a row about centreX to right (screen x), its top at y, the 640 layout's size at that scale.
void DrawModernHints(f32 scale, f32 centreX, f32 y, f32 right);

// The frontend's hints for a question's choices, SELECT and BACK, where its pages have theirs.
void DrawChoiceHints();
// A key's or button's picture in the frontend at a list's size, for the original pages' smaller hints, at x with its
// middle on a line of text at y; the width it takes with the space before a label.
f32 DrawHintGlyph(PortPrompts::Glyph glyph, f32 x, f32 y);
} // namespace PortMenu
