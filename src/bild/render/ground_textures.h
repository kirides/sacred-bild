#pragma once

#include <cstdint>
#include <memory>
#include <string>

struct IDirect3DDevice7;
struct IDirectDrawSurface7;

// Where the ground mesh's quads get their textures from. The game's ground textures are 256x256 sheets named by a
// handle; a quad needs the texture coordinates and something the draw can bind or index.
namespace GroundTextures
{
    // A ground texture as the quads use it.
    struct Texture
    {
        // What splits draws: quads of one pass and the same `group` (per stage) share a texture binding. -1: no
        // binding of its own (the game draws such tiles untextured as well).
        int group = -1;
        // Bindless table entry, put into the vertices (0: the white texture).
        uint32_t entry = 0;
        // Scale and offset of the game's cell coordinates into the texture.
        float scaleU = 1, scaleV = 1, offsetU = 0, offsetV = 0;
    };

    enum class Result
    {
        Ok,
        Full,           // start over: the mesh forgets everything and asks again
        Unsupported,    // the mesh can't stand in for the game here: off for the session
    };

    class Source
    {
    public:
        virtual ~Source() = default;
        // The texture for `handle`, loaded and made known on first use. `out` stays valid until reset().
        virtual Result resolve(uint32_t handle, const Texture*& out) = 0;
        // The surface to bind to a stage for quads of `group` (nullptr: unbound).
        virtual IDirectDrawSurface7* surface(int group) const = 0;
        // Forgets every texture; quads built from them are gone too.
        virtual void reset() = 0;
        virtual std::string summary() const = 0;    // for the statistics line
        // The groups are sheet arrays (Ground::Draw::arrays), the coordinates u + 2 * slice.
        virtual bool arrays() const { return false; }
    };

    // Textures copied into pages of 4096x4096 (wrap gutter), one binding per page. Any device.
    std::unique_ptr<Source> makeAtlas();
    // The game's own surfaces named by bindless table entries; a reference is held on each. For devices where
    // DDraw9::Ground::bindless() says so.
    std::unique_ptr<Source> makeBindless(IDirect3DDevice7* device);
    // [Render] GroundArrays: each texture a slice of a texture array of its size and format, any size (texture packs);
    // a group per array. For devices where DDraw9::Ground::arrays() says so.
    std::unique_ptr<Source> makeArrays(IDirect3DDevice7* device);
}
