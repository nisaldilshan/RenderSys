#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include <RenderSys/Scene/Mesh.h>

namespace RenderSys
{

// Calculates the tangents of the indexed triangle list that starts at indices[firstIndex], with the MikkTSpace algorithm
// that glTF 2.0 names for meshes without tangents. Reads pos, normal and uv0, and stores the handedness in tangent.w as
// glTF does.
// Triangles that share a vertex can need different tangents there, for example where the UVs are mirrored. The first one
// keeps the vertex. For the others, copies of it are appended to vertices and the indices point to them; copiedFrom, if
// given, receives the vertex that each appended one copies.
// A vertex whose UVs give no direction gets a zero tangent, which the shaders light with the vertex normal.
// Returns false, and changes nothing, if the indices are not a valid triangle list.
bool GenerateTangents(std::vector<ModelVertex>& vertices, std::vector<uint32_t>& indices, size_t firstIndex = 0,
                      std::vector<uint32_t>* copiedFrom = nullptr);

} // namespace RenderSys
