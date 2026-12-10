#include "ground_textures.h"
#include "diag/d3d_stats.h"
#include "ddraw9/ground.h"
#include "log.h"
#include "sacred/world.h"

#include <ddraw.h>
#include <unordered_map>

namespace GroundTextures
{
    namespace
    {
        using namespace Sacred;
        namespace Ground = DDraw9::Ground;

        // The surface of the game's texture `handle`, as the game's flush looks it up: loads the texture if it isn't.
        IDirectDrawSurface7* gameSurface(uint32_t handle)
        {
            cTextureManager* manager = cTextureManager::instance();
            cTexture* texture = manager ? manager->get(handle) : nullptr;
            return texture ? texture->surface : nullptr;
        }

        // Atlas pages of ground textures: 256x256 sheets with a one-texel gutter (wrap addressing), on a fixed grid.
        constexpr int kAtlasSize = 4096;
        constexpr int kAtlasCell = 258;
        constexpr int kAtlasCellsPerRow = kAtlasSize / kAtlasCell;
        constexpr int kAtlasCells = kAtlasCellsPerRow * kAtlasCellsPerRow;
        constexpr int kMaxPages = 4;

        bool sameFormat(const DDPIXELFORMAT& a, const DDPIXELFORMAT& b)
        {
            return a.dwFlags == b.dwFlags && a.dwRGBBitCount == b.dwRGBBitCount && a.dwRBitMask == b.dwRBitMask &&
                a.dwGBitMask == b.dwGBitMask && a.dwBBitMask == b.dwBBitMask && a.dwRGBAlphaBitMask == b.dwRGBAlphaBitMask;
        }

        class Atlas final : public Source
        {
        public:
            ~Atlas() override
            {
                for (Page& page : m_pages)
                {
                    if (page.surface)
                    {
                        page.surface->Release();
                    }
                }
                if (m_ddraw)
                {
                    m_ddraw->Release();
                }
            }

            Result resolve(uint32_t handle, const Texture*& out) override
            {
                auto it = m_textures.find(handle);
                if (it != m_textures.end())
                {
                    out = &it->second;
                    return Result::Ok;
                }
                Texture texture;
                if (IDirectDrawSurface7* surface = gameSurface(handle))
                {
                    const Result r = copyIn(surface, texture);
                    if (r != Result::Ok)
                    {
                        return r;
                    }
                }
                out = &m_textures.emplace(handle, texture).first->second;
                return Result::Ok;
            }

            IDirectDrawSurface7* surface(int group) const override
            {
                return group >= 0 ? m_pages[group].surface : nullptr;
            }

            void reset() override
            {
                m_textures.clear();
                for (Page& page : m_pages)
                {
                    page.used = 0;     // the pages stay, emptied
                }
            }

            std::string summary() const override
            {
                int pages = 0, cells = 0;
                for (const Page& p : m_pages)
                {
                    pages += p.surface != nullptr;
                    cells += p.used;
                }
                return Fmt::format("atlas {} pages / {} textures", pages, cells);
            }

        private:
            struct Page
            {
                IDirectDrawSurface7* surface = nullptr;
                DDPIXELFORMAT format = {};
                int used = 0;
            };

            Result copyIn(IDirectDrawSurface7* surface, Texture& texture)
            {
                DDSURFACEDESC2 desc = {};
                desc.dwSize = sizeof(desc);
                if (FAILED(surface->GetSurfaceDesc(&desc)))
                {
                    return Result::Unsupported;
                }
                const LONG w = static_cast<LONG>(desc.dwWidth), h = static_cast<LONG>(desc.dwHeight);
                if (w <= 0 || h <= 0 || w > kAtlasCell - 2 || h > kAtlasCell - 2)
                {
                    LOG("Ground mesh: a ground texture is {}x{}, larger than the atlas cells", w, h);
                    return Result::Unsupported;
                }
                Page* page = nullptr;
                for (Page& p : m_pages)
                {
                    if (p.surface && p.used < kAtlasCells && sameFormat(p.format, desc.ddpfPixelFormat))
                    {
                        page = &p;
                        break;
                    }
                }
                if (!page)
                {
                    page = createPage(surface, desc.ddpfPixelFormat);
                }
                if (!page)
                {
                    return Result::Full;
                }
                const int cell = page->used++;
                if (!upload(*page, cell, surface, w, h))
                {
                    return Result::Unsupported;
                }
                const float x = static_cast<float>((cell % kAtlasCellsPerRow) * kAtlasCell + 1);
                const float y = static_cast<float>((cell / kAtlasCellsPerRow) * kAtlasCell + 1);
                texture.group = static_cast<int>(page - m_pages);
                texture.scaleU = static_cast<float>(w) / kAtlasSize;
                texture.scaleV = static_cast<float>(h) / kAtlasSize;
                texture.offsetU = x / kAtlasSize;
                texture.offsetV = y / kAtlasSize;
                return Result::Ok;
            }

            Page* createPage(IDirectDrawSurface7* texture, const DDPIXELFORMAT& format)
            {
                Page* free = nullptr;
                for (Page& page : m_pages)
                {
                    if (!page.surface)
                    {
                        free = &page;
                        break;
                    }
                }
                if (!free)
                {
                    return nullptr;
                }
                if (!m_ddraw)
                {
                    void* dd = nullptr;
                    if (FAILED(texture->GetDDInterface(&dd)) || !dd)
                    {
                        return nullptr;
                    }
                    m_ddraw = static_cast<IDirectDraw7*>(dd);   // holds the reference GetDDInterface added
                }
                DDSURFACEDESC2 desc = {};
                desc.dwSize = sizeof(desc);
                desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
                desc.dwWidth = kAtlasSize;
                desc.dwHeight = kAtlasSize;
                desc.ddpfPixelFormat = format;
                desc.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY;
                IDirectDrawSurface7* surface = nullptr;
                const HRESULT hr = m_ddraw->CreateSurface(&desc, &surface, nullptr);
                if (FAILED(hr) || !surface)
                {
                    LOG("Ground mesh: creating a {}x{} {} bpp atlas page failed ({:08x})", kAtlasSize, kAtlasSize,
                        format.dwRGBBitCount, static_cast<uint32_t>(hr));
                    return nullptr;
                }
                free->surface = surface;
                free->format = format;
                free->used = 0;
                LOG("Ground mesh: atlas page {} ({}x{}, {} bpp); {}", free - m_pages + 1, kAtlasSize, kAtlasSize,
                    format.dwRGBBitCount, D3DStats::memorySummary());
                return free;
            }

            // Copies `texture` into a free cell of `page` with a wrap gutter (as the batcher's atlas does).
            bool upload(Page& page, int cell, IDirectDrawSurface7* texture, LONG w, LONG h)
            {
                const LONG x = (cell % kAtlasCellsPerRow) * kAtlasCell + 1;
                const LONG y = (cell / kAtlasCellsPerRow) * kAtlasCell + 1;
                struct Copy
                {
                    LONG dx, dy, sx, sy, cw, ch;
                };
                const Copy copies[] = {
                    {x - 1, y, w - 1, 0, 1, h}, {x + w, y, 0, 0, 1, h},
                    {x, y - 1, 0, h - 1, w, 1}, {x, y + h, 0, 0, w, 1},
                    {x - 1, y - 1, w - 1, h - 1, 1, 1}, {x + w, y - 1, 0, h - 1, 1, 1},
                    {x - 1, y + h, w - 1, 0, 1, 1}, {x + w, y + h, 0, 0, 1, 1},
                    {x, y, 0, 0, w, h},
                };
                for (const Copy& c : copies)
                {
                    RECT dst = {c.dx, c.dy, c.dx + c.cw, c.dy + c.ch};
                    RECT src = {c.sx, c.sy, c.sx + c.cw, c.sy + c.ch};
                    const HRESULT hr = page.surface->Blt(&dst, texture, &src, DDBLT_WAIT, nullptr);
                    if (FAILED(hr))
                    {
                        LOG("Ground mesh: copying a {}x{} texture into the atlas failed ({:08x})", w, h,
                            static_cast<uint32_t>(hr));
                        return false;
                    }
                }
                D3DStats::count(D3DStats::CAtlasUpload);
                return true;
            }

            Page m_pages[kMaxPages];
            IDirectDraw7* m_ddraw = nullptr;
            std::unordered_map<uint32_t, Texture> m_textures;
        };

        // The quads name the game's textures themselves; a reference on each keeps the texture and its table entry
        // while quads name it. Beyond kMaxHeld the mesh starts over.
        constexpr size_t kMaxHeld = 900;

        class Bindless final : public Source
        {
        public:
            explicit Bindless(IDirect3DDevice7* device) : m_device(device) {}
            ~Bindless() override { reset(); }

            Result resolve(uint32_t handle, const Texture*& out) override
            {
                auto it = m_textures.find(handle);
                if (it != m_textures.end())
                {
                    out = &it->second.texture;
                    return Result::Ok;
                }
                Held held;
                if (IDirectDrawSurface7* surface = gameSurface(handle))
                {
                    if (m_textures.size() >= kMaxHeld)
                    {
                        return Result::Full;
                    }
                    if (!Ground::textureSlot(m_device, surface, held.texture.entry))
                    {
                        return Result::Unsupported;
                    }
                    surface->AddRef();
                    held.surface = surface;
                    m_any = surface;
                }
                out = &m_textures.emplace(handle, held).first->second.texture;
                return Result::Ok;
            }

            // Every stage gets one of the held surfaces: the quads name their textures, the bound one only turns the
            // stage's texturing on.
            IDirectDrawSurface7* surface(int) const override { return m_any; }

            void reset() override
            {
                for (auto& [handle, held] : m_textures)
                {
                    if (held.surface)
                    {
                        held.surface->Release();
                    }
                }
                m_textures.clear();
                m_any = nullptr;
            }

            std::string summary() const override { return Fmt::format("{} textures held", m_textures.size()); }

        private:
            struct Held
            {
                Texture texture;
                IDirectDrawSurface7* surface = nullptr;
            };

            IDirect3DDevice7* m_device;
            std::unordered_map<uint32_t, Held> m_textures;
            IDirectDrawSurface7* m_any = nullptr;
        };
    }

    namespace
    {
        class Arrays final : public Source
        {
        public:
            explicit Arrays(IDirect3DDevice7* device) : m_device(device) {}
            ~Arrays() override
            {
                reset();
            }

            Result resolve(uint32_t handle, const Texture*& out) override
            {
                auto it = m_textures.find(handle);
                if (it != m_textures.end())
                {
                    out = &it->second;
                    return Result::Ok;
                }
                Texture texture;
                if (IDirectDrawSurface7* surface = gameSurface(handle))
                {
                    int group = -1;
                    uint32_t slice = 0;
                    const int r = Ground::placeInArray(m_device, surface, group, slice);
                    if (r == 1)
                    {
                        return Result::Full;
                    }
                    if (r != 0)
                    {
                        return Result::Unsupported;
                    }
                    texture.group = group;
                    texture.offsetU = 2.0f * static_cast<float>(slice);
                    D3DStats::count(D3DStats::CAtlasUpload);
                    if (!m_any)
                    {
                        surface->AddRef();
                        m_any = surface;
                    }
                }
                out = &m_textures.emplace(handle, texture).first->second;
                return Result::Ok;
            }

            // The arrays are bound by the draw (Ground::Draw::arrays); a surface on the stage only turns its texturing on.
            IDirectDrawSurface7* surface(int group) const override { return group >= 0 ? m_any : nullptr; }

            void reset() override
            {
                m_textures.clear();
                Ground::resetArrays(m_device);
                if (m_any)
                {
                    m_any->Release();
                    m_any = nullptr;
                }
            }

            std::string summary() const override { return Ground::arraysSummary(m_device); }
            bool arrays() const override { return true; }

        private:
            IDirect3DDevice7* m_device;
            std::unordered_map<uint32_t, Texture> m_textures;
            IDirectDrawSurface7* m_any = nullptr;
        };
    }

    std::unique_ptr<Source> makeArrays(IDirect3DDevice7* device)
    {
        return std::make_unique<Arrays>(device);
    }

    std::unique_ptr<Source> makeAtlas()
    {
        return std::make_unique<Atlas>();
    }

    std::unique_ptr<Source> makeBindless(IDirect3DDevice7* device)
    {
        return std::make_unique<Bindless>(device);
    }
}
