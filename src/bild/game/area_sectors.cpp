#include "log.h"
#include "game/area_sectors.h"
#include "engine/sacred_addr.h"
#include "settings/config/game.h"
#include "patch.h"
#include <cstdint>

// 005FF8DD: `jg 005FFB72` (0F 8F rel32, the neighbour is too far to bother) after `cmp eax, 0x50` -> six NOPs; the code falls
// through to the next instruction, which is the `jmp` over the other branch's setup.
void AreaSectors::install()
{
    if (!Config::game.areaSectors || !Sacred::Addr::areaNeighbourJump)
    {
        return;
    }
    constexpr uint8_t kNops[] = {0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
    const uintptr_t at = Sacred::Addr::areaNeighbourJump;
    if (Patch::verify(at - 3, {0x83, 0xF8, 0x50, 0x0F, 0x8F}) && Patch::write(at, kNops, sizeof(kNops)))
    {
        LOG("Area collector: the eight neighbour sectors are always searched");
    }
    else
    {
        LOG("Area collector: patch site not as expected, left alone");
    }
}
