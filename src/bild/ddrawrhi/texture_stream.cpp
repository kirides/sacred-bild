#include "ddrawrhi/texture_stream.h"
#include "ddrawrhi/context.h"
#include "log.h"

#include <libdeflate.h>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

namespace DDrawRhi::TextureStream
{
    namespace
    {
        constexpr uint32_t kHeader = 0x50;      // of a pak entry
        constexpr int kSlots = 32;

        // Opened on first use, kept; reads give their position, so any thread may use them.
        std::mutex g_pakMutex;
        HANDLE g_paks[kSlots] = {};

        HANDLE pak(uint8_t slot)
        {
            if (slot >= kSlots)
            {
                return INVALID_HANDLE_VALUE;
            }
            std::scoped_lock lock(g_pakMutex);
            if (!g_paks[slot])
            {
                char path[64];
                if (slot)
                {
                    std::snprintf(path, sizeof(path), ".\\PAK\\texture%02d.pak", slot - 1);
                }
                else
                {
                    std::snprintf(path, sizeof(path), ".\\PAK\\texture.pak");
                }
                g_paks[slot] = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
                if (g_paks[slot] == INVALID_HANDLE_VALUE)
                {
                    LOG("Texture streaming: {} cannot be opened; its textures load as before", path);
                }
            }
            return g_paks[slot];
        }

        bool readAt(HANDLE file, uint64_t offset, void* into, uint32_t bytes)
        {
            OVERLAPPED at = {};
            at.Offset = static_cast<DWORD>(offset);
            at.OffsetHigh = static_cast<DWORD>(offset >> 32);
            DWORD done = 0;
            return file != INVALID_HANDLE_VALUE && ReadFile(file, into, bytes, &done, &at) && done == bytes;
        }

        struct Workers
        {
            std::mutex mutex;
            std::condition_variable wake;
            std::deque<std::shared_ptr<Job>> jobs;
        };

        std::atomic<uint32_t> g_loaded{0}, g_onTheSpot{0};
        std::atomic<uint64_t> g_waitMicros{0};

        void run(Job& job)
        {
            thread_local std::vector<uint8_t> pixels;
            const Source& s = job.source;
            const uint32_t pitch = s.width * s.bytesPerPixel();
            if (!read(s, pixels))
            {
                job.state.store(Job::Failed, std::memory_order_release);
                LOG("Texture streaming: a {}x{} texture could not be read (pak {}, offset {})", s.width, s.height, s.slot, s.offset);
                return;
            }
            bool converted = true;
            if (job.native)
            {
                job.upload.assign(pixels.begin(), pixels.end());
            }
            else
            {
                job.upload.resize(size_t(s.width) * s.height * 4);
                converted = toBgra8(job.format, job.pixelFormat, pixels.data(), static_cast<int>(pitch), s.width, s.height,
                    job.upload.data(), s.width * 4u);
            }
            LARGE_INTEGER now, frequency;
            QueryPerformanceCounter(&now);
            QueryPerformanceFrequency(&frequency);
            g_waitMicros += static_cast<uint64_t>((now.QuadPart - job.queued) * 1000000 / frequency.QuadPart);
            job.state.store(converted ? Job::Ready : Job::Failed, std::memory_order_release);
            const uint32_t n = ++g_loaded;
            if (n >= 64 && !(n & (n - 1)))     // 64, 128, 256, ...
            {
                LOG("Texture streaming: {} textures loaded in the background, {:.2f} ms from request to ready on average; "
                    "{} read on the spot", n, g_waitMicros.load() / 1000.0 / n, g_onTheSpot.load());
            }
        }

        void work(Workers& workers)
        {
            SetThreadDescription(GetCurrentThread(), L"SacredBild textures");
            for (;;)
            {
                std::shared_ptr<Job> job;
                {
                    std::unique_lock lock(workers.mutex);
                    workers.wake.wait(lock, [&] { return !workers.jobs.empty(); });
                    job = std::move(workers.jobs.front());
                    workers.jobs.pop_front();
                }
                Job::State expected = Job::Queued;
                if (job.use_count() > 1 && job->state.compare_exchange_strong(expected, Job::Loading))
                {
                    run(*job);
                }
            }
        }
    }

    bool entryNamed(uint8_t slot, uint32_t offset, const char* name, size_t length)
    {
        char header[kHeader] = {};
        return length <= sizeof(header) && readAt(pak(slot), offset, header, sizeof(header)) && std::strncmp(header, name, length) == 0;
    }

    bool read(const Source& s, std::vector<uint8_t>& pixels)
    {
        const size_t bytes = size_t(s.width) * s.height * s.bytesPerPixel();
        pixels.resize(bytes);
        const HANDLE file = pak(s.slot);
        if (s.type != 4)
        {
            return readAt(file, uint64_t(s.offset) + kHeader, pixels.data(), static_cast<uint32_t>(bytes));
        }
        thread_local std::vector<uint8_t> packed;
        thread_local libdeflate_decompressor* decompressor = libdeflate_alloc_decompressor();
        packed.resize(s.size);
        if (!decompressor || !readAt(file, uint64_t(s.offset) + kHeader, packed.data(), s.size))
        {
            return false;
        }
        size_t in = 0, out = 0;
        const libdeflate_result result = libdeflate_zlib_decompress_ex(decompressor, packed.data(), packed.size(), pixels.data(),
            pixels.size(), &in, &out);
        if (result != LIBDEFLATE_SUCCESS)
        {
            return false;
        }
        std::fill(pixels.begin() + out, pixels.end(), uint8_t(0));
        return true;
    }

    void queue(const std::shared_ptr<Job>& job)
    {
        static Workers* const workers = [] {
            Workers* made = new Workers;    // never freed: the threads live as long as the process
            const unsigned count = std::clamp(std::thread::hardware_concurrency() / 4, 1u, 3u);
            for (unsigned i = 0; i < count; ++i)
            {
                std::thread(work, std::ref(*made)).detach();
            }
            LOG("Texture streaming: {} worker threads", count);
            return made;
        }();
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        job->queued = now.QuadPart;
        {
            std::scoped_lock lock(workers->mutex);
            workers->jobs.push_back(job);
        }
        workers->wake.notify_one();
    }

    void finish(Job& job)
    {
        Job::State expected = Job::Queued;
        if (job.state.compare_exchange_strong(expected, Job::Loading))
        {
            run(job);
            return;
        }
        while (job.state.load(std::memory_order_acquire) == Job::Loading)
        {
            SwitchToThread();
        }
    }

    void countReadOnTheSpot()
    {
        const uint32_t n = ++g_onTheSpot;
        if (!(n & (n - 1)))
        {
            LOG("Texture streaming: {} textures read on the spot for CPU access", n);
        }
    }
}
