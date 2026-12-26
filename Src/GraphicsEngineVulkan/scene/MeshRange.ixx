module;

#include <cstddef>
#include <span>
#include <vector>

export module kataglyphis.vulkan.mesh_range;

import kataglyphis.vulkan.vertex;

export namespace Kataglyphis {

/// Indices or material ids that another array holds. A pointer and a count, as a std::span<const unsigned int> member
/// crashed GCC 16.2 in GltfLoader.cpp (an ICE).
struct IndexView
{
    const unsigned int *data = nullptr;
    std::size_t size = 0;

    [[nodiscard]] std::span<const unsigned int> span() const { return { data, size }; }
};

/// One sub-mesh's slice of GltfLoader's flat vertex/index/material arrays: one
/// per glTF primitive or OBJ material, so uploadParsed builds one Mesh per range.
struct MeshRange
{
    std::size_t vertexBase;
    std::size_t vertexCount;
    std::size_t indexStart;
    std::size_t indexCount;
    std::size_t triStart;
    std::size_t triCount;
    // glTF material.doubleSided for this range's material; uploadParsed forwards
    // it to add_new_mesh so the raster pass can disable back-face culling for
    // this mesh only. false for single-sided / absent material and for OBJ.
    bool doubleSided = false;
    // alphaMode BLEND (OBJ: d below 1 or Tr above 0) for this range's material, forwarded like doubleSided.
    bool alphaBlended = false;
    // The loader's instances the mesh is drawn at; a count of 0 is one draw of vertices that lie in the model's space.
    std::size_t firstInstance = 0;
    std::size_t instanceCount = 0;
    // The loader's levels of detail of the mesh, fine to coarse.
    std::size_t firstLevel = 0;
    std::size_t levelCount = 0;
};

/// One level of detail of a MeshRange: its slices of the loader's level arrays, whose indices count from its own first
/// vertex.
struct MeshLevelRange
{
    std::size_t vertexBase;
    std::size_t vertexCount;
    std::size_t indexStart;
    std::size_t indexCount;
    std::size_t triStart;
    std::size_t triCount;
    // How far it strays from the whole mesh, in the units of the mesh's vertices.
    float error = 0.0F;
};

/// The loader's levels of detail, which MeshRange::firstLevel counts in, and the arrays they slice.
struct MeshLevelArrays
{
    std::span<const Vertex> vertices;
    IndexView indices;
    IndexView materialIndex;
    std::vector<MeshLevelRange> ranges;
};

/// Whether `range`, a mesh's or a level's, lies within flat arrays of these lengths; the upload gives a mesh that does
/// not no triangles, and leaves such a level out.
template<typename Range>
bool meshRangeFits(const Range &range, std::size_t vertexCount, std::size_t indexCount, std::size_t triCount)
{
    return range.vertexBase <= vertexCount && range.vertexCount <= vertexCount - range.vertexBase
           && range.indexStart <= indexCount && range.indexCount <= indexCount - range.indexStart
           && range.triStart <= triCount && range.triCount <= triCount - range.triStart;
}

/// Writes each of `indices` minus `firstVertex` to `out`, up to the shorter of the two: the upload's re-base.
void rebaseIndices(std::span<const unsigned int> indices, unsigned int firstVertex, std::span<unsigned int> out)
{
    for (std::size_t i = 0; i < indices.size() && i < out.size(); ++i) { out[i] = indices[i] - firstVertex; }
}

}// namespace Kataglyphis
