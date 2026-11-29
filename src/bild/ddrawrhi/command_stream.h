#pragma once
#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <vector>

// What the game's threads record for the NVRHI backend ([Render] AsyncRecording, docs/NvrhiRenderer.md): a stream of the
// few command-list calls DDrawRhi makes (copies of their arguments and data, references to the resources they name), which
// the render thread replays into a real command list. The game thread then pays for building the calls, not for NVRHI's
// state tracking, descriptor work and the driver.
namespace DDrawRhi::Context
{
    struct Stream
    {
        std::vector<uint8_t> bytes;                                 // the calls, back to back
        std::vector<nvrhi::RefCountPtr<nvrhi::IResource>> holds;    // keeps what the calls name alive until replayed
        const nvrhi::IResource* recent[8] = {};                     // the last distinct resources held (draws repeat them)
        uint32_t recentNext = 0;

        void clear();
    };

    // Replays `stream` into `list` (open); `list` is then closed by the caller.
    void replay(const Stream& stream, nvrhi::ICommandList* list);
}
