#pragma once

// Object refs (ids) in a network game come from the server, 1000 at a time. When none is free, the game's
// allocation waits in a loop that calls the message pump, but the pump polls the connection only while it is told to
// wait for refs. A request made by the allocation itself does not tell it, so the reply is never read and the game
// hangs; a reply whose refs the world already uses is not followed by another request either. A savegame with tens
// of thousands of objects loaded by a hero with many items runs into both: the client hangs while it loads.
namespace ObjectRefs
{
    // Redirects the allocation's call of the pump (sacred.exe).
    void install();
}
