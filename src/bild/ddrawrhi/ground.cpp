// GroundMesh's buffers and draws on the NVRHI backend (ground.h).
#include "ddrawrhi/ground.h"
#include "ddrawrhi/bindless.h"
#include "ddrawrhi/surface.h"
#include "ddrawrhi/context.h"
#include "ddrawrhi/device.h"
#include "log.h"
#include "settings/config/render.h"

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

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

        // [Render] GroundArrays: one texture array per sheet size and format, a slice per sheet (more arrays of a kind
        // as they fill up). About 16M texels an array: 256 sheets of 256x256, 64 of 512x512, 16 of 1024x1024.
        struct SheetArray
        {
            nvrhi::TextureHandle texture;
            uint32_t width = 0, height = 0;
            nvrhi::Format format = nvrhi::Format::UNKNOWN;
            uint32_t used = 0, capacity = 0;
        };
        constexpr size_t kMaxArrays = 16;
        constexpr uint64_t kArrayTexels = 16ull << 20;
        std::vector<SheetArray> g_arrays;      // Context lock
    }

    PlaceResult placeInArray(IDirect3DDevice7* device, IDirectDrawSurface7* surface, int& group, uint32_t& slice)
    {
        Surface* s = Surface::from(surface);
        if (!Device::from(device) || !s || s->kind() != Surface::Kind::Texture)
        {
            return PlaceResult::Unsupported;
        }
        s->finishLoading();
        std::scoped_lock lock(Context::lock());
        nvrhi::ITexture* texture = s->texture();
        if (!texture || texture == Context::clearTexture())
        {
            return PlaceResult::Unsupported;
        }
        const nvrhi::TextureDesc& d = texture->getDesc();
        if (d.dimension != nvrhi::TextureDimension::Texture2D || d.width == 0 || d.height == 0)
        {
            return PlaceResult::Unsupported;
        }
        size_t at = g_arrays.size();
        for (size_t i = 0; i < g_arrays.size(); ++i)
        {
            const SheetArray& a = g_arrays[i];
            if (a.width == d.width && a.height == d.height && a.format == d.format && a.used < a.capacity)
            {
                at = i;
                break;
            }
        }
        if (at == g_arrays.size())
        {
            if (g_arrays.size() >= kMaxArrays)
            {
                return PlaceResult::Full;
            }
            SheetArray a;
            a.width = d.width;
            a.height = d.height;
            a.format = d.format;
            a.capacity = static_cast<uint32_t>(std::clamp<uint64_t>(kArrayTexels / (uint64_t(d.width) * d.height), 4, 256));
            a.texture = Context::device()->createTexture(nvrhi::TextureDesc().setDimension(nvrhi::TextureDimension::Texture2DArray)
                .setWidth(d.width).setHeight(d.height).setArraySize(a.capacity).setFormat(d.format)
                .setDebugName("ground sheets").setInitialState(nvrhi::ResourceStates::ShaderResource).setKeepInitialState(true));
            if (!a.texture)
            {
                LOG("NVRHI backend: ground: a {}x{} array of {} sheets could not be created", d.width, d.height, a.capacity);
                return PlaceResult::Unsupported;
            }
            LOG("NVRHI backend: ground: sheet array {} ({}x{}, {} slices, format {})", g_arrays.size() + 1, d.width, d.height,
                a.capacity, static_cast<int>(d.format));
            g_arrays.push_back(std::move(a));
        }
        SheetArray& a = g_arrays[at];
        nvrhi::TextureSlice to;
        to.arraySlice = a.used;
        to.width = d.width;
        to.height = d.height;
        nvrhi::TextureSlice from;
        from.width = d.width;
        from.height = d.height;
        Context::commands()->copyTexture(a.texture, to, texture, from);
        group = static_cast<int>(at);
        slice = a.used++;
        return PlaceResult::Ok;
    }

    void resetArrays()
    {
        std::scoped_lock lock(Context::lock());
        for (SheetArray& a : g_arrays)
        {
            a.used = 0;     // the arrays stay, emptied
        }
    }

    nvrhi::ITexture* arrayTexture(int group)
    {
        return group >= 0 && static_cast<size_t>(group) < g_arrays.size() ? g_arrays[static_cast<size_t>(group)].texture.Get() : nullptr;
    }

    std::string arraysSummary()
    {
        std::scoped_lock lock(Context::lock());
        uint32_t sheets = 0;
        for (const SheetArray& a : g_arrays)
        {
            sheets += a.used;
        }
        return Fmt::format("{} arrays / {} sheets", g_arrays.size(), sheets);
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
        nvrhi::ITexture* arrays[2] = {arrayTexture(d.arrays[0]), arrayTexture(d.arrays[1])};
        if (d.arrays[0] >= 0 && !arrays[0])
        {
            return false;
        }
        return dev && mesh && dev->drawGround(mesh->buffer.buffer, d.firstQuad, d.quads, d.scale, d.offsetX, d.offsetY, d.z,
            d.onePass, arrays);
    }
}
