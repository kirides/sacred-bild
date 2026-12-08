#pragma once

// [Render] TextureStreaming: sacred.exe's cTextureLoader::load replaced for its pak textures. It makes the surface as the
// game would and hands the entry to DDrawRhi::TextureStream (ddrawrhi/texture_stream.h).
namespace TextureLoader
{
    void install();
}
