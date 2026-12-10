#pragma once
#include "ddraw9/d3d9_api.h"
#include "spin_lock.h"

#include <nvrhi/nvrhi.h>

#include <atomic>

#include <cstdint>
#include <string>
#include <unordered_set>

// DirectDraw 7 / Direct3D 7 on NVRHI ([DDraw] Backend=nvrhi, docs/NvrhiRenderer.md stage 3): what the DirectDraw objects,
// surfaces and Direct3D 7 devices share. One NVRHI device (src/bild/rhi) and one command list that records the frame:
// texture uploads, copies and draws go into it in the order the game makes them, and presenting the frame executes it.
// Everything that records holds lock().
//
// Surface formats keep Direct3D 9's names (d9::D3DFORMAT, ddraw9/format.h does the CPU side); on the GPU every plain RGB
// format is BGRA8 (16-bit textures are expanded when uploaded), DXT1-5 are BC1-3.
namespace DDrawRhi
{
    // Logs a DirectDraw / Direct3D 7 feature this backend doesn't implement, once per feature.
    void unsupported(const char* what);

    // The GPU format of a surface format: BGRA8_UNORM for plain RGB, BC1-3 for DXT1-5, the depth formats; UNKNOWN if none.
    nvrhi::Format gpuFormat(d9::D3DFORMAT format);
    bool isDepth(d9::D3DFORMAT format);
    // Converts `width` x `height` pixels of `format` to BGRA8 (alpha 255 where the format has none).
    bool toBgra8(d9::D3DFORMAT format, const DDPIXELFORMAT& pf, const uint8_t* src, int srcPitch, uint32_t width,
        uint32_t height, uint8_t* dst, uint32_t dstPitch);

    namespace Context
    {
        // Creates the device from the settings ([Render] Api, the other API if that one fails) on first call; false if
        // neither works.
        // [Debug] D3DStats counters, logged with the GPU time every second.
        struct Counters
        {
            std::atomic<uint32_t> tempTextures{0}, readBacks{0}, waits{0}, textures{0};
            std::atomic<uint64_t> textureMicros{0};     // spent making the surfaces' textures
            // The render thread's time and the game's wait for it in present (QPC ticks), and the draws it replayed.
            std::atomic<uint64_t> replayTicks{0}, executeTicks{0}, presentTicks{0}, gameWaitTicks{0};
            std::atomic<uint32_t> draws{0};
            std::atomic<uint32_t> splits{0};    // streams' lists executed early (replay)
        };
        Counters& counters();
        bool available();
        // Whether the device was made and works, without making it (available() makes it on first use).
        bool ready();
        const std::string& adapterName();

        RecursiveSpinLock& lock();
        nvrhi::IDevice* device();

        // The calls DDrawRhi makes on a command list. With [Render] AsyncRecording they are recorded (arguments, data and
        // references copied) and replayed into a real command list by the render thread (command_stream.h); without,
        // they go straight to the frame's command list as before.
        struct Stream;
        class Cmd
        {
        public:
            void writeBuffer(nvrhi::IBuffer* buffer, const void* data, size_t bytes, uint64_t offset = 0);
            void writeTexture(nvrhi::ITexture* texture, uint32_t arraySlice, uint32_t mipLevel, const void* data, size_t rowPitch);
            void copyTexture(nvrhi::ITexture* dest, const nvrhi::TextureSlice& destSlice, nvrhi::ITexture* src, const nvrhi::TextureSlice& srcSlice);
            void copyTexture(nvrhi::IStagingTexture* dest, const nvrhi::TextureSlice& destSlice, nvrhi::ITexture* src, const nvrhi::TextureSlice& srcSlice);
            void clearTextureFloat(nvrhi::ITexture* texture, nvrhi::TextureSubresourceSet subresources, const nvrhi::Color& color);
            void clearDepthStencilTexture(nvrhi::ITexture* texture, nvrhi::TextureSubresourceSet subresources, bool clearDepth,
                float depth, bool clearStencil, uint8_t stencil);
            void setGraphicsState(const nvrhi::GraphicsState& state);
            void draw(const nvrhi::DrawArguments& args);
            void drawIndexed(const nvrhi::DrawArguments& args);
            // `drawCount` DrawIndexedIndirectArguments from `offsetBytes` of the state's indirect buffer.
            void drawIndexedIndirect(uint32_t offsetBytes, uint32_t drawCount);
            void setPushConstants(const void* data, size_t bytes);
            // Before a draw that reads `texture` through the bindless table, which NVRHI's state tracking doesn't see: puts
            // it back into the shader-resource state if this list wrote or copied it, or if it is a render target.
            void sample(nvrhi::ITexture* texture);
            // The same for every texture this list wrote or copied: before a draw whose vertices name their textures.
            void sampleMoved();
            void beginTimerQuery(nvrhi::ITimerQuery* query);
            void endTimerQuery(nvrhi::ITimerQuery* query);

            // Context only: where the calls go (a real list, or a stream).
            void bind(nvrhi::ICommandList* direct, Stream* stream)
            {
                m_direct = direct;
                m_stream = stream;
                m_moved.clear();    // a list leaves its textures in their initial states
            }

        private:
            void hold(nvrhi::IResource* resource);
            void moved(nvrhi::ITexture* texture);

            nvrhi::ICommandList* m_direct = nullptr;
            Stream* m_stream = nullptr;
            std::unordered_set<const nvrhi::ITexture*> m_moved;     // out of the shader-resource state (bindless only)
        };

        // The frame's commands, open. Lock held.
        Cmd* commands();
        // The same without drawing what a device holds back first (Device's merged draws: only for that). Lock held.
        Cmd* commandsKeepPending();
        // Draws what a device holds back (merged pretransformed draws): called before anything else is recorded, the
        // frame is executed or shown. One at a time.
        using PendingFn = void (*)();
        void setPendingFlush(PendingFn fn);
        // Draws a device holds over many other draws (the instanced skinned pieces): only before the frame is executed or
        // a texture forgotten, not before every recording.
        void setHeldFlush(PendingFn fn);
        // Counts the command list's openings: volatile constant buffers must be written again in a new one.
        uint32_t epoch();
        // The serial of the submission that takes what is being recorded now, and whether the GPU is done with one. Lock held.
        uint64_t recordingSerial();
        bool serialDone(uint64_t serial);
        // Executes what is recorded; with `wait`, also waits until the GPU is idle (read-backs). Lock held.
        void flush(bool wait);

        // Room in the upload ring: CPU-written memory the GPU reads as vertex and index data for this frame. Lock held.
        struct Upload
        {
            nvrhi::IBuffer* buffer;
            uint32_t offset;
            uint8_t* data;
        };
        // The offset is a multiple of `element` (16 unless given, what the constant blocks need), so a draw can name the
        // data by an element index (base vertex, start index) with the ring bound once at its start.
        bool upload(uint32_t bytes, Upload& out, uint32_t element = 16);
        // The ring's buffer (also a structured buffer of 16-byte elements: the draws' constant blocks).
        nvrhi::IBuffer* uploadRing();

        // A vertex or index buffer the CPU fills once or appends to and the GPU then only reads (ground quads, skinned
        // meshes). With Rhi::directUpload() (unified memory) it lives in CPU-visible memory the GPU reads, mapped for good,
        // and fill() is a memcpy: no staging copy, no copy command. Otherwise it is device-local and fill() records a
        // copy into the frame. Either way a range is written once, before any draw that uses it is recorded, and never
        // again while the GPU may still read it (a direct write is not ordered with the GPU's frames in flight).
        struct FilledBuffer
        {
            nvrhi::BufferHandle buffer;
            uint8_t* mapped = nullptr;      // null: copy through the command list
        };
        // `desc`: size, usage (isVertexBuffer / isIndexBuffer), name and initial state as for the device-local buffer. Lock held.
        FilledBuffer createFilledBuffer(nvrhi::BufferDesc desc);
        void fill(const FilledBuffer& target, const void* data, size_t bytes, uint64_t offset);

        // Values for vertex elements a format lacks, read with a stride of 0 (DDrawRhi::Device's input layouts):
        // normal (0,0,0) at 0, diffuse 0xFFFFFFFF at 12, specular 0 at 16, texture coordinates (0,0,0,0) at 20, bone
        // indices 0 at 36, weights (0,0,0,0) at 40.
        nvrhi::IBuffer* vertexDefaults();
        nvrhi::ITexture* whiteTexture();
        // 1x1, fully transparent: what a streamed texture draws as until it is loaded.
        nvrhi::ITexture* clearTexture();

        // Samplers by Direct3D 7 stage state: address U and V (D3DTADDRESS_*), MAG/MIN filter linear, mip filter.
        // `anisotropy` > 1: anisotropic filtering (all filters linear).
        nvrhi::ISampler* sampler(DWORD addressU, DWORD addressV, bool magLinear, bool minLinear, DWORD mipFilter, DWORD border,
            uint32_t anisotropy = 1);

        // Framebuffers by their color and depth textures (depth may be null), cached until one of them is forgotten.
        nvrhi::IFramebuffer* framebuffer(nvrhi::ITexture* color, nvrhi::ITexture* depth);
        // A texture is going away: caches holding it drop it (framebuffers here, binding sets via the callback).
        void forget(nvrhi::ITexture* texture);
        using ForgetFn = void (*)(nvrhi::ITexture* texture);
        void onForget(ForgetFn fn);
        // Whether the lists note which textures they wrote or copied (Cmd::sample): only for textures drawn through
        // a bindless table, whose states NVRHI doesn't track.
        void trackMovedTextures(bool on);

        // A texture of `width` x `height` to write from the CPU or copy into and then read in the frame (a CPU image drawn
        // onto the render target, a copy within one render target). Kept by size and format and handed out again: making
        // a texture costs D3D12 a wait for the memory to become resident (about half a millisecond), and the game asks
        // for the same few sizes all the time. Usable at once each time: the command list orders the uses (writing it
        // waits for what read it before). Lock held.
        nvrhi::ITexture* scratchTexture(uint32_t width, uint32_t height, nvrhi::Format format);

        // `srcRect` of `src` into `dstRect` of the color target `dst`, stretched (linear or point). Lock held.
        void copy(nvrhi::ITexture* src, const RECT& srcRect, nvrhi::ITexture* dst, const RECT& dstRect, bool linear);
        // [Render] SpriteMips: levels 1.. of `rect` (level 0 texels) of a render-target texture with mips, from level 0.
        void mipDown(nvrhi::ITexture* texture, const RECT& rect);
        // Fills `rect` of `color` (if writeColor) and `depth` (if writeDepth) with one color and one depth. Lock held.
        void fill(nvrhi::ITexture* color, nvrhi::ITexture* depth, const RECT& rect, const float rgba[4], bool writeColor,
            bool writeDepth, float z);

        // SacredBild's own 2D drawing (the ImGui screens, the controller prompts): triangles of `vertices` (uploaded)
        // indexed by `indices` from `firstIndex` on, textured and colored, into `target` with a scissor. Lock held.
        enum class UiVertex
        {
            Rhw,        // 28 bytes: x, y, z, rhw, D3DCOLOR, u, v (Direct3D 9 pixel centers)
            ImGui,      // 20 bytes: x, y, u, v, color 0xAABBGGRR
            Gfx,        // 20 bytes: x, y, u, v, D3DCOLOR (Direct3D 9 pixel centers): bild_gfx.h's draws
        };
        void drawUi(nvrhi::ITexture* target, UiVertex format, bool premultiplied, nvrhi::ITexture* texture, bool linear,
            const Upload& vertices, const Upload& indices, uint32_t firstIndex, uint32_t indexCount, uint32_t baseVertex,
            const RECT& scissor);

        // Drawn over the frame before it is shown, at the frame's size (as the Direct3D 9 backend's overlay draws into
        // its back buffer): `active` says whether there is anything this frame, `draw` draws it into `target`. Lock held
        // during both.
        using OverlayActiveFn = bool (*)();
        using OverlayDrawFn = void (*)(nvrhi::ITexture* target, HWND window);
        void setOverlay(OverlayActiveFn active, OverlayDrawFn draw);

        // The game's window (DirectDraw's cooperative level window): the swap chain goes on it.
        void setWindow(HWND window);
        HWND window();
        // Shows `srcRect` (null: all) of the render target `frame` stretched over the window's client area, and starts
        // the next frame.
        HRESULT present(nvrhi::ITexture* frame, const RECT* srcRect);
    }
}
