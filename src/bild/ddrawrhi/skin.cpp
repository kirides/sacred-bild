// GpuSkin's buffers and draws on the NVRHI backend (skin.h).
#include "ddrawrhi/skin.h"
#include "ddrawrhi/context.h"
#include "ddrawrhi/device.h"
#include "log.h"

#include <algorithm>
#include <mutex>

namespace DDrawRhi::Skin
{
    struct Mesh
    {
        nvrhi::BufferHandle arena;
        uint32_t start;         // first vertex in the arena
        uint32_t count;
    };

    struct Indices
    {
        nvrhi::BufferHandle arena;
        uint32_t start;
        uint32_t count;
    };

    namespace
    {
        static_assert(sizeof(DDraw9::Skin::Vertex) == 52);
        constexpr uint32_t kArenaIndices = 1u << 20;    // 2 MB of indices per arena, as the Direct3D 9 backend's

        // The arenas new meshes and pieces go into (Context lock held): appended to with copies, never over what draws
        // use; an arena goes away with the last mesh or piece in it. Sharing them keeps the draws' buffer bindings the same.
        struct Arena
        {
            Context::FilledBuffer buffer;
            uint32_t used = 0;
            uint32_t capacity = 0;      // elements
        };
        Arena g_vertexArena, g_indexArena;
        constexpr uint32_t kArenaVertices = 40960;     // 2 MB of vertices per arena

        // Room for `count` elements in `arena`, which is replaced when full.
        bool reserve(Arena& arena, uint32_t count, uint32_t standard, uint32_t stride, bool indices, const char* name)
        {
            if (arena.buffer.buffer && arena.used + count <= arena.capacity)
            {
                return true;
            }
            const uint32_t capacity = std::max(standard, count);
            nvrhi::BufferDesc desc = nvrhi::BufferDesc().setByteSize(uint64_t(capacity) * stride).setDebugName(name)
                .setInitialState(indices ? nvrhi::ResourceStates::IndexBuffer : nvrhi::ResourceStates::VertexBuffer)
                .setKeepInitialState(true);     // only written ranges are drawn
            desc.isIndexBuffer = indices;
            desc.isVertexBuffer = !indices;
            arena.buffer = Context::createFilledBuffer(desc);
            arena.used = 0;
            arena.capacity = arena.buffer.buffer ? capacity : 0;
            return arena.buffer.buffer != nullptr;
        }
    }

    bool available(IDirect3DDevice7* device)
    {
        return Device::from(device) != nullptr;
    }

    Mesh* createMesh(IDirect3DDevice7* device, const DDraw9::Skin::Vertex* vertices, uint32_t count)
    {
        if (!Device::from(device) || !vertices || !count)
        {
            return nullptr;
        }
        std::scoped_lock lock(Context::lock());
        if (!reserve(g_vertexArena, count, kArenaVertices, sizeof(DDraw9::Skin::Vertex), false, "skinned meshes"))
        {
            LOG("NVRHI backend: skinning: a buffer for {} vertices could not be created", count);
            return nullptr;
        }
        // Written here, before any draw uses the range: on unified memory straight into the buffer.
        Context::fill(g_vertexArena.buffer, vertices, size_t(count) * sizeof(DDraw9::Skin::Vertex),
            uint64_t(g_vertexArena.used) * sizeof(DDraw9::Skin::Vertex));
        auto* mesh = new Mesh{g_vertexArena.buffer.buffer, g_vertexArena.used, count};
        g_vertexArena.used += count;
        return mesh;
    }

    void releaseMesh(Mesh* mesh)
    {
        if (mesh)
        {
            std::scoped_lock lock(Context::lock());
            delete mesh;
        }
    }

    Indices* createIndices(IDirect3DDevice7* device, const WORD* indices, uint32_t count)
    {
        if (!Device::from(device) || !indices || count < 3)
        {
            return nullptr;
        }
        std::scoped_lock lock(Context::lock());
        if (!reserve(g_indexArena, count, kArenaIndices, sizeof(WORD), true, "skinned pieces"))
        {
            LOG("NVRHI backend: skinning: an index arena could not be created");
            return nullptr;
        }
        Context::fill(g_indexArena.buffer, indices, size_t(count) * sizeof(WORD), uint64_t(g_indexArena.used) * sizeof(WORD));
        auto* piece = new Indices{g_indexArena.buffer.buffer, g_indexArena.used, count};
        g_indexArena.used += count;
        return piece;
    }

    void releaseIndices(Indices* indices)
    {
        if (indices)
        {
            std::scoped_lock lock(Context::lock());
            delete indices;
        }
    }

    bool draw(IDirect3DDevice7* device, Mesh* mesh, Indices* indices, const DDraw9::Skin::Draw& d)
    {
        Device* dev = Device::from(device);
        return dev && mesh && indices && dev->drawSkinned(mesh->arena, mesh->start, mesh->count, indices->arena, indices->start, indices->count, d);
    }
}
