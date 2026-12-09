#pragma once
#include <cstdint>

// Placeholder statics in the map data (GitHub sacred-gear-mods#19). A building's pieces carry the floor they belong to
// (static record +0x2B); while the hero stands on a floor, the draw-list builder (ENG 0x62AE90) lists only the pieces of
// that floor (descriptor flag 0x800000). Where an upper floor needed its own version of an outer piece and none was
// made, the level designers put an object of an item named "DUMMY" there, whose picture is a white square: Shaddar's
// Tower, inside, shows five of them where its roof is, over a tower cut off in a straight line. At the game's own view
// they are above the screen; zoomed out they show.
// The editor wrote each placeholder right after the piece it stands for (the same position, within a unit or two, on another floor). When a static
// record is read from the map, a DUMMY with such a piece before it takes that piece's item: the floor's own version of
// it, drawn and ordered as the floor's pieces are. The records are the map cache's copies of World\Static.PAK, so
// nothing is saved. Every renderer.
namespace StaticPlaceholders
{
    using Lookup = uint8_t*(__fastcall*)(void* map, void* edx, uint32_t id);

    void install();
    // Whether MapCache's recordCache hook calls recordLoaded (when it isn't installed, this module hooks recordCache).
    void setMapCacheHook(bool on);
    // A record the map cache just read (id, the record in the cache); `lookup` fetches another record.
    void recordLoaded(void* map, uint32_t id, uint8_t* record, Lookup lookup);
}
