// GroundMesh's buffers and draws on the NVRHI backend (ground.h).
#include "ddrawrhi/ground.h"
#include "ddrawrhi/bindless.h"
#include "ddrawrhi/surface.h"
#include "ddrawrhi/context.h"
#include "ddrawrhi/device.h"
#include "log.h"
#include "settings/config/render.h"

#include <mutex>

namespace DDrawRhi::Ground
{
    struct Mesh
    {
        Context::FilledBuffer buffer;
        uint32_t capacity;      // quads
    };

    namespace
    {
        constexpr uint32_t kQuadBytes = 4 * sizeof(DDraw9::Ground::Vertex);
        static_assert(sizeof(DDraw9::Ground::Vertex) == 32);
    }

    bool available(IDirect3DDevice7* device)
    {
        return Device::from(device) != nullptr;
    }

    bool bindless(IDirect3DDevice7* device)
    {
        const Device* dev = Device::from(device);
        return Config::render.groundBindless && dev && dev->bindlessTextures();
    }

    bool textureSlot(IDirect3DDevice7* device, IDirectDrawSurface7* surface, uint32_t& slot)
    {
        Surface* s = Surface::from(surface);
        if (!bindless(device) || !s || s->kind() != Surface::Kind::Texture)
        {
            return false;
        }
        s->finishLoading();     // the ground doesn't wait for a streamed texture on the screen
        std::scoped_lock lock(Context::lock());
        nvrhi::ITexture* texture = s->texture();
        if (!texture || texture == Context::clearTexture())
        {
            return false;
        }
        slot = Bindless::texture(texture);
        return slot != 0;       // 0 is the white texture: the table is full
    }

    Mesh* createMesh(IDirect3DDevice7* device, uint32_t capacity)
    {
        if (!Device::from(device) || !capacity)
        {
            return nullptr;
        }
        std::scoped_lock lock(Context::lock());
        // Appended to, never over quads a draw in flight reads (GroundMesh makes a new mesh when it outgrows one), so
        // on unified memory the quads are written straight into the buffer.
        Context::FilledBuffer buffer = Context::createFilledBuffer(nvrhi::BufferDesc().setByteSize(uint64_t(capacity) * kQuadBytes)
            .setIsVertexBuffer(true).setDebugName("ground quads").setInitialState(nvrhi::ResourceStates::VertexBuffer)
            .setKeepInitialState(true));     // only written ranges are drawn
        if (!buffer.buffer)
        {
            LOG("NVRHI backend: ground: a buffer for {} quads could not be created", capacity);
            return nullptr;
        }
        return new Mesh{buffer, capacity};
    }

    void releaseMesh(Mesh* mesh)
    {
        if (mesh)
        {
            std::scoped_lock lock(Context::lock());
            delete mesh;        // NVRHI keeps the buffer until the GPU is done with it
        }
    }

    bool write(IDirect3DDevice7* device, Mesh* mesh, uint32_t first, const DDraw9::Ground::Vertex* vertices, uint32_t count)
    {
        if (!Device::from(device) || !mesh || first + count > mesh->capacity)
        {
            return false;
        }
        if (!count)
        {
            return true;
        }
        std::scoped_lock lock(Context::lock());
        Context::fill(mesh->buffer, vertices, size_t(count) * kQuadBytes, uint64_t(first) * kQuadBytes);
        return true;
    }

    bool draw(IDirect3DDevice7* device, Mesh* mesh, const DDraw9::Ground::Draw& d)
    {
        Device* dev = Device::from(device);
        return dev && mesh && dev->drawGround(mesh->buffer.buffer, d.firstQuad, d.quads, d.scale, d.offsetX, d.offsetY, d.z,
            d.onePass);
    }
}
