#pragma once

#include "Function.hpp"
#include "Pool.hpp"
#include "SpriteGrid.hpp"
#include "fix16.hpp"

class Sprite;

class GridSpriteLink
{
  public:
    void PoolAllocate()
    {
    }

    void PoolDeallocate()
    {
    }

    Sprite* mpSprite; // 0x0
    GridSpriteLink* mpNext;
};
GTA2_ASSERT_SIZEOF_ALWAYS(GridSpriteLink, 0x8);

#if defined(GTA2_PORT)
// Port: 4 times the original's 4096 links (a sprite's in each grid cell it covers) and 6000 cells, for the PEDESTRIANS
// and TRAFFIC settings (port/src/settings.cpp). A cell holds a link at least, so with as many the cells never run out
const s32 kPortGridSpriteLinks = 4 * 4096;
class GridSpriteLink_Pool : public PoolBasic<GridSpriteLink, kPortGridSpriteLinks>
#else
class GridSpriteLink_Pool : public PoolBasic<GridSpriteLink, 4096>
#endif
{
  public:
    GridSpriteLink_Pool()
    {

    }

    ~GridSpriteLink_Pool()
    {
      this->mpHead = NULL;
    }
};

#if defined(GTA2_PORT)
class GridCell_Pool : public PoolBasic<GridCell, kPortGridSpriteLinks>
#else
class GridCell_Pool : public PoolBasic<GridCell, 6000>
#endif
{
  public:
    GridCell_Pool()
    {

    }

    ~GridCell_Pool()
    {
      this->mpHead = NULL;
    }
};

class CollisionCounters
{
  public:
    EXPORT void ResetCount();
    EXPORT CollisionCounters();
    EXPORT ~CollisionCounters();
    s32 mTestCount; // 0x0
    s32 mQueryId; // 0x4
    s32 mbDoorAccessCheck; // 0x8
};
GTA2_ASSERT_SIZEOF_ALWAYS(CollisionCounters, 0xC);

EXTERN_GLOBAL(CollisionCounters*, gCollisionCounters);
