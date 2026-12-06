#pragma once

// Picks the oldest nodes of one of the game's record caches (a std::map as the exe lays it out: head node, a node has
// the parent at +4, the left child at +8, the right child at +0xC, the key at +0x10, the record at +0x14). Pure
// pointer walking, so a test can run it on a hand-made tree.
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace MapEvict
{
    static_assert(sizeof(void*) == 4, "the game's node layout is the 32-bit one");

    inline uint8_t* link(const uint8_t* node, uintptr_t offset)
    {
        return *reinterpret_cast<uint8_t* const*>(node + offset);
    }

    // In-order successor (the exe's std::_Tree::_Inc): the head is the end.
    inline uint8_t* next(uint8_t* node)
    {
        if (uint8_t* right = link(node, 0xC))
        {
            node = right;
            while (uint8_t* left = link(node, 8))
            {
                node = left;
            }
            return node;
        }
        uint8_t* parent = link(node, 4);
        while (node == link(parent, 0xC))
        {
            node = parent;
            parent = link(node, 4);
        }
        return link(node, 0xC) != parent ? parent : node;
    }

    // The `count` nodes with the smallest stamp (a 32-bit value at `stampOffset` in the node; the game compares it
    // unsigned), oldest first not guaranteed. `scratch` is reused between calls. Returns the nodes in `scratch`.
    inline void oldest(uint8_t* head, uintptr_t stampOffset, size_t count, std::vector<std::pair<uint32_t, uint8_t*>>& scratch)
    {
        scratch.clear();
        for (uint8_t* n = link(head, 8); n != head; n = next(n))
        {
            scratch.emplace_back(*reinterpret_cast<const uint32_t*>(n + stampOffset), n);
        }
        if (count < scratch.size())
        {
            std::nth_element(scratch.begin(), scratch.begin() + count, scratch.end(),
                [](const auto& a, const auto& b) { return a.first < b.first; });
            scratch.resize(count);
        }
    }
}
