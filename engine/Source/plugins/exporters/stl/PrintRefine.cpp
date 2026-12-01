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
 * PrintRefine.cpp -- see PrintRefine.h for what lives here and why it is Qt-free.
 */

#include "PrintRefine.h"

#include <algorithm>
#include <cmath>
#include <new>
#include <utility>

namespace PrintRefine
{

namespace
{
  const uint32_t NO_VERTEX = 0xFFFFFFFFu;
  const double PI = 3.14159265358979323846;

  struct Edge
  {
    uint32_t lo, hi;       // its two ends, lo < hi
    uint32_t slot[2];      // the first two uses: triangle * 3 + the corner the edge starts at
    uint32_t uses;         // how many triangles share it (those on top of another not counted)
    uint32_t forward;      // how many of them run from lo to hi
    bool sharp;            // kept as a crease
  };

  // A triangle as the set of its three vertices, to find those that lie on top of each other.
  struct Corners
  {
    uint32_t corner[3];    // sorted
    uint32_t face;

    bool sameAs(const Corners& o) const
    {
      return corner[0] == o.corner[0] && corner[1] == o.corner[1] && corner[2] == o.corner[2];
    }
    bool operator<(const Corners& o) const
    {
      for (int k = 0; k < 3; k++)
        if (corner[k] != o.corner[k])
          return corner[k] < o.corner[k];
      return face < o.face;
    }
  };

  bool finite(const glm::vec3& p)
  {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
  }

  // One level. cosCrease: cosine of the crease angle; above 1 every edge is a crease, below
  // -1 none but the rim. False when the result has more vertices than an index can name.
  bool subdivideOnce(std::vector<glm::vec3>& v, std::vector<uint32_t>& idx, double cosCrease)
  {
    const size_t faces = idx.size() / 3;
    const size_t oldCount = v.size();
    if (faces > 0x55555555u / 4)
      return false;                                // a slot or the new index list would not fit

    // The edges, found by sorting every triangle side by its two ends: neighbours end up next
    // to each other, and the order -- unlike a hash table's -- is the same on every run.
    std::vector<std::pair<uint64_t, uint32_t> > sides;
    sides.reserve(faces * 3);
    for (size_t f = 0; f < faces; f++)
      for (uint32_t e = 0; e < 3; e++)
      {
        const uint32_t a = idx[f * 3 + e];
        const uint32_t b = idx[f * 3 + (e + 1) % 3];
        const uint64_t key = (uint64_t((std::min)(a, b)) << 32) | uint64_t((std::max)(a, b));
        sides.push_back(std::make_pair(key, uint32_t(f * 3 + e)));
      }
    std::sort(sides.begin(), sides.end());

    // Triangles on the same three vertices -- a sheet the model gives both of its sides, a face
    // repeated for a second material -- are one piece of surface. Only the first of them
    // counts as a neighbour below; all of them are refined, and alike, because the new points
    // belong to the edges and not to the triangles.
    std::vector<Corners> all(faces);
    for (size_t f = 0; f < faces; f++)
    {
      for (int c = 0; c < 3; c++)
        all[f].corner[c] = idx[f * 3 + c];
      std::sort(all[f].corner, all[f].corner + 3);
      all[f].face = uint32_t(f);
    }
    std::sort(all.begin(), all.end());
    std::vector<unsigned char> counts(faces, 0);
    for (size_t k = 0; k < faces; k++)
      if (k == 0 || !all[k].sameAs(all[k - 1]))
        counts[all[k].face] = 1;

    std::vector<Edge> edges;
    edges.reserve(faces * 3 / 2 + 16);
    std::vector<uint32_t> edgeOfSlot(faces * 3, 0);
    for (size_t k = 0; k < sides.size();)
    {
      Edge edge;
      edge.lo = uint32_t(sides[k].first >> 32);
      edge.hi = uint32_t(sides[k].first & 0xFFFFFFFFu);
      edge.slot[0] = edge.slot[1] = sides[k].second;
      edge.uses = 0;
      edge.forward = 0;
      edge.sharp = false;
      size_t m = k;
      for (; m < sides.size() && sides[m].first == sides[k].first; m++)
      {
        const uint32_t slot = sides[m].second;
        edgeOfSlot[slot] = uint32_t(edges.size());
        if (!counts[slot / 3])
          continue;
        if (edge.uses < 2)
          edge.slot[edge.uses] = slot;
        edge.uses++;
        if (idx[slot] == edge.lo)
          edge.forward++;
      }
      edges.push_back(edge);
      k = m;
    }
    if (oldCount + edges.size() >= size_t(NO_VERTEX))
      return false;

    // Face normals, to measure the bend across each edge. A triangle without area has none.
    std::vector<glm::dvec3> normal(faces);
    std::vector<unsigned char> hasNormal(faces, 0);
    for (size_t f = 0; f < faces; f++)
    {
      const glm::dvec3 a(v[idx[f * 3]]), b(v[idx[f * 3 + 1]]), c(v[idx[f * 3 + 2]]);
      const glm::dvec3 n = glm::cross(b - a, c - a);
      const double length = glm::length(n);
      if (length > 0.0 && std::isfinite(length))
      {
        normal[f] = n / length;
        hasNormal[f] = 1;
      }
    }

    for (Edge& edge : edges)
    {
      const uint32_t f0 = edge.slot[0] / 3, f1 = edge.slot[1] / 3;
      if (edge.uses != 2)
        edge.sharp = true;                         // a rim, or a fin on the surface
      else if (!hasNormal[f0] || !hasNormal[f1])
        edge.sharp = true;                         // no bend to measure: leave it alone
      else
      {
        // Two faces wound against each other (which of a sheet's two sides came first in the
        // file is an accident) bend as if one of them were turned over.
        const double bend = glm::dot(normal[f0], normal[f1]);
        edge.sharp = (edge.forward == 1 ? bend : -bend) < cosCrease;
      }
    }

    // Per vertex: how many edges meet there, where they lead, and which of them are creases.
    std::vector<glm::dvec3> around(oldCount, glm::dvec3(0.0));
    std::vector<uint32_t> valence(oldCount, 0), sharpCount(oldCount, 0);
    std::vector<uint32_t> sharpEnd(oldCount * 2, NO_VERTEX);
    for (const Edge& edge : edges)
    {
      valence[edge.lo]++;
      valence[edge.hi]++;
      around[edge.lo] += glm::dvec3(v[edge.hi]);
      around[edge.hi] += glm::dvec3(v[edge.lo]);
      if (edge.sharp)
      {
        if (sharpCount[edge.lo] < 2) sharpEnd[edge.lo * 2 + sharpCount[edge.lo]] = edge.hi;
        if (sharpCount[edge.hi] < 2) sharpEnd[edge.hi * 2 + sharpCount[edge.hi]] = edge.lo;
        sharpCount[edge.lo]++;
        sharpCount[edge.hi]++;
      }
    }

    std::vector<glm::vec3> out(oldCount + edges.size());
    for (size_t k = 0; k < oldCount; k++)
    {
      const glm::dvec3 p(v[k]);
      glm::dvec3 moved = p;
      if (sharpCount[k] == 2)
      {
        // On a crease or rim line: smoothed along that line only (the curve rule), unless the
        // line itself turns a corner here.
        const glm::dvec3 a = glm::dvec3(v[sharpEnd[k * 2]]) - p;
        const glm::dvec3 b = glm::dvec3(v[sharpEnd[k * 2 + 1]]) - p;
        const double la = glm::length(a), lb = glm::length(b);
        if (la > 0.0 && lb > 0.0 && glm::dot(a, b) / (la * lb) <= -cosCrease)
          moved = 0.75 * p + 0.125 * (a + p) + 0.125 * (b + p);
      }
      else if (sharpCount[k] < 2 && valence[k] >= 3)
      {
        // Loop's rule for a smooth vertex, with Warren's weights.
        const double n = double(valence[k]);
        const double beta = valence[k] == 3 ? 3.0 / 16.0 : 3.0 / (8.0 * n);
        moved = (1.0 - n * beta) * p + beta * around[k];
      }
      // Everything else stays: three or more creases meet here, or the vertex has too few
      // edges to be part of a surface.
      out[k] = glm::vec3(moved);
    }

    for (size_t e = 0; e < edges.size(); e++)
    {
      const Edge& edge = edges[e];
      const glm::dvec3 a(v[edge.lo]), b(v[edge.hi]);
      glm::dvec3 mid = 0.5 * (a + b);
      if (!edge.sharp)
      {
        // The two corners that face the edge pull the new point towards the surface.
        const glm::dvec3 c(v[idx[(edge.slot[0] / 3) * 3 + (edge.slot[0] % 3 + 2) % 3]]);
        const glm::dvec3 d(v[idx[(edge.slot[1] / 3) * 3 + (edge.slot[1] % 3 + 2) % 3]]);
        mid = 0.375 * (a + b) + 0.125 * (c + d);
      }
      out[oldCount + e] = glm::vec3(mid);
    }

    std::vector<uint32_t> finer;
    finer.reserve(faces * 12);
    for (size_t f = 0; f < faces; f++)
    {
      const uint32_t a = idx[f * 3], b = idx[f * 3 + 1], c = idx[f * 3 + 2];
      const uint32_t ab = uint32_t(oldCount) + edgeOfSlot[f * 3];
      const uint32_t bc = uint32_t(oldCount) + edgeOfSlot[f * 3 + 1];
      const uint32_t ca = uint32_t(oldCount) + edgeOfSlot[f * 3 + 2];
      const uint32_t four[12] = {a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca};
      finer.insert(finer.end(), four, four + 12);
    }

    v.swap(out);
    idx.swap(finer);
    return true;
  }
}

bool loopSubdivide(std::vector<glm::vec3>& v, std::vector<uint32_t>& i, int levels,
                   float creaseDeg, size_t maxTris)
{
  if (levels < 0 || !std::isfinite(creaseDeg) || i.size() % 3 != 0)
    return false;
  for (size_t k = 0; k < i.size(); k++)
    if (i[k] >= v.size() || !finite(v[i[k]]))
      return false;
  if (levels == 0)
    return true;

  try
  {
    // Work on copies: whatever goes wrong further down, the caller's mesh is still whole.
    std::vector<uint32_t> idx;
    idx.reserve(i.size());
    for (size_t t = 0; t + 2 < i.size(); t += 3)
      if (i[t] != i[t + 1] && i[t + 1] != i[t + 2] && i[t] != i[t + 2])
        idx.insert(idx.end(), i.begin() + t, i.begin() + t + 3);

    if (idx.empty())
    {
      // Nothing to refine, and nothing that could ever exceed maxTris and end the loops
      // below early: a caller's unchecked `levels` would be counted through to the end.
      i.swap(idx);
      return true;
    }

    size_t triangles = idx.size() / 3;
    for (int level = 0; level < levels; level++)
    {
      if (triangles > maxTris / 4)
        return false;
      triangles *= 4;
    }

    double cosCrease = std::cos(double(creaseDeg) * PI / 180.0);
    if (creaseDeg <= 0.0f) cosCrease = 2.0;        // every edge is a crease
    if (creaseDeg >= 180.0f) cosCrease = -2.0;     // none is, not even a fold flat onto itself

    std::vector<glm::vec3> points(v);
    for (int level = 0; level < levels; level++)
      if (!subdivideOnce(points, idx, cosCrease))
        return false;

    v.swap(points);
    i.swap(idx);
    return true;
  }
  catch (const std::bad_alloc&)
  {
    return false;                                  // not enough memory: the mesh stays as it was
  }
}

} // namespace PrintRefine
