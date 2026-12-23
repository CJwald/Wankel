#pragma once

#include "Wankel/Renderer/Renderer.h" // Material
#include "Wankel/Renderer/TerrainMaterial.h"

#include <vector>
#include <glm/glm.hpp>
#include <memory>

namespace Wankel {

class VertexArray;
class VertexBuffer;
class IndexBuffer;

struct Vertex {
    glm::vec3 Position {0.0f};
    glm::vec4 Color {1.0f};
    // Appended (not inserted between Position/Color) so existing 2-element
    // aggregate-init call sites (e.g. Geometry::CubeVertices) keep compiling
    // unchanged and just pick up this default via C++ aggregate-init rules.
    glm::vec3 Normal {0.0f, 1.0f, 0.0f};
    TerrainMaterialWeights MaterialWeights {}; // terrain only - see TerrainMaterialWeights
    uint16_t SurfaceId = 0; // opaque per-vertex id (e.g. a game's block id); reaches shaders at kSurfaceIdLocation
};

// Vertex attribute location of SurfaceId (a `uint`) in quantized meshes and the chunk pools. Meshes without it
// read 0 (Renderer::Init sets that generic value).
inline constexpr unsigned int kSurfaceIdLocation = 14;

// Vertex plus ColorOther, for the CPU voxel color split-sharpness path - see SplitQuantizedVertex
// in QuantizedVertex.h for the full rationale. Only marching-cubes terrain meshers ever produce
// these; every other Vertex-producing code path (PLY/glTF loaders, procedural geometry) is
// unaffected.
struct SplitVertex {
    glm::vec3 Position {0.0f};
    glm::vec4 Color {1.0f};
    glm::vec3 Normal {0.0f, 1.0f, 0.0f};
    glm::vec4 ColorOther {1.0f};
    TerrainMaterialWeights MaterialWeights {};
    TerrainMaterialWeights MaterialWeightsOther {}; // same "flat trick" as ColorOther
    uint16_t SurfaceId = 0;                         // see Vertex::SurfaceId
};

class Mesh {
public:
    Mesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices);

    // Quantizes vertex positions to 16 bits/axis (normalized against quantizeMin/quantizeMax)
    // instead of a full float vec3 - used for voxel terrain chunks. The range must be supplied
    // externally (e.g. a chunk's known [0, ChunkDim*VoxelSize] extent) rather than computed from
    // this mesh's own vertex data: two adjacent chunks share exactly-matching boundary vertices
    // (guaranteed bit-identical in float space by the density-field apron overlap) that must
    // quantize to the SAME integers on both sides, which only holds if every chunk quantizes
    // against the same fixed range - each chunk's own tight vertex AABB would generally differ
    // from its neighbor's (their triangulated surfaces don't usually span the same sub-volume
    // even though they must agree exactly at the shared boundary), reintroducing seam cracks.
    Mesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices, const glm::vec3& quantizeMin,
         const glm::vec3& quantizeMax);

    ~Mesh();

    Mesh(Mesh&&) noexcept;
    Mesh& operator=(Mesh&&) noexcept;

    // Respecifies this mesh's GPU buffers in place (same VAO/VBO/IBO GL objects) instead of
    // building a new Mesh - lets a caller (e.g. VoxelWorld's chunk-mesh pool) reuse a retired
    // Mesh's GL objects for entirely new geometry, avoiding a destroy+recreate cycle. Only valid
    // to call on a Mesh originally built via the quantizing constructor above - reusing this on a
    // Mesh built via the plain constructor would leave its VAO's attribute layout (float position,
    // differently typed) mismatched with the quantized data this writes.
    void UpdateData(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices,
                    const glm::vec3& quantizeMin, const glm::vec3& quantizeMax);

    void Bind() const;

    uint32_t GetIndexCount() const;
    // Axis-aligned bounds of the vertex positions as given (before any quantizing); zero for an empty mesh.
    glm::vec3 GetBoundsMin() const;
    glm::vec3 GetBoundsMax() const;
    // Half the bounds' diagonal around their centre: a sphere holding every vertex.
    glm::vec3 GetBoundsCenter() const { return (m_BoundsMin + m_BoundsMax) * 0.5f; }
    float GetBoundsRadius() const { return glm::length(m_BoundsMax - m_BoundsMin) * 0.5f; }
    std::unique_ptr<Mesh> CreateMirrored(bool mirrorX, bool mirrorY, bool mirrorZ) const;

    // Renderer::Submit/SubmitInstanced fold these into the model matrix so a quantized position
    // (already unpacked to [0,1] by GL's normalized-attribute read) lands back at its true local
    // value with no vertex shader changes needed - identity ({0,0,0}/{1,1,1}) for the plain ctor.
    glm::vec3 GetQuantizeMin() const { return m_QuantizeMin; }
    glm::vec3 GetQuantizeExtent() const { return m_QuantizeExtent; }

    // The material this mesh was authored with (e.g. a .glb's PBR factors) - MeshLoader populates
    // this at import time. Left at Material{}'s own default for formats with no material concept
    // (.ply, procedural geometry). A per-entity Material component (see RenderComponents.h) can
    // still override this at the ECS level; this is just the mesh's own default look.
    Material DefaultMaterial;

private:
    std::vector<Vertex> m_Vertices;
    std::vector<uint32_t> m_Indices;
    std::unique_ptr<VertexArray> m_VertexArray;
    std::unique_ptr<VertexBuffer> m_VertexBuffer;
    std::unique_ptr<IndexBuffer> m_IndexBuffer;
    uint32_t m_IndexCount = 0;

    glm::vec3 m_QuantizeMin {0.0f};
    glm::vec3 m_QuantizeExtent {1.0f};
    glm::vec3 m_BoundsMin {0.0f}; // cached from m_Vertices, which never change except through UpdateData
    glm::vec3 m_BoundsMax {0.0f};

    void ComputeBounds();
};

} // namespace Wankel
