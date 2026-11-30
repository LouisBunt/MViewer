/*----------------------------------------------------------------------*\
| This file is part of WoW Model Viewer                                  |
|                                                                        |
| WoW Model Viewer is free software: you can redistribute it and/or      |
| modify it under the terms of the GNU General Public License as         |
| published by the Free Software Foundation, either version 3 of the     |
| License, or (at your option) any later version.                        |
|                                                                        |
| WoW Model Viewer is distributed in the hope that it will be useful,    |
| but WITHOUT ANY WARRANTY; without even the implied warranty of         |
| MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the          |
| GNU General Public License for more details.                           |
|                                                                        |
| You should have received a copy of the GNU General Public License      |
| along with WoW Model Viewer.                                           |
| If not, see <http://www.gnu.org/licenses/>.                            |
\*----------------------------------------------------------------------*/

/*
 * MeshOps.cpp -- see MeshOps.h for what lives here and why it is Qt-free.
 */

#include "MeshOps.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace MeshOps
{

namespace
{
  const uint32_t NO_VERTEX = 0xFFFFFFFFu;

  struct Cell
  {
    int64_t x, y, z;
    bool operator==(const Cell& o) const { return x == o.x && y == o.y && z == o.z; }
  };

  struct CellHash
  {
    size_t operator()(const Cell& c) const
    {
      // Three odd 64-bit multipliers, then a fold: neighbouring cells must not land in
      // neighbouring buckets, and all three coordinates have to reach the low bits.
      uint64_t h = (uint64_t)c.x * 0x9E3779B97F4A7C15ull;
      h ^= (uint64_t)c.y * 0xC2B2AE3D27D4EB4Full;
      h ^= (uint64_t)c.z * 0x165667B19E3779F9ull;
      h ^= h >> 29;
      return (size_t)h;
    }
  };

  // Index of the grid cell a coordinate falls in. Clamped because the cast of a huge quotient
  // is undefined; clamped coordinates merely share a cell, the distance test still decides.
  int64_t cellIndex(double quotient)
  {
    const double CELL_LIMIT = 4.0e18;
    double q = std::floor(quotient);
    if (q > CELL_LIMIT) q = CELL_LIMIT;
    if (q < -CELL_LIMIT) q = -CELL_LIMIT;
    return (int64_t)q;
  }

  // The bits of a coordinate, with -0 folded onto +0 so that both name the same position.
  int64_t exactKey(float f)
  {
    const float folded = f + 0.0f;
    uint32_t bits = 0;
    std::memcpy(&bits, &folded, sizeof(bits));
    return (int64_t)bits;
  }

  bool finite(const glm::vec3& p)
  {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
  }

  // Calls f(a, b, c) for every triangle whose three indices exist.
  template <typename F> void forEachTriangle(const Mesh& m, F f)
  {
    const size_t n = m.v.size();
    for (size_t t = 0; t + 2 < m.i.size(); t += 3)
    {
      const uint32_t a = m.i[t], b = m.i[t + 1], c = m.i[t + 2];
      if (a < n && b < n && c < n)
        f(a, b, c);
    }
  }
}

Mesh weld(const PrintMesh::Triangles& tris, float eps)
{
  Mesh m;
  const bool exact = !(eps > 0.0f);                 // also catches NaN
  const double reach = exact ? 0.0 : (double)eps;
  const double reach2 = reach * reach;
  // Cells twice as wide as the reach: a vertex can then only have partners in its own cell and
  // in the neighbour on the side it is closer to, 8 cells instead of 27. Rounding every
  // coordinate to a grid and comparing the results would be simpler and wrong: two vertices a
  // hair apart on either side of a rounding step would stay apart, and the seam stays open.
  const double cellSize = 2.0 * reach;

  std::unordered_map<Cell, uint32_t, CellHash> heads;   // cell -> last vertex put into it
  std::vector<uint32_t> next;                            // vertex -> the one before it in its cell
  heads.reserve(tris.size() / 2 + 16);
  m.i.reserve(tris.size() * 3);

  // The index of the vertex at p. `home` is the cell p belongs to and `created` says whether
  // the vertex is new -- what the caller needs to take it back again.
  auto vertex = [&](const glm::vec3& p, Cell& home, bool& created) -> uint32_t
  {
    uint32_t found = NO_VERTEX;
    created = false;

    if (exact)
    {
      home.x = exactKey(p.x); home.y = exactKey(p.y); home.z = exactKey(p.z);
      const auto it = heads.find(home);
      if (it != heads.end())
        found = it->second;
    }
    else
    {
      int64_t lo[3], hi[3];
      for (int axis = 0; axis < 3; axis++)
      {
        const double q = (double)p[axis] / cellSize;
        const int64_t base = cellIndex(q);
        const double frac = q - std::floor(q);
        lo[axis] = hi[axis] = base;
        // A little generous around the middle: looking into one cell too many costs a lookup,
        // one too few costs a weld.
        if (frac <= 0.5 + 1e-9) lo[axis] = base - 1;
        if (frac >= 0.5 - 1e-9) hi[axis] = base + 1;
      }
      home.x = cellIndex((double)p.x / cellSize);
      home.y = cellIndex((double)p.y / cellSize);
      home.z = cellIndex((double)p.z / cellSize);

      double best = reach2;
      Cell c;
      for (c.x = lo[0]; c.x <= hi[0]; c.x++)
        for (c.y = lo[1]; c.y <= hi[1]; c.y++)
          for (c.z = lo[2]; c.z <= hi[2]; c.z++)
          {
            const auto it = heads.find(c);
            if (it == heads.end())
              continue;
            for (uint32_t k = it->second; k != NO_VERTEX; k = next[k])
            {
              const glm::dvec3 d = glm::dvec3(p) - glm::dvec3(m.v[k]);
              const double d2 = glm::dot(d, d);
              // The nearest one, and the earlier one on a tie: the result must not depend
              // on the order the cells happen to be visited in.
              if (d2 < best || (d2 == best && k < found))
              {
                best = d2;
                found = k;
              }
            }
          }
    }

    if (found != NO_VERTEX)
      return found;

    created = true;
    const uint32_t index = (uint32_t)m.v.size();
    m.v.push_back(p);
    const auto it = heads.find(home);
    if (it == heads.end())
    {
      next.push_back(NO_VERTEX);
      heads.emplace(home, index);
    }
    else
    {
      next.push_back(it->second);
      it->second = index;
    }
    return index;
  };

  for (const PrintMesh::Triangle& t : tris)
  {
    if (!finite(t.v[0]) || !finite(t.v[1]) || !finite(t.v[2]))
      continue;
    Cell home[3];
    bool created[3];
    uint32_t index[3];
    for (int corner = 0; corner < 3; corner++)
      index[corner] = vertex(t.v[corner], home[corner], created[corner]);

    if (index[0] == index[1] || index[1] == index[2] || index[0] == index[2])
    {
      // Collapsed by the merge: no area left. Take back the vertices only this triangle
      // brought, newest first, so the mesh never holds a vertex that no triangle uses.
      for (int corner = 2; corner >= 0; corner--)
        if (created[corner])
        {
          const auto it = heads.find(home[corner]);
          if (next.back() == NO_VERTEX)
            heads.erase(it);
          else
            it->second = next.back();
          next.pop_back();
          m.v.pop_back();
        }
      continue;
    }
    m.i.push_back(index[0]);
    m.i.push_back(index[1]);
    m.i.push_back(index[2]);
  }
  return m;
}

PrintMesh::Triangles soup(const Mesh& m)
{
  PrintMesh::Triangles tris;
  tris.reserve(m.i.size() / 3);
  forEachTriangle(m, [&](uint32_t a, uint32_t b, uint32_t c) {
    PrintMesh::Triangle t;
    t.v[0] = m.v[a];
    t.v[1] = m.v[b];
    t.v[2] = m.v[c];
    tris.push_back(t);
  });
  return tris;
}

int components(const Mesh& m)
{
  // Union-find over the vertices: every triangle ties its three corners together.
  const size_t n = m.v.size();
  std::vector<uint32_t> parent(n);
  for (size_t k = 0; k < n; k++)
    parent[k] = (uint32_t)k;
  std::vector<unsigned char> used(n, 0);

  auto root = [&parent](uint32_t x) -> uint32_t
  {
    while (parent[x] != x)
    {
      parent[x] = parent[parent[x]];                // halve the path on the way up
      x = parent[x];
    }
    return x;
  };

  forEachTriangle(m, [&](uint32_t a, uint32_t b, uint32_t c) {
    parent[root(a)] = root(b);
    parent[root(b)] = root(c);
    used[a] = used[b] = used[c] = 1;
  });

  int count = 0;
  for (size_t k = 0; k < n; k++)
    if (used[k] && parent[k] == (uint32_t)k)
      count++;
  return count;
}

size_t openEdges(const Mesh& m)
{
  std::unordered_map<uint64_t, uint32_t> edges;
  edges.reserve(m.i.size());
  forEachTriangle(m, [&](uint32_t a, uint32_t b, uint32_t c) {
    const uint32_t corner[3] = {a, b, c};
    for (int e = 0; e < 3; e++)
    {
      const uint32_t p = corner[e];
      const uint32_t q = corner[(e + 1) % 3];
      if (p == q)
        continue;                                   // a collapsed edge is not an edge
      const uint64_t key = (uint64_t((std::min)(p, q)) << 32) | uint64_t((std::max)(p, q));
      edges[key]++;
    }
  });

  size_t open = 0;
  for (const auto& kv : edges)
    if (kv.second == 1)
      open++;
  return open;
}

double volume(const Mesh& m)
{
  // Sum of the signed tetrahedra between each face and the origin. In double: the terms
  // nearly cancel for a part that sits far from the origin, and float would show it.
  double six = 0.0;
  forEachTriangle(m, [&](uint32_t a, uint32_t b, uint32_t c) {
    const glm::dvec3 p(m.v[a]), q(m.v[b]), r(m.v[c]);
    six += glm::dot(p, glm::cross(q, r));
  });
  return six / 6.0;
}

} // namespace MeshOps
