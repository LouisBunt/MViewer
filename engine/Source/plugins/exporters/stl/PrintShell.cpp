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
 * PrintShell.cpp -- see PrintShell.h for what lives here and why it is Qt-free.
 */

#include "PrintShell.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <new>
#include <utility>

namespace PrintShell
{

namespace
{
  const uint32_t NO_VERTEX = 0xFFFFFFFFu;

  // How far the second surface may be pushed beyond wallMm to keep the flanks of a fold at
  // full thickness. Unbounded, the tip of a spike would shoot out many times the wall.
  const double MAX_REACH = 2.0;
  // Rounds of halving the wall where it turns inside out, and rounds of giving it up there.
  const int THIN_ROUNDS = 8;
  const int DROP_ROUNDS = 8;
  // A closed part encloses nothing worth the name when its volume is less than this share of
  // what its surface could hold (the area to the power of 3/2; a ball has 0.094) and it is
  // also thinner on average (twice the volume over the area, in mm) than EMPTY_MM. The share
  // alone would call a plate of 1000 x 1000 x 2 mm empty, the thickness alone a bead.
  const double EMPTY_SHARE = 1e-3;
  const double EMPTY_MM = 0.1;

  bool finite(const glm::vec3& p)
  {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
  }

  // A triangle as the set of its three vertices, to find those that lie on top of each other.
  struct Face
  {
    uint32_t corner[3];    // sorted
    uint32_t order;        // its place in the input
    bool rising;           // wound (lo, mid, hi) rather than (lo, hi, mid)

    bool sameCorners(const Face& o) const
    {
      return corner[0] == o.corner[0] && corner[1] == o.corner[1] && corner[2] == o.corner[2];
    }
    bool operator<(const Face& o) const
    {
      for (int k = 0; k < 3; k++)
        if (corner[k] != o.corner[k])
          return corner[k] < o.corner[k];
      return order < o.order;
    }
  };

  // The faces on one edge (sides[from..to), each a side of a triangle in idx), in the pairs
  // that enclose something: sorted by the angle at which each leaves the edge, a face is
  // paired with the next one round when the room between the two lies behind both of them.
  // A fin on a sheet then leaves the two halves of the sheet paired around its underside and
  // the fin on its own; a stud set into a hole of a sheet pairs its side with its bottom and
  // leaves the sheet on its own. A face that has no area, or leaves the edge at no angle, is
  // left out. Pairs of triangle numbers.
  void pairAround(const std::vector<glm::vec3>& v, const std::vector<uint32_t>& idx,
                  const std::vector<std::pair<uint64_t, uint32_t> >& sides, size_t from,
                  size_t to, std::vector<std::pair<uint32_t, uint32_t> >& pairs)
  {
    pairs.clear();
    const glm::dvec3 a(v[uint32_t(sides[from].first >> 32)]);
    const glm::dvec3 b(v[uint32_t(sides[from].first & 0xFFFFFFFFu)]);
    const double length = glm::length(b - a);
    if (!(length > 0.0))
      return;
    const glm::dvec3 d = (b - a) / length;
    const glm::dvec3 x = glm::normalize(glm::cross(d, std::fabs(d.x) < 0.9
                                                         ? glm::dvec3(1.0, 0.0, 0.0)
                                                         : glm::dvec3(0.0, 1.0, 0.0)));
    const glm::dvec3 y = glm::cross(d, x);
    struct Leaf
    {
      double angle;
      uint32_t face;
      bool behindAhead;                            // the room behind it lies at larger angles
      bool operator<(const Leaf& o) const { return angle < o.angle; }
    };
    std::vector<Leaf> leaves;
    for (size_t k = from; k < to; k++)
    {
      const uint32_t slot = sides[k].second, face = slot / 3;
      const glm::dvec3 p0(v[idx[face * 3]]), p1(v[idx[face * 3 + 1]]), p2(v[idx[face * 3 + 2]]);
      const glm::dvec3 rel = glm::dvec3(v[idx[face * 3 + (slot % 3 + 2) % 3]]) - a;
      const glm::dvec3 out = rel - d * glm::dot(rel, d);
      const double facing = glm::dot(glm::cross(p1 - p0, p2 - p0), glm::cross(d, out));
      if (!(glm::length(out) > 0.0) || facing == 0.0 || !std::isfinite(facing))
        continue;
      Leaf leaf;
      leaf.angle = std::atan2(glm::dot(out, y), glm::dot(out, x));
      leaf.face = face;
      leaf.behindAhead = facing < 0.0;
      leaves.push_back(leaf);
    }
    std::sort(leaves.begin(), leaves.end());
    for (size_t k = 0; leaves.size() >= 2 && k < leaves.size(); k++)
    {
      const Leaf& here = leaves[k];
      const Leaf& next = leaves[(k + 1) % leaves.size()];
      if (here.behindAhead && !next.behindAhead)
        pairs.push_back(std::make_pair(here.face, next.face));
    }
  }

  std::string counted(size_t count, const char* one, const char* many)
  {
    return std::to_string(count) + " " + (count == 1 ? one : many);
  }

  // The report is read by a cosplayer, not by a mesh specialist. Small flaws of the game
  // model that every slicer mends on loading go into one plain sentence, with the counts in
  // brackets for whoever wants them; only what really will not print gets a sentence of its
  // own.
  void tell(std::string* warn, size_t thinned, size_t turned, size_t noDirection,
            size_t oddEdges, size_t emptyParts)
  {
    if (!warn)
      return;
    std::vector<std::string> flaws;
    if (oddEdges > 0)
      flaws.push_back(counted(oddEdges, "Kante", "Kanten") + " nicht sauber geschlossen");
    if (thinned > 0)
      flaws.push_back("an " + counted(thinned, "Stelle", "Stellen")
                      + " d\xC3\xBC" "nnere Wand, weil das Teil dort eng gebogen ist");
    if (turned > 0)
      flaws.push_back(counted(turned, "Dreieck", "Dreiecke") + " der Innenwand verdreht");
    if (noDirection > 0)
      flaws.push_back(counted(noDirection, "Punkt", "Punkte") + " ohne Wand");
    std::string out;
    if (!flaws.empty())
    {
      out = "Kleine Fehler im Spielmodell (";
      for (size_t k = 0; k < flaws.size(); k++)
        out += (k ? ", " : "") + flaws[k];
      out += "). Der Slicer repariert so etwas meist selbst.";
    }
    if (emptyParts > 0)
    {
      if (!out.empty())
        out += " ";
      out += counted(emptyParts, "Stelle ist", "Stellen sind")
             + " eine doppelte Haut ohne Inneres; davon druckt der Slicer nichts.";
    }
    *warn = out;
  }
}

bool offsetShell(std::vector<glm::vec3>& v, std::vector<uint32_t>& i, float wallMm,
                 bool inward, std::string* warn)
{
  if (warn)
    warn->clear();
  if (!std::isfinite(wallMm) || !(wallMm > 0.0f) || i.size() % 3 != 0)
    return false;
  for (size_t k = 0; k < i.size(); k++)
    if (i[k] >= v.size() || !finite(v[i[k]]))
      return false;

  try
  {
    // Triangles on the same three vertices are one sheet: game models give a sheet both of
    // its sides where the inside of a helmet can be seen, and repeat a face for a second
    // material. One sheet gets one wall, so only the first triangle of each such group stays.
    // A group that had both sides may still be turned over further down.
    std::vector<Face> all;
    all.reserve(i.size() / 3);
    for (size_t t = 0; t + 2 < i.size(); t += 3)
    {
      if (i[t] == i[t + 1] || i[t + 1] == i[t + 2] || i[t] == i[t + 2])
        continue;
      Face face;
      face.corner[0] = i[t];
      face.corner[1] = i[t + 1];
      face.corner[2] = i[t + 2];
      std::sort(face.corner, face.corner + 3);
      // Rotated so that the lowest vertex comes first, a triangle is either (lo, mid, hi) or
      // (lo, hi, mid): the two ways round.
      const int first = i[t] == face.corner[0] ? 0 : (i[t + 1] == face.corner[0] ? 1 : 2);
      face.rising = i[t + (first + 1) % 3] == face.corner[1];
      face.order = uint32_t(t / 3);
      all.push_back(face);
    }
    if (all.size() > 0x55555555u / 4)
      return false;                                // the result could not be indexed
    std::sort(all.begin(), all.end());
    std::vector<unsigned char> keep(i.size() / 3, 0);        // 1 = kept, 2 = kept, had both sides
    for (size_t k = 0; k < all.size();)
    {
      size_t m = k;
      unsigned char state = 1;
      for (; m < all.size() && all[m].sameCorners(all[k]); m++)
        if (all[m].rising != all[k].rising)
          state = 2;
      keep[all[k].order] = state;                  // sorted: the first of the group in the input
      k = m;
    }

    std::vector<uint32_t> idx;
    std::vector<unsigned char> bothSides;
    idx.reserve(i.size());
    bool anyBothSides = false;
    for (size_t t = 0; t + 2 < i.size(); t += 3)
      if (keep[t / 3])
      {
        idx.insert(idx.end(), i.begin() + t, i.begin() + t + 3);
        bothSides.push_back(keep[t / 3] == 2 ? 1 : 0);
        anyBothSides = anyBothSides || keep[t / 3] == 2;
      }
    const size_t faces = idx.size() / 3;
    const size_t count = v.size();

    // Every triangle side sorted by its two ends: a side that stays alone is the rim.
    std::vector<std::pair<uint64_t, uint32_t> > sides;
    auto sortSides = [&]()
    {
      sides.clear();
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
    };
    sortSides();

    if (anyBothSides)
    {
      // Which side of a two-sided sheet was kept is an accident of the file. Turn each one so
      // that it runs on from its neighbours: starting from the triangles that have one side
      // only, then, for a sheet that is two-sided throughout, from its first triangle.
      std::vector<uint32_t> groupStart(faces * 3, 0);          // per side: its edge in `sides`
      for (size_t k = 0; k < sides.size();)
      {
        size_t m = k;
        for (; m < sides.size() && sides[m].first == sides[k].first; m++)
          groupStart[sides[m].second] = uint32_t(k);
        k = m;
      }
      std::vector<unsigned char> settled(faces, 0), turn(faces, 0);
      std::vector<uint32_t> queue;
      queue.reserve(faces);
      for (size_t f = 0; f < faces; f++)
        if (!bothSides[f])
        {
          settled[f] = 1;
          queue.push_back(uint32_t(f));
        }
      size_t head = 0;
      for (size_t seed = 0; seed <= faces; seed++)
      {
        for (; head < queue.size(); head++)
        {
          const uint32_t f = queue[head];
          for (uint32_t e = 0; e < 3; e++)
          {
            const uint32_t slot = f * 3 + e;
            const uint32_t lo = uint32_t(sides[groupStart[slot]].first >> 32);
            const bool forward = (idx[slot] == lo) != (turn[f] != 0);
            for (size_t k = groupStart[slot];
                 k < sides.size() && sides[k].first == sides[groupStart[slot]].first; k++)
            {
              const uint32_t other = sides[k].second / 3;
              if (settled[other])
                continue;
              // Neighbours walk their common edge in opposite directions.
              turn[other] = (idx[sides[k].second] == lo) == forward ? 1 : 0;
              settled[other] = 1;
              queue.push_back(other);
            }
          }
        }
        if (seed < faces && !settled[seed])
        {
          settled[seed] = 1;
          queue.push_back(uint32_t(seed));
        }
      }
      for (size_t f = 0; f < faces; f++)
        if (turn[f])
          std::swap(idx[f * 3 + 1], idx[f * 3 + 2]);
      sortSides();
    }

    // Parts: triangles joined through the edges they share, named by one of their triangles.
    // Not through a vertex alone: a gem that touches an open helmet in a point stays a part
    // of its own and keeps its inside. Where an edge has more than two faces (a gem set into
    // a hole of the helmet on the very ring of edges around it, a fin standing on a sheet),
    // the faces are joined in the pairs that enclose something between them; see pairAround.
    std::vector<uint32_t> parent(faces);
    for (size_t f = 0; f < faces; f++)
      parent[f] = uint32_t(f);
    auto root = [&parent](uint32_t x) -> uint32_t
    {
      while (parent[x] != x)
      {
        parent[x] = parent[parent[x]];
        x = parent[x];
      }
      return x;
    };
    std::vector<std::pair<uint32_t, uint32_t> > pairs;
    for (size_t k = 0; k < sides.size();)
    {
      size_t m = k;
      while (m < sides.size() && sides[m].first == sides[k].first)
        m++;
      if (m - k == 2)
        parent[root(sides[k].second / 3)] = root(sides[k + 1].second / 3);
      else if (m - k > 2)
      {
        pairAround(v, idx, sides, k, m, pairs);
        for (const std::pair<uint32_t, uint32_t>& two : pairs)
          parent[root(two.first)] = root(two.second);
      }
      k = m;
    }

    // The rim: a side with no other side of its own part on the same edge.
    std::vector<unsigned char> rim(faces * 3, 0);  // per side: 1 = nothing on the other side
    size_t rimEdges = 0, oddEdges = 0;
    for (size_t k = 0; k < sides.size();)
    {
      size_t m = k;
      uint32_t forward = 0;
      const uint32_t lo = uint32_t(sides[k].first >> 32);
      for (; m < sides.size() && sides[m].first == sides[k].first; m++)
        if (idx[sides[m].second] == lo)
          forward++;
      const size_t uses = m - k;
      if (uses > 2 || (uses == 2 && forward != 1))
        oddEdges++;
      if (uses != 2)
        for (size_t a = k; a < m; a++)
        {
          const uint32_t part = root(sides[a].second / 3);
          bool alone = true;
          for (size_t b = k; b < m && alone; b++)
            if (b != a && root(sides[b].second / 3) == part)
              alone = false;
          if (alone)
          {
            rim[sides[a].second] = 1;
            rimEdges++;
          }
        }
      k = m;
    }
    std::vector<unsigned char> openPart(faces, 0);
    for (size_t s = 0; s < rim.size(); s++)
      if (rim[s])
        openPart[root(uint32_t(s / 3))] = 1;
    std::vector<unsigned char> walled(faces, 0);   // per triangle: its part gets a wall
    for (size_t f = 0; f < faces; f++)
      walled[f] = openPart[root(uint32_t(f))];

    // The closed parts get no wall, but two things about them cannot be left as they are.
    // One that had both of its sides throughout now faces whichever way its first triangle
    // did. For a sheet that is an accident nobody can correct; a closed surface has an
    // outside, so it is turned to enclose a volume and not a hole. (A closed part modelled
    // with one side is left as it is: facing inward it is the cavity of a hollow body.) And
    // one that encloses nothing -- the two sides of a sheet again, cut into triangles
    // differently, which the search for doubled triangles cannot see -- is no body, and the
    // report has to say so.
    std::vector<unsigned char> oneSided(faces, 0), counted(faces, 0);
    std::vector<double> sixfold(faces, 0.0), area(faces, 0.0);     // per part: volume * 6, area
    for (size_t f = 0; f < faces; f++)
    {
      const uint32_t part = root(uint32_t(f));
      if (openPart[part])
        continue;
      counted[part] = 1;
      if (!bothSides[f])
        oneSided[part] = 1;
      // Measured from a point of the part itself, so that a part far from the origin does
      // not lose its volume in the rounding.
      const glm::dvec3 from(v[idx[size_t(part) * 3]]);
      const glm::dvec3 a = glm::dvec3(v[idx[f * 3]]) - from;
      const glm::dvec3 b = glm::dvec3(v[idx[f * 3 + 1]]) - from;
      const glm::dvec3 c = glm::dvec3(v[idx[f * 3 + 2]]) - from;
      sixfold[part] += glm::dot(a, glm::cross(b, c));
      area[part] += 0.5 * glm::length(glm::cross(b - a, c - a));
    }
    size_t emptyParts = 0;
    for (size_t k = 0; k < faces; k++)
    {
      const double volume = std::fabs(sixfold[k]) / 6.0;
      if (counted[k] && !(volume > EMPTY_SHARE * area[k] * std::sqrt(area[k])) &&
          !(2.0 * volume > EMPTY_MM * area[k]))
        emptyParts++;
    }
    for (size_t f = 0; f < faces; f++)
    {
      const uint32_t part = root(uint32_t(f));
      if (!openPart[part] && !oneSided[part] && sixfold[part] < 0.0)
        std::swap(idx[f * 3 + 1], idx[f * 3 + 2]);
    }
    if (rimEdges == 0)
    {
      // Nothing is open, so there is no wall to build. What was dropped or turned stays so;
      // if nothing was, the list is the one that came in.
      i.swap(idx);
      tell(warn, 0, 0, 0, 0, emptyParts);
      return true;
    }

    // Vertex normals, each face weighted by the angle it takes up at the vertex: the result
    // then does not depend on how a flat region happens to be cut into triangles.
    std::vector<glm::dvec3> faceNormal(faces);
    std::vector<unsigned char> hasNormal(faces, 0);
    std::vector<glm::dvec3> direction(count, glm::dvec3(0.0));
    std::vector<unsigned char> inWall(count, 0);
    for (size_t f = 0; f < faces; f++)
    {
      if (!walled[f])
        continue;
      glm::dvec3 p[3];
      for (int c = 0; c < 3; c++)
      {
        p[c] = glm::dvec3(v[idx[f * 3 + c]]);
        inWall[idx[f * 3 + c]] = 1;
      }
      const glm::dvec3 n = glm::cross(p[1] - p[0], p[2] - p[0]);
      const double length = glm::length(n);
      if (!(length > 0.0) || !std::isfinite(length))
        continue;
      faceNormal[f] = n / length;
      hasNormal[f] = 1;
      for (int c = 0; c < 3; c++)
      {
        const glm::dvec3 a = p[(c + 1) % 3] - p[c], b = p[(c + 2) % 3] - p[c];
        const double la = glm::length(a), lb = glm::length(b);
        if (!(la > 0.0) || !(lb > 0.0))
          continue;
        const double cosine = (std::max)(-1.0, (std::min)(1.0, glm::dot(a, b) / (la * lb)));
        direction[idx[f * 3 + c]] += faceNormal[f] * std::acos(cosine);
      }
    }
    size_t noDirection = 0;
    for (size_t k = 0; k < count; k++)
    {
      if (!inWall[k])
        continue;
      const double length = glm::length(direction[k]);
      if (length > 1e-12 && std::isfinite(length))
        direction[k] /= length;
      else
      {
        direction[k] = glm::dvec3(0.0);
        noDirection++;
      }
    }

    // How far to go along the normal so that the wall is wallMm thick measured at right
    // angles to the faces: at a fold the normal leans away from both flanks.
    std::vector<double> lean(count, 1.0);
    for (size_t f = 0; f < faces; f++)
      if (walled[f] && hasNormal[f])
        for (int c = 0; c < 3; c++)
        {
          const uint32_t k = idx[f * 3 + c];
          lean[k] = (std::min)(lean[k], glm::dot(direction[k], faceNormal[f]));
        }
    const double side = inward ? -1.0 : 1.0;
    std::vector<glm::dvec3> push(count, glm::dvec3(0.0));
    for (size_t k = 0; k < count; k++)
      if (inWall[k])
        push[k] = direction[k] * (side * double(wallMm) / (std::max)(lean[k], 1.0 / MAX_REACH));

    // Where the piece bends more tightly than the wall is thick, a triangle of the second
    // surface comes out facing the wrong way: the wall would poke through its own outside.
    // Halve it there until it does not, and as a last resort leave those vertices without one.
    std::vector<double> share(count, 1.0);
    std::vector<unsigned char> hit(count, 0);
    size_t stillTurned = 0;
    for (int round = 0; round <= THIN_ROUNDS + DROP_ROUNDS; round++)
    {
      stillTurned = 0;
      std::fill(hit.begin(), hit.end(), (unsigned char)0);
      for (size_t f = 0; f < faces; f++)
      {
        if (!walled[f] || !hasNormal[f])
          continue;
        const uint32_t a = idx[f * 3], b = idx[f * 3 + 1], c = idx[f * 3 + 2];
        const glm::dvec3 pa = glm::dvec3(v[a]) + push[a] * share[a];
        const glm::dvec3 pb = glm::dvec3(v[b]) + push[b] * share[b];
        const glm::dvec3 pc = glm::dvec3(v[c]) + push[c] * share[c];
        if (glm::dot(glm::cross(pb - pa, pc - pa), faceNormal[f]) > 0.0)
          continue;
        stillTurned++;
        hit[a] = hit[b] = hit[c] = 1;
      }
      if (stillTurned == 0 || round == THIN_ROUNDS + DROP_ROUNDS)
        break;
      for (size_t k = 0; k < count; k++)
        if (hit[k])
          share[k] = round < THIN_ROUNDS ? share[k] * 0.5 : 0.0;
    }
    size_t thinned = 0;
    for (size_t k = 0; k < count; k++)
      if (inWall[k] && share[k] < 1.0)
        thinned++;

    // The result: the given vertices, then one more for each vertex of an open part.
    std::vector<uint32_t> twin(count, NO_VERTEX);
    std::vector<glm::vec3> points(v);
    for (size_t k = 0; k < count; k++)
      if (inWall[k])
      {
        if (points.size() >= size_t(NO_VERTEX))
          return false;
        twin[k] = uint32_t(points.size());
        points.push_back(glm::vec3(glm::dvec3(v[k]) + push[k] * share[k]));
      }

    std::vector<uint32_t> out;
    out.reserve(idx.size() * 2 + rimEdges * 6);
    // The modelled surface: as it is when the wall grows behind it, turned over when it
    // becomes the inside.
    for (size_t f = 0; f < faces; f++)
    {
      const uint32_t a = idx[f * 3], b = idx[f * 3 + 1], c = idx[f * 3 + 2];
      const bool turn = walled[f] && !inward;
      out.push_back(a);
      out.push_back(turn ? c : b);
      out.push_back(turn ? b : c);
    }
    // The second surface, facing the other way.
    for (size_t f = 0; f < faces; f++)
    {
      if (!walled[f])
        continue;
      const uint32_t a = twin[idx[f * 3]], b = twin[idx[f * 3 + 1]], c = twin[idx[f * 3 + 2]];
      out.push_back(a);
      out.push_back(inward ? c : b);
      out.push_back(inward ? b : c);
    }
    // The strip that joins the two along the rim.
    for (size_t f = 0; f < faces; f++)
      for (uint32_t e = 0; e < 3; e++)
      {
        if (!rim[f * 3 + e])
          continue;
        const uint32_t a = idx[f * 3 + e], b = idx[f * 3 + (e + 1) % 3];
        const uint32_t strip[6] = {b, a, twin[a], b, twin[a], twin[b]};
        const uint32_t turned[6] = {a, b, twin[b], a, twin[b], twin[a]};
        out.insert(out.end(), inward ? strip : turned, (inward ? strip : turned) + 6);
      }

    v.swap(points);
    i.swap(out);

    tell(warn, thinned, stillTurned, noDirection, oddEdges, emptyParts);
    return true;
  }
  catch (const std::bad_alloc&)
  {
    return false;                                  // not enough memory: the mesh stays as it was
  }
}

} // namespace PrintShell
