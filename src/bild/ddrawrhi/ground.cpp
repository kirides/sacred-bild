// GroundMesh's buffers and draws on the NVRHI backend (ground.h).
#include "ddrawrhi/ground.h"
#include "ddrawrhi/bindless.h"
#include "ddrawrhi/bc_encode.h"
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
            uint32_t mips = 1;
            uint32_t used = 0, capacity = 0;
            uint32_t maxCapacity = 0;   // grown by doubling up to this (made small: most saves use a few dozen sheets)
        };
        constexpr uint32_t kFirstSlices = 32;
        uint32_t g_bc1Sheets = 0, g_bc2Sheets = 0;     // GroundCompression, for the summary

        bool bcSupported()
        {
            static const bool ok = [] {
                const auto need = nvrhi::FormatSupport::Texture | nvrhi::FormatSupport::ShaderSample;
                const bool yes = (Context::device()->queryFormatSupport(nvrhi::Format::BC1_UNORM) & need) == need &&
                    (Context::device()->queryFormatSupport(nvrhi::Format::BC2_UNORM) & need) == need;
                LOG("NVRHI backend: ground: {}", yes ? "sheets block compressed (BC1/BC2)" : "no BC1/BC2 sampling, sheets stay BGRA8");
                return yes;
            }();
            return ok;
        }
        constexpr size_t kMaxArrays = 16;
        constexpr uint64_t kArrayTexels = 16ull << 20;
        std::vector<SheetArray> g_arrays;      // Context lock

        uint32_t mipCount(uint32_t w, uint32_t h)
        {
            uint32_t n = 1;
            while ((w | h) > 1)
            {
                w = std::max(1u, w >> 1);
                h = std::max(1u, h >> 1);
                ++n;
            }
            return n;
        }

        // [Render] GroundMips: the next level of a BGRA8 image, 2x2 boxes weighted by alpha (a transparent texel's color,
        // often black, doesn't darken the edge of what is opaque next to it; the blend masks' alpha stays a plain mean).
        void halve(const uint8_t* src, uint32_t w, uint32_t h, std::vector<uint8_t>& dst, uint32_t& dw, uint32_t& dh)
        {
            dw = std::max(1u, w >> 1);
            dh = std::max(1u, h >> 1);
            dst.resize(size_t(dw) * dh * 4);
            for (uint32_t y = 0; y < dh; ++y)
            {
                for (uint32_t x = 0; x < dw; ++x)
                {
                    uint32_t c[3] = {}, plain[3] = {}, a = 0;
                    for (uint32_t j = 0; j < 2; ++j)
                    {
                        for (uint32_t i = 0; i < 2; ++i)
                        {
                            const uint8_t* p = src + (size_t(std::min(y * 2 + j, h - 1)) * w + std::min(x * 2 + i, w - 1)) * 4;
                            for (int k = 0; k < 3; ++k)
                            {
                                c[k] += p[k] * uint32_t(p[3]);
                                plain[k] += p[k];
                            }
                            a += p[3];
                        }
                    }
                    uint8_t* q = &dst[(size_t(y) * dw + x) * 4];
                    for (int k = 0; k < 3; ++k)
                    {
                        q[k] = static_cast<uint8_t>(a ? (c[k] + a / 2) / a : (plain[k] + 2) / 4);
                    }
                    q[3] = static_cast<uint8_t>((a + 2) / 4);
                }
            }
        }
    }

    PlaceResult placeInArray(IDirect3DDevice7* device, IDirectDrawSurface7* surface, int& group, uint32_t& slice)
    {
        Surface* s = Surface::from(surface);
        if (!Device::from(device) || !s || s->kind() != Surface::Kind::Texture)
        {
            return PlaceResult::Unsupported;
        }
        s->finishLoading();
        // GroundMips: the levels are made here from the pixels (BGRA8 arrays with mip chains); a texture whose pixels
        // can't be read goes into an array without.
        thread_local std::vector<uint8_t> pixels, next;
        const bool mips = Config::render.groundMips && s->readBgra8(pixels);
        std::scoped_lock lock(Context::lock());
        // With mips the sheet's own GPU texture isn't needed (nor made, for a streamed one): its loaded pixels go.
        nvrhi::ITexture* texture = mips ? nullptr : s->texture();
        if (!mips && (!texture || texture == Context::clearTexture()))
        {
            return PlaceResult::Unsupported;
        }
        nvrhi::TextureDesc d = texture ? texture->getDesc() : nvrhi::TextureDesc().setWidth(s->width()).setHeight(s->height())
            .setFormat(nvrhi::Format::BGRA8_UNORM);
        // GroundCompression: BC1 without graded alpha, else BC2 (sizes a multiple of 4, and the device samples them).
        nvrhi::Format arrayFormat = nvrhi::Format::BGRA8_UNORM;
        bool binary = false;
        if (mips && Config::render.groundCompression && d.width % 4 == 0 && d.height % 4 == 0 && bcSupported())
        {
            const Bc::Alpha alpha = Bc::classify(pixels.data(), d.width * d.height);
            arrayFormat = alpha == Bc::Alpha::Graded ? nvrhi::Format::BC2_UNORM : nvrhi::Format::BC1_UNORM;
            binary = alpha == Bc::Alpha::Binary;
            ++(alpha == Bc::Alpha::Graded ? g_bc2Sheets : g_bc1Sheets);
        }
        if (mips)
        {
            s->releaseStreamPixels();
        }
        if (d.dimension != nvrhi::TextureDimension::Texture2D || d.width == 0 || d.height == 0)
        {
            return PlaceResult::Unsupported;
        }
        size_t at = g_arrays.size();
        for (size_t i = 0; i < g_arrays.size(); ++i)
        {
            SheetArray& a = g_arrays[i];
            if (a.width == d.width && a.height == d.height && (mips ? a.mips > 1 && a.format == arrayFormat : a.mips == 1 && a.format == d.format) &&
                a.used == a.capacity && a.capacity < a.maxCapacity)
            {
                // Full but may grow: twice the slices, the ones there are copied over.
                const uint32_t grown = std::min(a.capacity * 2, a.maxCapacity);
                nvrhi::TextureHandle bigger = Context::device()->createTexture(nvrhi::TextureDesc()
                    .setDimension(nvrhi::TextureDimension::Texture2DArray).setWidth(a.width).setHeight(a.height).setArraySize(grown)
                    .setFormat(a.format).setMipLevels(a.mips).setDebugName("ground sheets").setInitialState(nvrhi::ResourceStates::ShaderResource)
                    .setKeepInitialState(true));
                if (bigger)
                {
                    for (uint32_t slice = 0; slice < a.used; ++slice)
                    {
                        for (uint32_t level = 0; level < a.mips; ++level)
                        {
                            nvrhi::TextureSlice t;
                            t.arraySlice = slice;
                            t.mipLevel = level;
                            Context::commands()->copyTexture(bigger, t, a.texture, t);
                        }
                    }
                    Context::forget(a.texture);
                    a.texture = std::move(bigger);
                    a.capacity = grown;
                    LOG("NVRHI backend: ground: sheet array {} grown to {} slices", i + 1, grown);
                }
            }
            if (a.width == d.width && a.height == d.height && (mips ? a.mips > 1 && a.format == arrayFormat : a.mips == 1 && a.format == d.format) &&
                a.used < a.capacity)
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
            a.format = mips ? arrayFormat : d.format;
            a.mips = mips ? mipCount(d.width, d.height) : 1;
            if (arrayFormat != nvrhi::Format::BGRA8_UNORM)
            {
                // Block compressed: levels down to 4x4 only (copies of smaller ones aren't whole blocks).
                a.mips = std::max(1u, mipCount(d.width / 4, d.height / 4));
            }
            a.maxCapacity = static_cast<uint32_t>(std::clamp<uint64_t>(kArrayTexels / (uint64_t(d.width) * d.height), 4, 256));
            a.capacity = std::min(a.maxCapacity, kFirstSlices);
            a.texture = Context::device()->createTexture(nvrhi::TextureDesc().setDimension(nvrhi::TextureDimension::Texture2DArray)
                .setWidth(d.width).setHeight(d.height).setArraySize(a.capacity).setFormat(a.format).setMipLevels(a.mips)
                .setDebugName("ground sheets").setInitialState(nvrhi::ResourceStates::ShaderResource).setKeepInitialState(true));
            if (!a.texture)
            {
                LOG("NVRHI backend: ground: a {}x{} array of {} sheets could not be created", d.width, d.height, a.capacity);
                return PlaceResult::Unsupported;
            }
            LOG("NVRHI backend: ground: sheet array {} ({}x{}, {} slices, format {}, {} mip levels)", g_arrays.size() + 1,
                d.width, d.height, a.capacity, static_cast<int>(a.format), a.mips);
            g_arrays.push_back(std::move(a));
        }
        SheetArray& a = g_arrays[at];
        if (a.mips > 1)
        {
            uint32_t w = d.width, h = d.height;
            thread_local std::vector<uint8_t> blocks;
            const auto write = [&](uint32_t level) {
                if (a.format == nvrhi::Format::BGRA8_UNORM)
                {
                    Context::commands()->writeTexture(a.texture, a.used, level, pixels.data(), size_t(w) * 4);
                    return;
                }
                const bool bc2 = a.format == nvrhi::Format::BC2_UNORM;
                const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4, bytes = bc2 ? 16 : 8;
                blocks.resize(size_t(bw) * bh * bytes);
                if (bc2)
                {
                    Bc::encodeBc2(pixels.data(), w, h, blocks.data());
                }
                else
                {
                    Bc::encodeBc1(pixels.data(), w, h, blocks.data(), binary);
                }
                Context::commands()->writeTexture(a.texture, a.used, level, blocks.data(), size_t(bw) * bytes);
            };
            write(0);
            for (uint32_t level = 1; level < a.mips; ++level)
            {
                uint32_t nw = 0, nh = 0;
                halve(pixels.data(), w, h, next, nw, nh);
                pixels.swap(next);
                w = nw;
                h = nh;
                write(level);
            }
            group = static_cast<int>(at);
            slice = a.used++;
            return PlaceResult::Ok;
        }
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

    bool arrayMips(int group)
    {
        return group >= 0 && static_cast<size_t>(group) < g_arrays.size() && g_arrays[static_cast<size_t>(group)].mips > 1;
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
        return g_bc1Sheets + g_bc2Sheets ? Fmt::format("{} arrays / {} sheets ({} BC1, {} BC2)", g_arrays.size(), sheets, g_bc1Sheets, g_bc2Sheets)
            : Fmt::format("{} arrays / {} sheets", g_arrays.size(), sheets);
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
            d.onePass, arrays, arrayMips(d.arrays[0]) || arrayMips(d.arrays[1]) ? std::max(1, Config::render.groundAnisotropy) : 0);
    }
}
