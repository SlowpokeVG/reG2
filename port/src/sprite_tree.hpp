// Port: SpriteTree::AddSprite (Source/SpriteRenderer.cpp) puts each sprite at the same place of the same tree as the
// original's walk from the root, without that walk's cost with many sprites: the sprites at one height (people on a
// flat street) chain to the right, and each one more walked past all of them, and so does every sprite above them.
// The same tree, so the same draw order:
// - A sprite with a key (height, layer) some other node of the tree has goes right after the last one added with it:
//   the original's walk passes each of those (they lie on its path, the tree only growing at its leaves) and then
//   goes right. Its own node among them (the sprite added again, for each grid cell it is in) ends the original's
//   walk: a sprite that has a node with that key, in that tree, is left out the same, by its record.
// - A walk going right past a node goes right past the run of nodes with that node's key that hangs from it, each
//   the right child of the one before, compared the same: it steps to the run's end at once.
// Layer 34's sprites go by height 96 but are passed by theirs (z): they always take the original's walk, and no run
// or record has them. Keys stay put for a frame (sprites are added while the map draws, nothing moves them).
// Traits: Node, Sprite, kMaxNodes, kMaxSprites, kTableSize (a power of 2, twice kMaxNodes at least), and
// InsertZ/NodeZ (the height the sprite goes by, and is passed by), Layer, Plain (the two are the same), Slot (its
// index in the sprite pool, -1 if not from it), Index (a node's in the node pool), Alloc (NULL: full).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace PortSpriteTree
{
template<typename T>
class Walker
{
  public:
    typedef typename T::Node Node;
    typedef typename T::Sprite Sprite;

    // The trees were all emptied: the records, keys and runs before are void
    void NewFrame()
    {
        ++mGen;
    }

    void Add(Node** ppRoot, const void* pTree, Sprite* pSprite)
    {
        const int32_t z = T::InsertZ(pSprite);
        const int32_t layer = T::Layer(pSprite);
        const bool bPlain = T::Plain(pSprite);
        const int32_t slot = T::Slot(pSprite);
        Record* pRecord = bPlain && slot >= 0 ? &mRecords[slot] : NULL;

        Node* pParent = NULL;
        Node* pIter = *ppRoot;
        if (pRecord)
        {
            if (pRecord->gen == mGen)
            {
                if (pRecord->pTree == pTree && pRecord->z == z && pRecord->layer == layer)
                {
                    return; // its node ends the original's walk
                }
                // In with another key or in another tree (the record has the last only): the original's walk
            }
            else
            {
                Entry* pEntry = Find(pTree, z, layer, false);
                if (pEntry)
                {
                    pParent = pEntry->pLast;
                    pIter = pParent->mpRight;
                }
            }
        }

        while (pIter)
        {
            pParent = pIter;
            Sprite* pNodeSprite = pIter->mpSprite;
            const int32_t node_z = T::NodeZ(pNodeSprite);
            const int32_t node_layer = T::Layer(pNodeSprite);
            if (z < node_z || (z == node_z && layer < node_layer))
            {
                pIter = pIter->mpLeft;
            }
            else if (z == node_z && layer == node_layer)
            {
                if (pNodeSprite == pSprite)
                {
                    return;
                }
                pIter = pIter->mpRight;
            }
            else
            {
                // Right, as at each node of its run (its own node is never one: a sprite's layer is its node's)
                pParent = mRunEnd[T::Index(pIter)];
                pIter = pParent->mpRight;
            }
        }

        Node* pNew = T::Alloc();
        if (!pNew)
        {
            return; // the frame's nodes are used up: not drawn
        }
        pNew->mpSprite = pSprite;
        pNew->mpLeft = NULL;
        pNew->mpRight = NULL;
        const int32_t index = T::Index(pNew);
        mRunEnd[index] = pNew;
        mRunHead[index] = pNew;

        if (!pParent)
        {
            *ppRoot = pNew;
        }
        else
        {
            const int32_t node_z = T::NodeZ(pParent->mpSprite);
            const int32_t node_layer = T::Layer(pParent->mpSprite);
            if (z < node_z || (z == node_z && layer < node_layer))
            {
                pParent->mpLeft = pNew;
            }
            else
            {
                pParent->mpRight = pNew;
                if (bPlain && z == node_z && layer == node_layer)
                {
                    // The run's end before (no right child): the run goes on to the new node
                    Node* pHead = mRunHead[T::Index(pParent)];
                    mRunHead[index] = pHead;
                    mRunEnd[T::Index(pHead)] = pNew;
                }
            }
        }

        if (bPlain)
        {
            Find(pTree, z, layer, true)->pLast = pNew;
            if (pRecord)
            {
                pRecord->gen = mGen;
                pRecord->pTree = pTree;
                pRecord->z = z;
                pRecord->layer = layer;
            }
        }
    }

  private:
    struct Entry
    {
        uint32_t gen;
        const void* pTree;
        int32_t z;
        int32_t layer;
        Node* pLast; // the last node added with the key
    };

    struct Record
    {
        uint32_t gen;
        const void* pTree;
        int32_t z;
        int32_t layer;
    };

    // The key's entry, a free one made it if bMake, or NULL
    Entry* Find(const void* pTree, int32_t z, int32_t layer, bool bMake)
    {
        uint32_t h = static_cast<uint32_t>(z) * 0x9E3779B1u ^ static_cast<uint32_t>(layer) * 0x85EBCA77u ^
                     static_cast<uint32_t>(reinterpret_cast<uintptr_t>(pTree) >> 2) * 0xC2B2AE3Du;
        h ^= h >> 15;
        // At most kMaxNodes keys in a table twice that: a free entry ends the probe
        for (;; ++h)
        {
            Entry* pEntry = &mTable[h & (T::kTableSize - 1)];
            if (pEntry->gen != mGen)
            {
                if (!bMake)
                {
                    return NULL;
                }
                pEntry->gen = mGen;
                pEntry->pTree = pTree;
                pEntry->z = z;
                pEntry->layer = layer;
                return pEntry;
            }
            if (pEntry->pTree == pTree && pEntry->z == z && pEntry->layer == layer)
            {
                return pEntry;
            }
        }
    }

    uint32_t mGen = 1;
    Entry mTable[T::kTableSize] = {};
    Record mRecords[T::kMaxSprites] = {};
    Node* mRunEnd[T::kMaxNodes] = {}; // at a run's first node: its last; at any other, the node itself
    Node* mRunHead[T::kMaxNodes] = {}; // the first node of the node's run
};
} // namespace PortSpriteTree
