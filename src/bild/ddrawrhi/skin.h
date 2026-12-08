#pragma once
#include "ddraw9/skin.h"

#include <cstdint>

struct IDirect3DDevice7;

// GpuSkin on the NVRHI backend: the same calls as DDraw9::Skin (ddraw9/skin.h), which forwards them here when the device
// is DDrawRhi's. Meshes' bind-pose vertices and their pieces' triangle lists live in shared
// vertex and index arenas; a draw goes through the fixed-function shader's skinning mode (shaders/ff.hlsl) with the bone palette in
// the upload ring.
namespace DDrawRhi::Skin
{
    struct Mesh;
    struct Indices;

    bool available(IDirect3DDevice7* device);
    Mesh* createMesh(IDirect3DDevice7* device, const DDraw9::Skin::Vertex* vertices, uint32_t count);
    void releaseMesh(Mesh* mesh);
    Indices* createIndices(IDirect3DDevice7* device, const WORD* indices, uint32_t count);
    void releaseIndices(Indices* indices);
    bool draw(IDirect3DDevice7* device, Mesh* mesh, Indices* indices, const DDraw9::Skin::Draw& draw);
}
