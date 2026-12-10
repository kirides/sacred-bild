#pragma once
#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

// What the game's threads record for the NVRHI backend ([Render] AsyncRecording, docs/NvrhiRenderer.md): a stream of the
// few command-list calls DDrawRhi makes (copies of their arguments and data, references to the resources they name), which
// the render thread replays into a real command list. The game thread then pays for building the calls, not for NVRHI's
// state tracking, descriptor work and the driver.
namespace DDrawRhi::Context
{
    // A growing byte buffer that is only appended to. Not a std::vector: its insert and resize cost the game's thread
    // more than the copies themselves, with several of them a draw.
    class Bytes
    {
    public:
        uint8_t* grab(size_t bytes)
        {
            if (m_size + bytes > m_capacity)
            {
                grow(m_size + bytes);
            }
            uint8_t* at = m_data.get() + m_size;
            m_size += bytes;
            return at;
        }
        void reserve(size_t bytes)
        {
            if (bytes > m_capacity)
            {
                grow(bytes);
            }
        }
        const uint8_t* data() const { return m_data.get(); }
        size_t size() const { return m_size; }
        void clear() { m_size = 0; }
        // Gives a buffer that grew past `keep` back: a frame that wrote many textures (ground arrays while loading) grows
        // it to hundreds of MB, which the game's 2 GB address space can't keep for good.
        void trim(size_t keep)
        {
            if (m_capacity > keep)
            {
                m_data.reset();
                m_size = m_capacity = 0;
                grow(keep);
            }
        }

    private:
        void grow(size_t needed)
        {
            size_t capacity = m_capacity ? m_capacity : 64 * 1024;
            while (capacity < needed)
            {
                capacity *= 2;
            }
            std::unique_ptr<uint8_t[]> data(new uint8_t[capacity]);
            if (m_size)
            {
                std::memcpy(data.get(), m_data.get(), m_size);
            }
            m_data = std::move(data);
            m_capacity = capacity;
        }

        std::unique_ptr<uint8_t[]> m_data;
        size_t m_size = 0, m_capacity = 0;
    };

    struct Stream
    {
        Bytes bytes;                                                // the calls, back to back
        std::vector<std::unique_ptr<uint8_t[]>> blobs;              // larger data of writes, one allocation each
        std::vector<nvrhi::RefCountPtr<nvrhi::IResource>> holds;    // keeps what the calls name alive until replayed
        const nvrhi::IResource* recent[8] = {};                     // the last distinct resources held (draws repeat them)
        uint32_t recentNext = 0;

        void clear();
    };

    // Replays `stream` into `list` (open); `list` is then closed by the caller. With `split`, a stream whose writes and
    // copies grow large is replayed into several lists: `split` executes the list so far and returns the (open) next one.
    // A loading screen records seconds of uploads into one stream; in one list, every byte needed an upload buffer and
    // the driver its command memory at once, all of it mapped into the 32-bit address space (hundreds of MB).
    void replay(const Stream& stream, nvrhi::ICommandList* list, nvrhi::ICommandList* (*split)(nvrhi::ICommandList*) = nullptr);
}
