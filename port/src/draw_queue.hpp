// DRAW QUEUE (MULTICORE, the renderer's gbh_api.cpp): while a scope is open the game's tiles, sprites and shadows are lit
// on the workers' cores as well as the main thread's while the game goes on, and handed to the renderer in their order;
// all are drawn by the end of the outermost scope. Off (MULTICORE off, no workers) a scope does nothing.
#pragma once

void port_DrawQueueOpen();
void port_DrawQueueClose();

struct PortDrawQueueScope
{
    PortDrawQueueScope() { port_DrawQueueOpen(); }
    ~PortDrawQueueScope() { port_DrawQueueClose(); }
    PortDrawQueueScope(const PortDrawQueueScope&) = delete;
    PortDrawQueueScope& operator=(const PortDrawQueueScope&) = delete;
};

// While a scope is open the game's quads are the HUD's (Hud::DrawGui, Game.cpp): PROFILER counts their draw calls apart,
// and the Vita copies the small sprites they first upload into its tile atlas, so that its text and icons drawn without
// filtering share draw calls (vgl_renderer.cpp's HUD COPIES).
void port_HudDraw(bool on);

struct PortHudScope
{
    PortHudScope() { port_HudDraw(true); }
    ~PortHudScope() { port_HudDraw(false); }
    PortHudScope(const PortHudScope&) = delete;
    PortHudScope& operator=(const PortHudScope&) = delete;
};
