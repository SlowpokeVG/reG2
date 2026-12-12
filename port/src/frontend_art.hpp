// DISPLAY's MAIN MENU on NEW: the frontend's screens across the whole frame, from the port's own pictures
// (port/resources/menu, made by port/tools/menu_art.py) laid in layers: the photo at the left edge, the GTA2 logo in the
// middle, DMA's and Rockstar's at the bottom corners, the red and blue bars drawn, and the original's page of texts, laid
// out for 640 across, moved to the middle. On ORIGINAL the frontend draws its 4:3 pictures as in 1999.
#pragma once

#include "types.hpp"

struct Frontend;

namespace PortFrontendArt
{
// In Frontend::Render, in place of its DrawBackground: the layers for the frontend's screen, and true; false on
// ORIGINAL (the frame back to 640 across), for the original's background.
bool DrawBackground(Frontend* pFrontend);
// Around the page's drawing once DrawBackground gave true: what it draws moved to the middle of the frame.
void BeginPage();
void EndPage();
// In DrawCredits, in place of its Mask3 blit once DrawBackground gave true: the black band with the logo that the lines
// scroll up under; false for the blit.
bool DrawCreditsTop();
// The frame is wide, the original's page in its middle: the menu's pages that need the logo's room leave it out, with
// no cover over it.
bool Active();
// The frontend gone: its pictures freed, the frame back to 640 across.
void Shutdown();
} // namespace PortFrontendArt
