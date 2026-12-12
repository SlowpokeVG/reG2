// The MODERN pause menu (DISPLAY's PAUSE MENU, settings.hpp): over the game behind a shade, PAUSED with the district
// and the player's place at the top, the menu's lines in a column on the left, and beside them a panel showing what the
// line chosen opens: the MAP (at once), PROGRESS, MESSAGES, or the pages of SETTINGS and CHEATS under their tabs. The
// menu's pages and keys are PortMenu's (menu.hpp), as in the list of before, which pause_menu.cpp draws otherwise.
#pragma once

#include "menu.hpp"

namespace PortPauseModern
{
// What the pause menu lends it.
struct Hooks
{
    void (*mFrontendStyle)(); // the frontend's fonts and sprites
    void (*mGameStyle)();     // the game's: gangs' icons, the map's pins
    // A result of the menu's, with its sound; true when it closed the menu.
    bool (*mApply)(PortMenu::Result result);
    // Back from the MAP page; true when that closed the menu (the MAP opened with M).
    bool (*mLeaveMap)();
    // pause_menu.cpp's Transcript: the briefs in room from top, scaled, at left and menuTop on screen; their height.
    f32 (*mTranscript)(f32 top, f32 room, f32 scale, f32 left, f32 menuTop);
};

// As the menu opens.
void Open();
// The open menu with its mouse, in the game's style before and after; the MAP's keys are pause_menu.cpp's.
void Draw(const Hooks& hooks);
} // namespace PortPauseModern
