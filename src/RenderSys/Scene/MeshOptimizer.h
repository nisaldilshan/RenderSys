#pragma once
#include <cstdint>
#include <vector>
#include <RenderSys/Scene/Mesh.h>

namespace RenderSys
{

// Makes one indexed triangle list cheaper to draw without changing its surface: merges byte-identical vertices, orders
// the triangles for the GPU's vertex cache and for less overdraw, then orders the vertices by first use and drops
// unused ones. Indices are relative to the given vertices. keepTriangleOrder leaves the triangles in their order, which
// blended surfaces depend on. Returns false, and changes nothing, if the indices are not a valid triangle list.
bool OptimizeTriangleList(std::vector<ModelVertex>& vertices, std::vector<uint32_t>& indices, bool keepTriangleOrder = false);

} // namespace RenderSys
