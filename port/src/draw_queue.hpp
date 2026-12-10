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
