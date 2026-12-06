// Test of MapEvict (src/bild/perf/map_evict.h) on hand-made trees laid out like the game's std::map: run
// mapevict_test.exe, exit code 0 = passed.
#include "perf/map_evict.h"

#include <cstdio>
#include <cstring>
#include <random>
#include <set>

namespace
{
    struct Node
    {
        uint8_t raw[0x30];
    };

    uint8_t*& at(Node* n, size_t off) { return *reinterpret_cast<uint8_t**>(n->raw + off); }

    // Builds a balanced tree over nodes[lo, hi) (sorted by key) with the head as parent of the root.
    uint8_t* build(std::vector<Node>& nodes, size_t lo, size_t hi, uint8_t* parent)
    {
        if (lo >= hi) return nullptr;
        const size_t mid = (lo + hi) / 2;
        Node* n = &nodes[mid];
        at(n, 4) = parent;
        at(n, 8) = build(nodes, lo, mid, n->raw);
        at(n, 0xC) = build(nodes, mid + 1, hi, n->raw);
        return n->raw;
    }

    int failures = 0;
    void check(bool ok, const char* what, size_t n)
    {
        if (!ok)
        {
            std::printf("FAILED: %s (%zu nodes)\n", what, n);
            ++failures;
        }
    }

    void run(size_t count, size_t take, unsigned seed)
    {
        std::vector<Node> nodes(count);
        Node head{};
        std::memset(nodes.data(), 0, count * sizeof(Node));
        std::mt19937 rng(seed);
        std::vector<uint32_t> stamps(count);
        for (size_t i = 0; i < count; ++i)
        {
            stamps[i] = rng() % (count * 2 + 1);   // duplicates happen in the game too
            *reinterpret_cast<uint32_t*>(nodes[i].raw + 0x24) = stamps[i];
        }
        uint8_t* root = build(nodes, 0, count, head.raw);
        at(&head, 4) = root;
        at(&head, 8) = count ? nodes.front().raw : head.raw;     // leftmost
        at(&head, 0xC) = count ? nodes.back().raw : head.raw;    // rightmost

        // The walk visits every node once, in key order.
        size_t seen = 0;
        uint8_t* prev = nullptr;
        for (uint8_t* n = MapEvict::link(head.raw, 8); n != head.raw; n = MapEvict::next(n))
        {
            check(n == nodes[seen].raw, "in-order walk", count);
            prev = n;
            if (++seen > count) break;
        }
        check(seen == count, "walk count", count);
        (void)prev;

        std::vector<std::pair<uint32_t, uint8_t*>> got;
        MapEvict::oldest(head.raw, 0x24, take, got);
        check(got.size() == std::min(take, count), "result size", count);
        std::multiset<uint32_t> all(stamps.begin(), stamps.end());
        std::multiset<uint32_t> expect;
        auto it = all.begin();
        for (size_t i = 0; i < got.size() && it != all.end(); ++i, ++it) expect.insert(*it);
        std::multiset<uint32_t> have;
        std::set<uint8_t*> distinct;
        for (auto& g : got) { have.insert(g.first); distinct.insert(g.second); }
        check(have == expect, "the oldest stamps", count);
        check(distinct.size() == got.size(), "distinct nodes", count);
    }
}

int main()
{
    for (size_t n : {0u, 1u, 2u, 3u, 7u, 100u, 4095u, 32768u})
        for (size_t take : {0u, 1u, 5u, 4096u, 100000u})
            run(n, take, static_cast<unsigned>(n * 31 + take));
    std::printf(failures ? "mapevict_test: %d failures\n" : "mapevict_test passed\n", failures);
    return failures ? 1 : 0;
}
