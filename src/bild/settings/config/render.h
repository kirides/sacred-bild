#pragma once

// [Render] in SacredBild.ini (read by config.cpp).
namespace Config
{
    struct Render
    {
        // Texture memory the game may keep loaded, in MB; 0 = max(game's own value, 256). A zoomed-out view at a
        // high resolution shows far more different ground textures than the original 1024x768.
        int textureBudgetMB = 0;

        // World view draws: merge consecutive draws that end up with the same device state into one call.
        bool batch = true;
        // Batched draws skip Direct3D 7's software clipping of pretransformed vertices; the GPU clips them.
        bool batchNoClip = true;
        // Batched draws go through vertex buffers instead of user memory (saves copies in the runtime and driver).
        bool batchVertexBuffer = true;
        // 3D models (characters and their shadows) go through the batcher too: vertex buffers, merged where possible.
        bool batchModels = true;
        // The ground's quad batcher hands its textures and quads to the batcher in one call instead of three device calls.
        bool batchGround = true;
        // The sprite batcher (water tiles, objects) hands its texture and quads to the batcher in one call instead of
        // two device calls per flush.
        bool batchSprites = true;
        // The ground's tiles kept in vertex buffers per sector (built once as they come into view) and drawn by a vertex
        // shader in a few draws per frame, instead of the game rebuilding and drawing every tile and blend layer each
        // frame (Direct3D 9 backend only).
        bool groundMesh = true;
        // Characters skinned in a vertex shader instead of by Granny on the CPU (Direct3D 9 backend only).
        bool gpuSkinning = true;
        // SMAA antialiasing of the world view, before the UI is drawn (Direct3D 9 backend only): 0 off, 1 low,
        // 2 medium, 3 high (SMAA's presets).
        int smaa = 0;
        // [DDraw] Backend=nvrhi: the world view drawn into a target of its own this many times the frame's size, then
        // scaled down into the frame before the interface (supersampling: smoother edges, sharper textures at a cost).
        // 1 = straight into the frame, as the other backends.
        float worldScale = 1.0f;
        // [DDraw] Backend=nvrhi: SacredBild draws the draw lists' static objects (buildings, trees, props) itself
        // instead of the game's code for them (render/world_statics.h).
        bool takeOverStatics = true;
        // [DDraw] Backend=nvrhi: Sacred Gear's UI draws with SacredBild's renderer directly (core/bild_gfx.h) instead
        // of Direct3D 7 calls through the device proxy.
        bool gearGfx = true;
        // [DDraw] Backend=nvrhi: particles (lit quads with lighting off, a world matrix each) moved into world space on
        // the CPU and merged into the model batch: one draw per effect instead of one per particle.
        bool batchParticles = true;
        // [DDraw] Backend=nvrhi: pretransformed draws with the same state as the one before are drawn as one (the
        // interface's quads and what the batcher leaves).
        bool mergeDraws = true;
        // [DDraw] Backend=nvrhi with the bindless table: consecutive GPU-skinned pieces with the same pipeline, target and
        // buffers are drawn by one indirect call, each piece's constants in an instance stream.
        bool batchSkinned = true;
        // ... and with this, the world view's skinned pieces are held until the world is drawn and the same piece of all
        // characters drawn by one instanced command: fewer GPU commands. The depth buffer keeps the game's order (Device::setup).
        bool instanceSkinned = false;
        // [DDraw] Backend=nvrhi: the draws' textures sit in one table the shader indexes, so a texture change binds nothing
        // (where the GPU can; else, or turned off, every texture pair has a binding set).
        bool bindless = true;
        // [DDraw] Backend=nvrhi: the game's pak textures load on SacredBild's own threads, into one GPU texture each
        // (ddrawrhi/texture_stream.h).
        bool textureStreaming = true;
        // [DDraw] Backend=nvrhi: the GPU pipelines kept between runs (SacredBild-pipelines-<api>.bin next to the game;
        // discarded when SacredBild, the GPU or its driver changed).
        bool pipelineCache = true;
        // [DDraw] Backend=nvrhi: textures placed in shared memory blocks (D3D12 / Vulkan Memory Allocator); making one costs
        // no memory allocation (and on D3D12 no residency wait) of its own (loading, textures streamed in while playing).
        bool placedResources = true;
        // [DDraw] Backend=nvrhi: buffers the CPU fills once (ground quads, skinned meshes) written straight into
        // CPU-visible memory the GPU reads, without a staging copy: 0 never, 1 on unified memory only (integrated GPUs),
        // 2 always (testing).
        int directUpload = 1;
        // Vulkan: the upload ring (CPU-writable buffers) in device-local, host-visible memory where the GPU has some: 0 never,
        // 1 on unified-memory GPUs only, 2 always.
        int vulkanUploadLocal = 0;
        // Vulkan extras (Rhi::Settings::VulkanOptions), each used only where the GPU has the extension.
        bool vkPresentPacing = false;
        bool vkLowLatency = false;
        int vkPresentMode = 0;
        bool vkSwapchainMaintenance = false;
        bool vkFullScreenExclusive = false;
        // [DDraw] Backend=nvrhi: the game's threads only record their draws, copies and clears (arguments and data copied);
        // the render thread makes the NVRHI calls from them (state tracking, descriptors, the driver) and presents.
        bool asyncRecording = true;
        // [DDraw] Backend=nvrhi: the render thread shows the game's frame straight from its render target, without
        // copying it into a texture of its own first (a full-screen pass less per frame). With the overlay on (controller
        // prompts, the ImGui overlay) the copy stays.
        bool directPresent = true;
        // [DDraw] Backend=nvrhi: the world's point-sampled 2D art (ground tiles, sprites) magnified with an edge-directed
        // filter in the manner of xBR (smooth diagonals instead of stair steps when zoomed in). Off: point sampling.
        bool spriteFilter = false;
        // [DDraw] Backend=nvrhi: the world's sprites drawn as their texture's outline (a stack of a few rectangles
        // around the texels that aren't fully transparent) instead of the whole quad: the same picture, about half the
        // blended pixels.
        bool trimSprites = false;
        // [Render] GroundBindless: GroundMesh's quads name their textures in the bindless table instead of sampling atlas
        // pages. Off: on a Radeon 680M the bindless ground took twice the GPU time (1.1 vs 0.55 ms a frame, 1600x900).
        bool groundBindless = false;
        // [Render] GroundOnePass: NVRHI backend, atlas pages: a tile's base texture and blend layers drawn as one quad, the
        // layers blended in the shader instead of one more quad over the tile each.
        bool groundOnePass = true;
        bool groundArrays = true;
        bool groundMips = true;
        // [Render] GroundCompression: with GroundMips, the ground's sheet arrays are block compressed on the CPU as the
        // sheets come in: BC1 for sheets without graded alpha (a quarter of BGRA8), BC2 for the others (half).
        bool groundCompression = false;
        int groundAnisotropy = 4;
        bool spriteMips = false;
        // [Render] SpriteArrays: with SpriteMips, the sprite pieces go to an array of 64x64 slices (one each, the rest of
        // the slice repeating its edges) instead of cells with borders on 4096x4096 pages: the array grows with the
        // pieces drawn instead of a page at a time, filled from the CPU (no GPU copy of the sheet needed).
        bool spriteArrays = false;
        // Filtering of the game world's textures: 0 the game's own point sampling, 1 sharp bilinear (crisp texels, soft
        // edges; Direct3D 9 backend, point sampling elsewhere), 2 bilinear (smoother when zoomed in). The interface
        // follows [UI] LinearFilter.
        int textureFilter = 0;
        // Texture filter value the proxy hands the Direct3D 9 backend for "sharp bilinear" (outside Direct3D 7's range).
        static constexpr unsigned long sharpFilter = 0x100;
        // Skeletons not drawn in the last frames are posed every Nth frame instead of every frame (1 = every frame).
        int offscreenPoses = 4;
        // GrannyAdvanceTime runs on a worker thread, overlapping the start of the frame.
        bool asyncAnimation = true;
        // With AsyncAnimation and a frame cap (FpsLimit or VSync): the frame's animation advance starts after the frame's
        // interface instead of the start of the next frame, so it runs while the frame waits for its cap and the next
        // frame's models don't wait for it (poses one frame behind the game's clock).
        bool animationAhead = true;
        // With AnimationThreads > 1: the skeletons posed on those threads too, grouped by their root skeleton.
        bool parallelPosing = true;
        // Threads that sample Granny's animation controls (split by skeleton); 1 = Granny's own walk, 0 = automatic.
        int animationThreads = 0;
        // Hash index in front of the map data's record caches (std::map lookups per tile and object).
        bool recordIndex = true;
        // The sound system's lock as a user-mode lock instead of a kernel mutex (two system calls per sound command).
        bool soundLock = true;
        // Faster replacements for the game's x87 math (float -> integer conversion, the teleporter ripple's sin/cos).
        bool fastMath = true;
        // SSE2 versions of granny.dll's bone name search, bone transforms and skinning matrices (perf/granny_math.h).
        bool grannySimd = true;
        // The game's zlib uncompress (the textures and maps it unpacks while new areas stream in) through libdeflate,
        // a few times faster with the same output; anything libdeflate refuses goes to the game's zlib as before.
        bool fastInflate = true;
        // Small reads of the files the game opens read-only (map data while new areas stream in) from 64 KB blocks in
        // memory instead of a seek and a read system call each (perf/read_cache.h).
        bool readCache = true;
        // Read the game's pak files and music once in the background so the game's reads during play come from
        // Windows' file cache instead of the drive (~8 ms each from an idle SSD, on the render thread).
        bool warmFileCache = true;
        // Copy small textures into shared pages so draws with different textures can be merged as well.
        bool atlas = true;
        int atlasPageSize = 8192;       // texels per side, clamped to the device limit
        int atlasPages = 2;             // at most this many pages per texture format
        int atlasMaxTextureSize = 512;  // larger textures are used directly
    };
    inline Render render;
}
