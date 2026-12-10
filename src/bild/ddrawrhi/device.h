#pragma once
#include "ddraw9/d3d9_api.h"
#include "ddraw9/skin.h"
#include "ddrawrhi/context.h"
#include "ddrawrhi/texture_binding.h"
#include "spin_lock.h"

#include <nvrhi/nvrhi.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

namespace DDrawRhi
{
    class DirectDraw;
    class Surface;

    // Device description reported for every Direct3D 7 device type.
    D3DDEVICEDESC7 deviceDescription(REFCLSID type);

    // IDirect3DDevice7 on NVRHI. The device keeps the Direct3D 7 state the game set (Get* never reach the GPU) and draws
    // with one fixed-function shader pair (shaders/ff.hlsl) that this state drives through two constant buffers; what
    // Direct3D 7 keeps in render states that pipelines bake in (blending, depth, culling, the vertex format, the primitive
    // type) selects a cached graphics pipeline. Vertices and indices go into the frame's upload ring for every draw.
    class Device final : public IDirect3DDevice7
    {
    public:
        static HRESULT create(DirectDraw* ddraw, REFCLSID type, Surface* target, Device** out);
        // The device behind an IDirect3DDevice7 pointer if it is one of these, else null.
        static Device* from(const void* iface);
        // The draws' textures sit in the bindless table (bindless.h).
        bool bindlessTextures() const;

        // GroundMesh's quads (ground.h): `quads` quads of `buffer` from `firstQuad` on, 32-byte DDraw9::Ground::Vertex,
        // drawn with the current state as the game's pretransformed quads at `scale` and `offset` with depth `z`. False
        // (nothing drawn) if the state needs what the ground mode doesn't do.
        bool drawGround(nvrhi::IBuffer* buffer, uint32_t firstQuad, uint32_t quads, float scale, float offsetX,
            float offsetY, float z, bool onePass = false, nvrhi::ITexture* const* arrays = nullptr, int mipAnisotropy = 0);
        // GpuSkin's pieces (skin.h): `vertexCount` DDraw9::Skin::Vertex of `vertices` from `firstVertex` on, the triangle list at `firstIndex`
        // of `indices`, skinned by `draw`'s palette and lit with the current state. False (nothing drawn: the caller
        // skins on the CPU) if the state needs what the skinning mode doesn't do.
        bool drawSkinned(nvrhi::IBuffer* vertices, uint32_t firstVertex, uint32_t vertexCount, nvrhi::IBuffer* indices,
            uint32_t firstIndex, uint32_t indexCount, const DDraw9::Skin::Draw& draw);

        // The world view's own target (world.h): draws go into a color and depth target `scale` times the render
        // target's size until endWorld, which scales it down into the render target.
        // The world view is being drawn (FrameHooks): its 2D art may be filtered ([Render] SpriteFilter).
        void setWorldView(bool on);
        void beginWorld(float scale);
        void endWorld();
        // The render target's texture (null without one).
        nvrhi::ITexture* renderTarget() const;

        // IUnknown
        STDMETHOD(QueryInterface)(REFIID riid, LPVOID* out) override;
        STDMETHOD_(ULONG, AddRef)() override;
        STDMETHOD_(ULONG, Release)() override;

        // IDirect3DDevice7
        STDMETHOD(GetCaps)(LPD3DDEVICEDESC7 desc) override;
        STDMETHOD(EnumTextureFormats)(LPD3DENUMPIXELFORMATSCALLBACK callback, LPVOID context) override;
        STDMETHOD(BeginScene)() override;
        STDMETHOD(EndScene)() override;
        STDMETHOD(GetDirect3D)(LPDIRECT3D7* out) override;
        STDMETHOD(SetRenderTarget)(LPDIRECTDRAWSURFACE7 surface, DWORD flags) override;
        STDMETHOD(GetRenderTarget)(LPDIRECTDRAWSURFACE7* out) override;
        STDMETHOD(Clear)(DWORD count, LPD3DRECT rects, DWORD flags, D3DCOLOR color, D3DVALUE z, DWORD stencil) override;
        STDMETHOD(SetTransform)(D3DTRANSFORMSTATETYPE type, LPD3DMATRIX m) override;
        STDMETHOD(GetTransform)(D3DTRANSFORMSTATETYPE type, LPD3DMATRIX m) override;
        STDMETHOD(SetViewport)(LPD3DVIEWPORT7 vp) override;
        STDMETHOD(MultiplyTransform)(D3DTRANSFORMSTATETYPE type, LPD3DMATRIX m) override;
        STDMETHOD(GetViewport)(LPD3DVIEWPORT7 vp) override;
        STDMETHOD(SetMaterial)(LPD3DMATERIAL7 material) override;
        STDMETHOD(GetMaterial)(LPD3DMATERIAL7 material) override;
        STDMETHOD(SetLight)(DWORD index, LPD3DLIGHT7 light) override;
        STDMETHOD(GetLight)(DWORD index, LPD3DLIGHT7 light) override;
        STDMETHOD(SetRenderState)(D3DRENDERSTATETYPE state, DWORD value) override;
        STDMETHOD(GetRenderState)(D3DRENDERSTATETYPE state, LPDWORD value) override;
        STDMETHOD(BeginStateBlock)() override;
        STDMETHOD(EndStateBlock)(LPDWORD handle) override;
        STDMETHOD(PreLoad)(LPDIRECTDRAWSURFACE7 texture) override;
        STDMETHOD(DrawPrimitive)(D3DPRIMITIVETYPE type, DWORD fvf, LPVOID verts, DWORD count, DWORD flags) override;
        STDMETHOD(DrawIndexedPrimitive)(D3DPRIMITIVETYPE type, DWORD fvf, LPVOID verts, DWORD vertCount, LPWORD indices,
            DWORD indexCount, DWORD flags) override;
        STDMETHOD(SetClipStatus)(LPD3DCLIPSTATUS status) override;
        STDMETHOD(GetClipStatus)(LPD3DCLIPSTATUS status) override;
        STDMETHOD(DrawPrimitiveStrided)(D3DPRIMITIVETYPE type, DWORD fvf, LPD3DDRAWPRIMITIVESTRIDEDDATA data, DWORD count,
            DWORD flags) override;
        STDMETHOD(DrawIndexedPrimitiveStrided)(D3DPRIMITIVETYPE type, DWORD fvf, LPD3DDRAWPRIMITIVESTRIDEDDATA data,
            DWORD vertCount, LPWORD indices, DWORD indexCount, DWORD flags) override;
        STDMETHOD(DrawPrimitiveVB)(D3DPRIMITIVETYPE type, LPDIRECT3DVERTEXBUFFER7 vb, DWORD start, DWORD count, DWORD flags) override;
        STDMETHOD(DrawIndexedPrimitiveVB)(D3DPRIMITIVETYPE type, LPDIRECT3DVERTEXBUFFER7 vb, DWORD start, DWORD vertCount,
            LPWORD indices, DWORD indexCount, DWORD flags) override;
        STDMETHOD(ComputeSphereVisibility)(LPD3DVECTOR centers, LPD3DVALUE radii, DWORD count, DWORD flags, LPDWORD result) override;
        STDMETHOD(GetTexture)(DWORD stage, LPDIRECTDRAWSURFACE7* out) override;
        STDMETHOD(SetTexture)(DWORD stage, LPDIRECTDRAWSURFACE7 texture) override;
        STDMETHOD(GetTextureStageState)(DWORD stage, D3DTEXTURESTAGESTATETYPE type, LPDWORD value) override;
        STDMETHOD(SetTextureStageState)(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value) override;
        STDMETHOD(ValidateDevice)(LPDWORD passes) override;
        STDMETHOD(ApplyStateBlock)(DWORD handle) override;
        STDMETHOD(CaptureStateBlock)(DWORD handle) override;
        STDMETHOD(DeleteStateBlock)(DWORD handle) override;
        STDMETHOD(CreateStateBlock)(D3DSTATEBLOCKTYPE type, LPDWORD handle) override;
        STDMETHOD(Load)(LPDIRECTDRAWSURFACE7 dst, LPPOINT dstPoint, LPDIRECTDRAWSURFACE7 src, LPRECT srcRect, DWORD flags) override;
        STDMETHOD(LightEnable)(DWORD index, BOOL enable) override;
        STDMETHOD(GetLightEnable)(DWORD index, BOOL* enable) override;
        STDMETHOD(SetClipPlane)(DWORD index, D3DVALUE* plane) override;
        STDMETHOD(GetClipPlane)(DWORD index, D3DVALUE* plane) override;
        STDMETHOD(GetInfo)(DWORD id, LPVOID info, DWORD size) override;

    private:
        static constexpr DWORD kRenderStates = 256;
        static constexpr DWORD kStages = 8;
        static constexpr DWORD kStageStates = 32;   // Direct3D 7 types end at 24 (TEXTURETRANSFORMFLAGS)
        static constexpr DWORD kTransforms = 24;    // Direct3D 7 numbering: WORLD 1, VIEW 2, PROJECTION 3, WORLD1-3 4-6, TEXTURE0-7 16-23
        static constexpr DWORD kClipPlanes = 32;
        static constexpr DWORD kShaderStages = 2;   // texture stages the fixed-function shader does

        struct Light
        {
            D3DLIGHT7 light = {};
            bool set = false;
            BOOL enabled = FALSE;
        };

        // Recorded (BeginStateBlock/EndStateBlock) or captured (CreateStateBlock) state, applied through the
        // Set* methods.
        struct StateBlock
        {
            std::vector<std::pair<DWORD, DWORD>> renderStates;
            std::vector<std::array<DWORD, 3>> stageStates;
            std::vector<std::pair<DWORD, Surface*>> textures;   // holds references
            std::vector<std::pair<DWORD, D3DMATRIX>> transforms;
            std::optional<D3DVIEWPORT7> viewport;
            std::optional<D3DMATERIAL7> material;
            std::vector<std::pair<DWORD, D3DLIGHT7>> lights;
            std::vector<std::pair<DWORD, BOOL>> lightEnables;
            std::vector<std::pair<DWORD, std::array<float, 4>>> clipPlanes;
            ~StateBlock();
        };

        // Where the vertices of a draw are: user memory, or a vertex buffer.
        struct VertexSource
        {
            const uint8_t* data;    // the first vertex used
            DWORD fvf;
            UINT stride;
            DWORD count;            // vertices from `data` on
        };

        explicit Device(DirectDraw* ddraw);
        ~Device();

        HRESULT bindTarget(Surface* target);
        void initState();
        void logRenderState(DWORD state, DWORD value);
        void logStageState(DWORD stage, DWORD type, DWORD value);
        // Records a draw: `indices` (null: none) index the vertices of `source`.
        HRESULT draw(D3DPRIMITIVETYPE type, const VertexSource& source, const WORD* indices, DWORD indexCount);
        // Pretransformed triangles with the same pipeline, bindings, target, viewport and constants as the draw before
        // are held back and drawn as one (the interface's quads, the sprites the batcher can't merge): the triangles
        // keep their order, and anything else recorded draws them first (Context::setPendingFlush).
        bool drawMerged(D3DPRIMITIVETYPE type, const VertexSource& source, const WORD* indices, DWORD indexCount);
    public:
        // Draws what this device holds back: the skinned batch and the merged draws (only one is held at a time).
        void flushPending();
    private:
        void flushMerged();
        void flushSkinBatch();
    public:
        // [Render] InstanceSkinned: draws the held skinned pieces (end of the world view, before the frame is executed).
        void flushHeld();
    private:
        // Everything but the buffers and the draw call: textures (uploaded), constants, pipeline, framebuffer, viewport
        // and scissor. False if there is nothing to draw into or the pipeline failed.
        bool setup(DWORD fvf, nvrhi::PrimitiveType prim, nvrhi::GraphicsState& state);
        bool setupState(DWORD fvf, nvrhi::PrimitiveType prim, nvrhi::GraphicsState& state);
        // [Render] TrimSprites: a sprite quad held as its texture's outline; false if it is drawn as it is.
        bool trimSprite(D3DPRIMITIVETYPE type, const VertexSource& source, const WORD* indices, DWORD indexCount);
        // The shader constants from the Direct3D 7 state, when they changed: the vertex block into the upload ring, the
        // pixel state packed for the draw's push constants.
        void updateConstants(DWORD fvf);
        // `data` into the upload ring; `at` is its 16-byte element there.
        static bool writeBlock(const void* data, size_t bytes, uint32_t& at);
        // The push constants of the next draw (the blocks and the packed pixel state). After setup().
        using DrawWords = std::array<uint32_t, 9>;
        DrawWords drawWords() const;
        nvrhi::IGraphicsPipeline* pipeline(DWORD fvf, nvrhi::PrimitiveType type, nvrhi::IFramebuffer* fb);
        // The bound textures and samplers made ready for the next draw (texture_binding.h); with the bindless table also
        // their places, for drawWords().
        nvrhi::IBindingSet* textureBindings();
        TextureBinding::Stages m_stages = {};    // what the last textureBindings() looked at
        // Interleaves strided vertex data into m_scratch in the layout of `fvf`.
        bool gather(DWORD fvf, const D3DDRAWPRIMITIVESTRIDEDDATA& data, DWORD count);
        void capture(StateBlock& block, D3DSTATEBLOCKTYPE type) const;
        void recapture(StateBlock& block) const;
        void apply(const StateBlock& block);
        StateBlock* stateBlock(DWORD handle);
        Surface* depthSurface() const;

        RecursiveSpinLock& m_lock;              // Context::lock(): one command list for the frame
        LONG m_refs = 1;
        DirectDraw* m_ddraw;
        Surface* m_target = nullptr;            // holds a reference
        bool m_inScene = false;

        // Direct3D 7 state as the game set it.
        DWORD m_rs[kRenderStates] = {};
        DWORD m_tss[kStages][kStageStates] = {};
        Surface* m_textures[kStages] = {};      // hold references
        D3DMATRIX m_transforms[kTransforms] = {};
        D3DVIEWPORT7 m_viewport = {};
        D3DMATERIAL7 m_material = {};
        std::vector<Light> m_lights;
        float m_clipPlanes[kClipPlanes][4] = {};
        D3DCLIPSTATUS m_clipStatus = {};

        // Constants are written again when the state they come from changed or a new command list opened.
        bool m_vsDirty = true;
        bool m_psDirty = true;
        uint32_t m_epoch = 0;
        DWORD m_constantsFvf = ~0u;
        float m_ground[4] = {};                 // the ground mode's transform (drawGround)
        const DDraw9::Skin::Draw* m_skin = nullptr;     // the skinned draw being made (drawSkinned)
        // The world view's target while it is drawn (beginWorld .. endWorld), and its scale.
        nvrhi::TextureHandle m_worldColor, m_worldDepth;
        bool m_inWorld = false;
        bool m_worldView = false;
        bool m_psFilter = false;                // the pixel constants were written with the 2D filter
        float m_worldScale = 1.0f;
        // The current blocks in the upload ring (16-byte elements), good for the command list they were written in, and
        // the packed pixel state.
        uint32_t m_vsBase = 0, m_boneBase = 0;
        // The vertex block last written, its size and command list: the same constants again keep m_vsBase (no new block,
        // and the draw words stay equal, so merged draws go on).
        uint32_t m_lastVs[348] = {};
        uint32_t m_lastVsBytes = 0, m_lastVsEpoch = 0;
        uint32_t m_textureFactor = 0, m_alphaState = 0;
        bool m_spriteMips0 = false;
        bool m_spriteArray0 = false;    // stage 0 is a SpriteArrays page: the array pixel shader, clamped     // stage 0 samples an atlas page through its levels (SpriteMips): coverage from level 0
        uint32_t m_stageState[3] = {};
        uint32_t m_textureSlots = 0, m_samplerSlots = 0;    // bindless: the next draw's (setup)
        nvrhi::ITexture* m_groundArrays[2] = {};            // drawGround's sheet arrays for stages 0 and 1 (setup)
        int m_groundMipAnisotropy = 0;                      // > 0: their sampling uses the mips, with this anisotropy
        uint32_t m_paletteId = 0;               // the palette at m_boneBase (0: none)
        uint32_t m_paletteEpoch = 0;
        std::vector<float> m_palette;
        std::vector<uint8_t> m_scratch;
        std::vector<WORD> m_indexScratch;
        // Plain storage that grows without initialising what it adds (drawMerged writes every element it asks for).
        template <class T>
        class PodBuffer
        {
        public:
            size_t size() const { return m_size; }
            const T* data() const { return m_data.get(); }
            void clear() { m_size = 0; }
            T* grow(size_t n)
            {
                if (m_size + n > m_capacity)
                {
                    const size_t capacity = std::max(m_capacity * 2, std::max<size_t>(m_size + n, 4096));
                    std::unique_ptr<T[]> data(new T[capacity]);
                    if (m_size)
                    {
                        std::memcpy(data.get(), m_data.get(), m_size * sizeof(T));
                    }
                    m_data = std::move(data);
                    m_capacity = capacity;
                }
                T* at = m_data.get() + m_size;
                m_size += n;
                return at;
            }
        private:
            std::unique_ptr<T[]> m_data;
            size_t m_size = 0, m_capacity = 0;
        };
        struct Pending
        {
            bool active = false;
            DWORD fvf = 0, stride = 0;
            DrawWords words = {};
            PodBuffer<uint8_t> vertices;
            PodBuffer<WORD> indices;
            nvrhi::GraphicsState state;     // without buffers until drawn
            uint32_t epoch = 0;
            // What the state was made from: while all of it holds, the next draw's state is the same.
            uint32_t stateGen = 0, bindingGen = 0;
            nvrhi::ITexture* textures[kShaderStages] = {};
        };
        Pending m_pending;
        // [Render] BatchSkinned: GpuSkin's pieces held for one indirect draw (drawSkinned, flushSkinBatch).
        struct SkinBatch
        {
            bool active = false;
            nvrhi::GraphicsState state;     // without buffers until drawn
            nvrhi::IBuffer* vertices = nullptr;
            nvrhi::IBuffer* indices = nullptr;
            uint32_t epoch = 0;
            std::vector<nvrhi::DrawIndexedIndirectArguments> args;
            std::vector<DrawWords> words;
        };
        SkinBatch m_skinBatch;
        // [Render] InstanceSkinned: the world view's skinned pieces, held until it is drawn (flushHeld).
        struct Held
        {
            struct Piece
            {
                uint32_t state;             // in `states`
                nvrhi::IBuffer* vertices;
                nvrhi::IBuffer* indices;
                uint32_t firstIndex, indexCount;
                int32_t baseVertex;
                DrawWords words;
            };
            std::vector<nvrhi::GraphicsState> states;   // without buffers
            std::vector<nvrhi::BindingSetHandle> keep;  // the states' binding sets, alive until drawn
            std::vector<Piece> pieces;
            std::vector<uint32_t> order, cmdOrder, cmdHead, remap, fill;
            std::vector<nvrhi::DrawIndexedIndirectArguments> args;
            std::vector<DrawWords> words;
            uint32_t epoch = 0;
        };
        Held m_held;
        // [Render] InstanceSkinned: the depth band of the world's draws in the game's order (setup).
        static constexpr uint32_t kBands = 256;
        uint32_t m_band = 0;
        bool m_bandUsed = false;
        bool m_depthBand = false;
        float m_depthMap[2] = {}, m_lastDepthMap[2] = {};
        // Counts the calls that change what a draw's state is made of (render and stage states, textures, transforms,
        // viewport, material, lights, targets, world view).
        uint32_t m_stateGen = 0;
        // drawMerged's state, made again for every draw: kept, as making one clears about a kilobyte.
        nvrhi::GraphicsState m_mergeState;
        // The other draws' state (freshDrawState), kept for the same reason.
        nvrhi::GraphicsState m_drawState;
        nvrhi::GraphicsState& freshDrawState();
        std::vector<std::unique_ptr<StateBlock>> m_stateBlocks;
        std::unique_ptr<StateBlock> m_recording;
    };
}
