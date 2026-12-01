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
 * PrintCut.cpp -- see PrintCut.h for what lives here and why it is Qt-free.
 */

#include "PrintCut.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <initializer_list>
#include <limits>
#include <new>
#include <queue>
#include <set>
#include <unordered_map>
#include <utility>

namespace PrintCut
{

namespace
{
  const uint32_t NONE = 0xFFFFFFFFu;

  // A vertex closer to the plane than this share of the mesh's diagonal lies on it. Wide
  // enough to swallow what float leaves of a "round" coordinate after scaling, far below
  // anything a printer resolves.
  const double ON_PLANE_SHARE = 1e-6;

  // Cut edge that does not close is closed with straight lines when the gaps are no more than
  // this share of its length: a quarter counts a square with one side missing out and a
  // circle with a gap of a sixth in. See mendStretches().
  const double CRACK_SHARE = 0.25;
  // Above this many open stretches in one cut no partners are looked for (the search is
  // quadratic); each stretch is then only tried on its own.
  const size_t MAX_PAIRED_STRETCHES = 512;

  // ---- the cap: polygons in the plane, filled with triangles -----------------------------

  struct Point { double x, y; };

  // Positive when c lies to the left of the way from a to b.
  double turn(const Point& a, const Point& b, const Point& c)
  {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
  }

  bool same(const Point& a, const Point& b) { return a.x == b.x && a.y == b.y; }

  // Twice the enclosed area: positive for a loop that runs counter-clockwise.
  double area2(const std::vector<Point>& pts, const std::vector<uint32_t>& loop)
  {
    double sum = 0.0;
    for (size_t k = 0; k < loop.size(); k++)
    {
      const Point& p = pts[loop[k]];
      const Point& q = pts[loop[(k + 1) % loop.size()]];
      sum += p.x * q.y - q.x * p.y;
    }
    return sum;
  }

  bool contains(const std::vector<Point>& pts, const std::vector<uint32_t>& loop, const Point& p)
  {
    bool in = false;
    for (size_t k = 0, j = loop.size() - 1; k < loop.size(); j = k++)
    {
      const Point& a = pts[loop[k]];
      const Point& b = pts[loop[j]];
      if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
        in = !in;
    }
    return in;
  }

  // Whether the corner of `loop` at position `at` opens towards m. Needed where a point
  // occurs twice in a loop (a hole was joined in there before): only one of the two corners
  // can see m.
  bool opensTowards(const std::vector<Point>& pts, const std::vector<uint32_t>& loop, size_t at,
                    const Point& m)
  {
    const size_t n = loop.size();
    const Point& a = pts[loop[(at + n - 1) % n]];
    const Point& b = pts[loop[at]];
    const Point& c = pts[loop[(at + 1) % n]];
    const bool leftOfIn = turn(a, b, m) >= 0.0, leftOfOut = turn(b, c, m) >= 0.0;
    return turn(a, b, c) > 0.0 ? (leftOfIn && leftOfOut) : (leftOfIn || leftOfOut);
  }

  // Makes one loop out of a loop and a hole that touches it in the vertex hole[touch]: in at
  // that vertex, once round the hole, and on. No line has to be drawn, the two already meet.
  void joinAtVertex(const std::vector<Point>& pts, std::vector<uint32_t>& outer,
                    const std::vector<uint32_t>& hole, size_t touch)
  {
    const size_t n = outer.size(), h = hole.size();
    const Point& inside = pts[hole[(touch + 1) % h]];
    // The vertex may stand at several places of the outer loop (another hole touches there
    // too): the place whose corner the hole lies in, or the first if none is clear about it.
    size_t at = n;
    for (size_t k = 0; k < n; k++)
      if (outer[k] == hole[touch])
      {
        if (at == n)
          at = k;
        if (opensTowards(pts, outer, k, inside))
        {
          at = k;
          break;
        }
      }
    std::vector<uint32_t> joined;
    joined.reserve(n + h);
    joined.insert(joined.end(), outer.begin(), outer.begin() + at + 1);
    for (size_t k = 1; k < h; k++)
      joined.push_back(hole[(touch + k) % h]);
    joined.push_back(hole[touch]);
    joined.insert(joined.end(), outer.begin() + at + 1, outer.end());
    outer.swap(joined);
  }

  // Makes one loop out of a loop and a hole in it by walking in along a line between a point
  // of each and back out along the same line. The line starts at the hole's rightmost point
  // and goes to the right: the first edge of the outer loop it meets is certainly visible,
  // and either that edge's far end or the vertex that hides it least is the one to join to.
  // False when the hole is not inside the loop after all.
  bool joinHole(const std::vector<Point>& pts, std::vector<uint32_t>& outer,
                const std::vector<uint32_t>& hole)
  {
    size_t start = 0;
    for (size_t k = 1; k < hole.size(); k++)
      if (pts[hole[k]].x > pts[hole[start]].x)
        start = k;
    const Point m = pts[hole[start]];

    const size_t n = outer.size();
    const double far_away = std::numeric_limits<double>::infinity();
    double hitX = far_away;
    size_t at = n;
    bool atVertex = false;
    for (size_t k = 0; k < n; k++)
    {
      const size_t k1 = (k + 1) % n;
      const Point& a = pts[outer[k]];
      const Point& b = pts[outer[k1]];
      if ((a.y < m.y && b.y < m.y) || (a.y > m.y && b.y > m.y))
        continue;
      if (a.y == b.y)
      {
        // The edge lies along the line: its nearer end is what the line meets.
        if (a.x >= m.x && a.x < hitX) { hitX = a.x; at = k; atVertex = true; }
        if (b.x >= m.x && b.x < hitX) { hitX = b.x; at = k1; atVertex = true; }
        continue;
      }
      double x = a.x + (m.y - a.y) / (b.y - a.y) * (b.x - a.x);
      if (a.y == m.y) x = a.x;
      if (b.y == m.y) x = b.x;
      if (x < m.x || x >= hitX)
        continue;
      hitX = x;
      atVertex = a.y == m.y || b.y == m.y;
      if (a.y == m.y) at = k;
      else if (b.y == m.y) at = k1;
      else at = a.x > b.x ? k : k1;
    }
    if (at == n)
      return false;

    if (!atVertex)
    {
      // Between m, the point hit and the edge's far end there may be vertices in the way. The
      // one at the smallest angle to the line cannot be hidden by any other.
      const Point hit = {hitX, m.y};
      const Point end = pts[outer[at]];
      const double way = turn(m, hit, end) >= 0.0 ? 1.0 : -1.0;
      double bestSlope = far_away, bestX = far_away;
      for (size_t k = 0; k < n; k++)
      {
        const Point& q = pts[outer[k]];
        if (!(q.x > m.x) || same(q, end))
          continue;
        if (turn(m, hit, q) * way < 0.0 || turn(hit, end, q) * way < 0.0 ||
            turn(end, m, q) * way < 0.0)
          continue;
        const double slope = std::fabs(q.y - m.y) / (q.x - m.x);
        if (slope < bestSlope || (slope == bestSlope && q.x < bestX))
        {
          bestSlope = slope;
          bestX = q.x;
          at = k;
        }
      }
    }

    // The same point may sit at several places of the loop; take the one that faces the hole.
    const Point target = pts[outer[at]];
    if (!opensTowards(pts, outer, at, m))
      for (size_t k = 0; k < n; k++)
        if (same(pts[outer[k]], target) && opensTowards(pts, outer, k, m))
        {
          at = k;
          break;
        }

    std::vector<uint32_t> joined;
    joined.reserve(n + hole.size() + 2);
    joined.insert(joined.end(), outer.begin(), outer.begin() + at + 1);
    for (size_t k = 0; k <= hole.size(); k++)
      joined.push_back(hole[(start + k) % hole.size()]);
    joined.insert(joined.end(), outer.begin() + at, outer.end());
    outer.swap(joined);
    return true;
  }

  // Fills a counter-clockwise loop with triangles by cutting off one corner ("ear") after the
  // other. Always cuts n - 2 corners, which together use every edge of the loop once: the cap
  // must close the mesh even when the loop is crooked -- a doubtful triangle in a cap is a
  // blemish, a missing one is a hole. So when no clean ear is left, the rules are relaxed
  // step by step. turned: write the triangles the other way round.
  void clipEars(const std::vector<Point>& pts, const std::vector<uint32_t>& loop, bool turned,
                std::vector<uint32_t>& out)
  {
    const size_t n = loop.size();
    if (n < 3)
      return;
    std::vector<uint32_t> before(n), after(n);
    for (size_t k = 0; k < n; k++)
    {
      before[k] = uint32_t((k + n - 1) % n);
      after[k] = uint32_t((k + 1) % n);
    }
    auto at = [&](uint32_t k) -> const Point& { return pts[loop[k]]; };
    // Only a corner that does not bulge outward can lie inside another corner's ear.
    std::vector<unsigned char> inwardCorner(n);
    for (uint32_t k = 0; k < n; k++)
      inwardCorner[k] = turn(at(before[k]), at(k), at(after[k])) <= 0.0;

    // The corners filed in a grid of cells over the loop, so that the test of an ear looks at
    // the corners near it and not at all of them: a cap of 40,000 points would otherwise
    // take half a minute. Which corners are looked at changes nothing but the time.
    double lowX = at(0).x, lowY = at(0).y, highX = lowX, highY = lowY;
    for (uint32_t k = 1; k < n; k++)
    {
      lowX = (std::min)(lowX, at(k).x);
      lowY = (std::min)(lowY, at(k).y);
      highX = (std::max)(highX, at(k).x);
      highY = (std::max)(highY, at(k).y);
    }
    const size_t cells = (std::max)(size_t(1), size_t(std::sqrt(double(n) / 2.0)));
    const double perX = highX > lowX ? double(cells) / (highX - lowX) : 0.0;
    const double perY = highY > lowY ? double(cells) / (highY - lowY) : 0.0;
    auto cellX = [&](double x) -> size_t
    {
      return (std::min)(cells - 1, size_t((std::max)(0.0, std::floor((x - lowX) * perX))));
    };
    auto cellY = [&](double y) -> size_t
    {
      return (std::min)(cells - 1, size_t((std::max)(0.0, std::floor((y - lowY) * perY))));
    };
    std::vector<uint32_t> cellFirst(cells * cells + 1, 0), filed(n);
    for (uint32_t k = 0; k < n; k++)
      cellFirst[cellY(at(k).y) * cells + cellX(at(k).x) + 1]++;
    for (size_t k = 0; k < cells * cells; k++)
      cellFirst[k + 1] += cellFirst[k];
    {
      std::vector<uint32_t> fill(cellFirst.begin(), cellFirst.end() - 1);
      for (uint32_t k = 0; k < n; k++)
        filed[fill[cellY(at(k).y) * cells + cellX(at(k).x)]++] = k;
    }
    std::vector<unsigned char> alive(n, 1);

    auto emit = [&](uint32_t a, uint32_t b, uint32_t c)
    {
      // Where a loop touches itself the same vertex stands at two places, and a corner between
      // the two is no triangle: its sides cancel each other, so leaving it out opens nothing.
      if (loop[a] == loop[b] || loop[b] == loop[c] || loop[a] == loop[c])
        return;
      out.push_back(loop[a]);
      out.push_back(loop[turned ? c : b]);
      out.push_back(loop[turned ? b : c]);
    };

    // The corners that bulge outward, in the order of the loop. Strictly, only they can be
    // ears, and the walk goes from one to the next instead of past every corner between: a
    // loop with long straight stretches (a cut along a refined flat face) has thousands of
    // corners without area, and passing them all for each triangle is quadratic.
    std::set<uint32_t> convex;
    for (uint32_t k = 0; k < n; k++)
      if (!inwardCorner[k])
        convex.insert(k);
    auto nextConvex = [&convex](uint32_t from) -> uint32_t
    {
      std::set<uint32_t>::const_iterator next = convex.lower_bound(from);
      return next == convex.end() ? *convex.begin() : *next;
    };
    // Whether x lies in the stretch of the loop after `from`, up to and with `to`.
    auto within = [](uint32_t x, uint32_t from, uint32_t to) -> bool
    {
      return from < to ? (from < x && x <= to) : (x > from || x <= to);
    };

    // leniency 0: a true corner with nothing in or on it. 1: nothing strictly inside.
    // 2: a corner without area will do. 3: any corner. A round of the loop without an ear
    // (from roundStart, where the walk was when it last cut one) makes the rules milder.
    size_t left = n, idle = 0, escalations = 0;
    int leniency = 0;
    uint32_t cur = 0, roundStart = 0;
    while (left > 3)
    {
      if (leniency < 2)
      {
        if (convex.empty())
        {
          leniency = 2;                            // two rounds, neither with an ear
          escalations += 2;
          idle = 0;
          continue;
        }
        cur = nextConvex(cur);
      }
      const uint32_t a = before[cur], c = after[cur];
      bool ear = true;
      if (leniency < 3)
      {
        const double bulge = turn(at(a), at(cur), at(c));
        if (leniency == 2 ? bulge < 0.0 : bulge <= 0.0)
          ear = false;
        const size_t fromX = cellX((std::min)((std::min)(at(a).x, at(cur).x), at(c).x));
        const size_t toX = cellX((std::max)((std::max)(at(a).x, at(cur).x), at(c).x));
        const size_t fromY = cellY((std::min)((std::min)(at(a).y, at(cur).y), at(c).y));
        const size_t toY = cellY((std::max)((std::max)(at(a).y, at(cur).y), at(c).y));
        for (size_t cy = fromY; ear && cy <= toY; cy++)
          for (size_t cx = fromX; ear && cx <= toX; cx++)
            for (uint32_t f = cellFirst[cy * cells + cx]; ear && f < cellFirst[cy * cells + cx + 1];
                 f++)
            {
              const uint32_t q = filed[f];
              if (!alive[q] || !inwardCorner[q] || q == a || q == cur || q == c)
                continue;
              const Point& p = at(q);
              if (same(p, at(a)) || same(p, at(cur)) || same(p, at(c)))
                continue;
              const double t1 = turn(at(a), at(cur), p), t2 = turn(at(cur), at(c), p),
                           t3 = turn(at(c), at(a), p);
              if (leniency == 0 ? (t1 >= 0.0 && t2 >= 0.0 && t3 >= 0.0)
                                : (t1 > 0.0 && t2 > 0.0 && t3 > 0.0))
                ear = false;
            }
      }
      if (!ear && leniency < 2)
      {
        const uint32_t next = nextConvex(c);
        if (within(roundStart, cur, next))
        {
          leniency++;                              // a round with no ear
          escalations++;
          idle = 0;
          cur = roundStart;
        }
        else
          cur = next;
        continue;
      }
      if (!ear)
      {
        cur = c;
        if (++idle >= left)
        {
          leniency++;
          escalations++;
          idle = 0;
        }
        continue;
      }
      emit(a, cur, c);
      after[a] = c;
      before[c] = a;
      alive[cur] = 0;
      convex.erase(cur);
      left--;
      inwardCorner[a] = turn(at(before[a]), at(a), at(after[a])) <= 0.0;
      inwardCorner[c] = turn(at(before[c]), at(c), at(after[c])) <= 0.0;
      for (uint32_t k : {a, c})
      {
        if (inwardCorner[k])
          convex.erase(k);
        else
          convex.insert(k);
      }
      cur = after[c];                              // move on: a fan from one corner is all slivers
      roundStart = cur;
      idle = 0;
      // Back to strict, unless this loop keeps needing leniency: a loop of points in a line
      // would otherwise be searched from scratch for every single triangle.
      leniency = escalations > 32 ? (std::min)(leniency, 2) : 0;
    }
    emit(before[cur], cur, after[cur]);
  }

  // Triangulates the region between the loops: counter-clockwise loops are outlines,
  // clockwise ones the holes in the smallest outline around them. meshPart names, per vertex,
  // the part of the mesh it belongs to: a hole goes to an outline of its own part first.
  void fillLoops(const std::vector<Point>& pts, const std::vector<uint32_t>& meshPart,
                 std::vector<std::vector<uint32_t> >& loops, std::vector<uint32_t>& out)
  {
    std::vector<double> size(loops.size());
    std::vector<size_t> outlines, holes;
    for (size_t k = 0; k < loops.size(); k++)
    {
      size[k] = area2(pts, loops[k]);
      (size[k] >= 0.0 ? outlines : holes).push_back(k);
    }

    std::vector<std::vector<size_t> > holesOf(loops.size());
    std::vector<size_t> strays;
    for (size_t h : holes)
    {
      const std::vector<uint32_t>& hole = loops[h];
      size_t home = loops.size();
      bool homeIsOwn = false;
      for (size_t o : outlines)
      {
        // Three points vote: one of them may lie exactly on the outline.
        int votes = 0;
        for (size_t s = 0; s < 3; s++)
          if (contains(pts, loops[o], pts[hole[s * hole.size() / 3]]))
            votes++;
        if (votes < 2)
          continue;
        // Two thickened shells that overlap (a collar inside a helmet's neck) each show as a
        // ring, and the outline of one may well be the smallest around the hole of the other.
        // The two walls of a shell are one part, joined along its rim, so an outline of the
        // hole's own part wins. Only a hole with none -- a cavity, which is a part of its own
        // -- goes by size alone.
        const bool isOwn = meshPart[loops[o][0]] == meshPart[hole[0]];
        if (home == loops.size() || (isOwn && !homeIsOwn) ||
            (isOwn == homeIsOwn && size[o] < size[home]))
        {
          home = o;
          homeIsOwn = isOwn;
        }
      }
      if (home == loops.size())
        strays.push_back(h);
      else
        holesOf[home].push_back(h);
    }

    auto rightmost = [&](size_t h) -> double
    {
      double x = -std::numeric_limits<double>::infinity();
      for (uint32_t k : loops[h])
        x = (std::max)(x, pts[k].x);
      return x;
    };

    // Which outline a vertex is part of at the moment, to notice a hole that touches it.
    std::vector<size_t> partOf(pts.size(), loops.size());
    for (size_t o : outlines)
    {
      std::vector<uint32_t> outline = loops[o];
      for (uint32_t k : outline)
        partOf[k] = o;
      // From the right: each join then only has to look at what is already part of the
      // outline, never at a hole that is still waiting.
      std::vector<std::pair<double, size_t> > order;
      for (size_t h : holesOf[o])
        order.push_back(std::make_pair(-rightmost(h), h));
      std::sort(order.begin(), order.end());
      for (const std::pair<double, size_t>& entry : order)
      {
        const std::vector<uint32_t>& hole = loops[entry.second];
        // A hole that shares a vertex with the outline (the cut runs through a vertex where
        // the surface pinches) is joined right there. A line drawn to it from elsewhere could
        // fall onto one of its own edges and fill a sliver twice.
        size_t touch = hole.size();
        for (size_t k = 0; k < hole.size() && touch == hole.size(); k++)
          if (partOf[hole[k]] == o)
            touch = k;
        if (touch != hole.size())
          joinAtVertex(pts, outline, hole, touch);
        else if (!joinHole(pts, outline, hole))
        {
          strays.push_back(entry.second);
          continue;
        }
        for (uint32_t k : hole)
          partOf[k] = o;
      }
      clipEars(pts, outline, false, out);
    }

    // A clockwise loop with nothing around it: the mesh is inside out there. Fill it the way
    // it runs, so that at least every edge finds its partner.
    for (size_t h : strays)
    {
      std::vector<uint32_t> reversed(loops[h].rbegin(), loops[h].rend());
      clipEars(pts, reversed, true, out);
    }
  }

  // ---- the cut -------------------------------------------------------------------------

  uint64_t directed(uint32_t from, uint32_t to) { return (uint64_t(from) << 32) | uint64_t(to); }

  struct Half
  {
    MeshOut* mesh;
    std::vector<uint32_t> ofVertex;      // input vertex -> its index here
    std::vector<uint32_t> ofCrossing;    // point on a cut edge -> its index here
    std::vector<uint32_t> source;        // per vertex here: the input vertex, NONE for a cut point
    std::vector<uint32_t> part;          // per vertex here: the part of the input it comes from
    std::vector<unsigned char> onRim;    // per vertex here: it lies on the rim of the input
    std::vector<unsigned char> onPlane;  // per vertex here
  };

  // The parts of a mesh, and where it is open.
  struct Parts
  {
    std::vector<uint32_t> of;            // per vertex: its part, named by one of its vertices
    std::vector<unsigned char> open;     // per part name: it has a rim
    std::vector<unsigned char> rimAt;    // per vertex: a rim edge ends here
    std::vector<uint64_t> rim;           // the rim edges, lower end first, sorted
  };

  // A part is everything connected through shared vertices; the rim is every edge with a
  // triangle on one side only -- the edge of a sheet, or of a hole in a body. Triangles that
  // name a vertex twice are not looked at.
  void findParts(size_t count, const std::vector<uint32_t>& i, Parts& parts)
  {
    std::vector<uint32_t>& partOf = parts.of;
    partOf.resize(count);
    for (size_t k = 0; k < count; k++)
      partOf[k] = uint32_t(k);
    auto root = [&partOf](uint32_t x) -> uint32_t
    {
      while (partOf[x] != x)
      {
        partOf[x] = partOf[partOf[x]];
        x = partOf[x];
      }
      return x;
    };
    // Every edge filed under its lower end, so that counting how often each occurs only ever
    // sorts the handful of edges at one vertex.
    std::vector<size_t> first(count + 1, 0);
    for (size_t t = 0; t + 2 < i.size(); t += 3)
    {
      const uint32_t a = i[t], b = i[t + 1], c = i[t + 2];
      if (a == b || b == c || a == c)
        continue;
      partOf[root(a)] = root(b);
      partOf[root(b)] = root(c);
      first[(std::min)(a, b) + 1]++;
      first[(std::min)(b, c) + 1]++;
      first[(std::min)(c, a) + 1]++;
    }
    for (size_t k = 0; k < count; k++)
    {
      first[k + 1] += first[k];
      partOf[k] = root(uint32_t(k));
    }
    std::vector<uint32_t> otherEnd(first[count]);
    std::vector<size_t> cursor(first.begin(), first.end() - 1);
    for (size_t t = 0; t + 2 < i.size(); t += 3)
    {
      const uint32_t corner[3] = {i[t], i[t + 1], i[t + 2]};
      if (corner[0] == corner[1] || corner[1] == corner[2] || corner[0] == corner[2])
        continue;
      for (int e = 0; e < 3; e++)
      {
        const uint32_t a = corner[e], b = corner[(e + 1) % 3];
        otherEnd[cursor[(std::min)(a, b)]++] = (std::max)(a, b);
      }
    }
    parts.open.assign(count, 0);
    parts.rimAt.assign(count, 0);
    parts.rim.clear();
    for (size_t k = 0; k < count; k++)
    {
      const std::vector<uint32_t>::iterator from = otherEnd.begin() + std::ptrdiff_t(first[k]);
      const std::vector<uint32_t>::iterator to = otherEnd.begin() + std::ptrdiff_t(first[k + 1]);
      std::sort(from, to);
      for (std::vector<uint32_t>::iterator e = from; e != to; ++e)
        if ((e == from || *(e - 1) != *e) && (e + 1 == to || *(e + 1) != *e))
        {
          parts.open[partOf[k]] = 1;
          parts.rimAt[k] = parts.rimAt[*e] = 1;
          parts.rim.push_back(directed(uint32_t(k), *e));
        }
    }
  }

  size_t countOf(const std::vector<uint64_t>& sorted, uint64_t key)
  {
    const std::pair<std::vector<uint64_t>::const_iterator, std::vector<uint64_t>::const_iterator>
      range = std::equal_range(sorted.begin(), sorted.end(), key);
    return size_t(range.second - range.first);
  }

  // Cut edge that mendStretches() left over, led back to where it began along cut edge that
  // did close or along other stretches. Where geosets lie over each other (a body with
  // trousers over its legs), three or four faces meet in one edge, and the cut through such a
  // region is one loop with several arcs between the same two points: one arc closes the
  // loop, the others stay over, and their ends are too far apart for a straight line. The way
  // back is the shortest that keeps off the rim and off the stretch itself, taken first in
  // either direction along those edges: back along the loop's own arc, the ring is the room
  // between the two arcs (the trousers' bulge), and the caps do not lie over each other.
  // A ring must run counter-clockwise, as an outline does: a clockwise one would be taken for
  // a hole and cut out of the cap it lies in. Where that fails (the arc lies inside the loop),
  // the way back goes only in the direction the edges run, which keeps their material inside
  // the ring: the region the other geoset would have made with them, over the loop's own cap.
  // Stretches left over stay in `stretches`.
  void closeAlongCut(const std::vector<Point>& pts, const std::vector<unsigned char>& onRim,
                     std::vector<std::vector<uint32_t> >& stretches,
                     std::vector<std::vector<uint32_t> >& loops)
  {
    if (loops.empty() || stretches.size() > MAX_PAIRED_STRETCHES)
      return;
    // The edges of the loops and of the stretches, sorted by where they start: as they run,
    // and those together with their reverse.
    std::vector<std::pair<uint32_t, uint32_t> > ahead, both;
    for (const std::vector<uint32_t>& loop : loops)
      for (size_t k = 0; k < loop.size(); k++)
        ahead.push_back(std::make_pair(loop[k], loop[(k + 1) % loop.size()]));
    std::vector<std::pair<uint32_t, uint32_t> > inLoops(ahead);
    std::sort(inLoops.begin(), inLoops.end());
    for (const std::vector<uint32_t>& stretch : stretches)
      for (size_t k = 0; k + 1 < stretch.size(); k++)
        ahead.push_back(std::make_pair(stretch[k], stretch[k + 1]));
    both = ahead;
    for (const std::pair<uint32_t, uint32_t>& link : ahead)
      both.push_back(std::make_pair(link.second, link.first));
    for (int pass = 0; pass < 2; pass++)
    {
      std::vector<std::pair<uint32_t, uint32_t> >& links = pass == 0 ? ahead : both;
      std::sort(links.begin(), links.end());
      links.erase(std::unique(links.begin(), links.end()), links.end());
    }
    auto distance = [&pts](uint32_t a, uint32_t b) -> double
    {
      return std::sqrt((pts[a].x - pts[b].x) * (pts[a].x - pts[b].x) +
                       (pts[a].y - pts[b].y) * (pts[a].y - pts[b].y));
    };

    const double never = std::numeric_limits<double>::infinity();
    std::vector<double> reached(pts.size(), never);
    std::vector<uint32_t> cameFrom(pts.size(), NONE);
    std::vector<unsigned char> blocked(pts.size(), 0);
    std::vector<uint32_t> touched;
    typedef std::pair<double, uint32_t> Entry;
    // The stretch closed along `links` (Dijkstra from its end to its beginning), or nothing.
    auto wayBack = [&](const std::vector<uint32_t>& stretch,
                       const std::vector<std::pair<uint32_t, uint32_t> >& links,
                       std::vector<uint32_t>& ring) -> bool
    {
      const uint32_t from = stretch.back(), to = stretch.front();
      std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry> > queue;
      reached[from] = 0.0;
      touched.push_back(from);
      queue.push(Entry(0.0, from));
      while (!queue.empty())
      {
        const Entry entry = queue.top();
        queue.pop();
        if (entry.second == to)
          break;
        if (entry.first > reached[entry.second])
          continue;
        std::vector<std::pair<uint32_t, uint32_t> >::const_iterator link = std::lower_bound(
          links.begin(), links.end(), std::make_pair(entry.second, uint32_t(0)));
        for (; link != links.end() && link->first == entry.second; ++link)
        {
          const uint32_t next = link->second;
          if (blocked[next] || onRim[next] || (entry.second == from && next == to))
            continue;                              // the direct way is the stretch itself
          const double way = entry.first + distance(entry.second, next);
          if (way < reached[next])
          {
            if (reached[next] == never)
              touched.push_back(next);
            reached[next] = way;
            cameFrom[next] = entry.second;
            queue.push(Entry(way, next));
          }
        }
      }
      bool found = reached[to] != never;
      if (found)
      {
        ring = stretch;
        const size_t length = ring.size();
        for (uint32_t k = cameFrom[to]; k != from; k = cameFrom[k])
          ring.push_back(k);
        // The way back was collected from its far end: turn it round.
        std::reverse(ring.begin() + std::ptrdiff_t(length), ring.end());
        found = ring.size() >= 3 && area2(pts, ring) > 0.0;
      }
      for (uint32_t k : touched)
      {
        reached[k] = never;
        cameFrom[k] = NONE;
      }
      touched.clear();
      return found;
    };

    std::vector<std::vector<uint32_t> > rest;
    std::vector<uint32_t> ring;
    for (const std::vector<uint32_t>& stretch : stretches)
    {
      const uint32_t from = stretch.back(), to = stretch.front();
      // A stretch that runs along a loop edge for edge is a face given twice (once more for a
      // second material): the loop already has its cap, and a second would lie on it.
      bool twice = true;
      for (size_t k = 0; twice && k + 1 < stretch.size(); k++)
        twice = std::binary_search(inLoops.begin(), inLoops.end(),
                                   std::make_pair(stretch[k], stretch[k + 1]));
      bool closes = false;
      if (from != to && !onRim[from] && !onRim[to] && !twice)
      {
        for (size_t k = 1; k + 1 < stretch.size(); k++)
          blocked[stretch[k]] = 1;
        closes = wayBack(stretch, both, ring) || wayBack(stretch, ahead, ring);
        for (size_t k = 1; k + 1 < stretch.size(); k++)
          blocked[stretch[k]] = 0;
      }
      if (closes)
        loops.push_back(ring);
      else
        rest.push_back(stretch);
    }
    stretches.swap(rest);
  }

  // What to do with cut edge that did not close into loops. On a thickened piece that is
  // closed but not cleanly so, a stretch that ends close to where it began, or two that each
  // end close to where the other begins, are the faces of a wall whose foot stands on another
  // surface (a flap on a thickened sheet, an edge with three faces). Such stretches are put
  // end to end, the short gaps between them closed with straight lines, and the ring handed
  // on to be filled: a few edges stay open instead of the whole cross-section. A ring is only
  // made when its gaps add up to no more than CRACK_SHARE of its length, and never across a
  // gap that begins or ends on the mesh's own rim (onRim, per vertex): there the surface
  // simply stops -- the cut through a sheet with a slit in it -- and a lid across an open
  // sleeve would be worse than none. Stretches that are left over stay in `stretches`.
  void mendStretches(const MeshOut& mesh, const std::vector<unsigned char>& onRim,
                     std::vector<std::vector<uint32_t> >& stretches,
                     std::vector<std::vector<uint32_t> >& loops)
  {
    auto at = [&mesh](uint32_t k) -> glm::dvec3 { return glm::dvec3(mesh.v[k]); };
    const size_t count = stretches.size();

    std::vector<double> length(count, 0.0);
    for (size_t k = 0; k < count; k++)
      for (size_t e = 0; e + 1 < stretches[k].size(); e++)
        length[k] += glm::length(at(stretches[k][e + 1]) - at(stretches[k][e]));

    // From the end of a stretch on to the nearest beginning -- its own, which closes the ring,
    // or that of another stretch, which is taken in. (The nearest may be no distance away: a
    // walk that entered a stretch in its middle left it in two pieces that share a vertex.)
    // With very many stretches (a mesh in tatters) each is only tried on its own; looking for
    // partners would take too long.
    const bool pairing = count <= MAX_PAIRED_STRETCHES;
    std::vector<unsigned char> taken(count, 0), inRing(count, 0);
    std::vector<size_t> ring;
    for (size_t start = 0; start < count; start++)
    {
      if (taken[start])
        continue;
      ring.assign(1, start);
      inRing[start] = 1;
      double along = length[start], gaps = 0.0;
      bool round = false, acrossRim = false;
      while (!round)
      {
        const uint32_t from = stretches[ring.back()].back();
        const glm::dvec3 end = at(from);
        // A gap may not begin or end on the rim. A stretch that does is no partner at all,
        // or it would be taken as the nearest and spoil a ring that closes without it.
        auto allowed = [&](uint32_t to) { return from == to || (!onRim[from] && !onRim[to]); };
        size_t nearest = start;
        double reach = glm::length(at(stretches[start].front()) - end);
        bool found = allowed(stretches[start].front());
        for (size_t other = 0; pairing && other < count; other++)
        {
          if (taken[other] || inRing[other] || !allowed(stretches[other].front()))
            continue;
          const double distance = glm::length(at(stretches[other].front()) - end);
          if (!found || distance < reach)
          {
            reach = distance;
            nearest = other;
            found = true;
          }
        }
        gaps += reach;
        if (!found)
          acrossRim = true;                        // only the way back over the rim is left
        if (nearest == start)
          round = true;
        else
        {
          ring.push_back(nearest);
          inRing[nearest] = 1;
          along += length[nearest];
        }
      }
      std::vector<uint32_t> joined;
      for (size_t member : ring)
      {
        inRing[member] = 0;
        for (uint32_t vertex : stretches[member])
          if (joined.empty() || joined.back() != vertex)
            joined.push_back(vertex);
      }
      if (joined.size() > 1 && joined.front() == joined.back())
        joined.pop_back();
      if (joined.size() < 3 || acrossRim || gaps > along * CRACK_SHARE)
        continue;                                  // not a ring: all of them stay as they are
      for (size_t member : ring)
        taken[member] = 1;
      loops.push_back(joined);
    }
    std::vector<std::vector<uint32_t> > rest;
    for (size_t k = 0; k < count; k++)
      if (!taken[k])
        rest.push_back(stretches[k]);
    stretches.swap(rest);
  }

  // Closes the cut of one half. faces: the direction the cap looks in. inputInPlane: the
  // directed edges of the input that lie in the plane, sorted. partOpen: per part of the
  // input, whether it has a rim. False when a stretch of the cut edge did not close, or the
  // cut ran through a part that is open elsewhere: what was cut is then not watertight.
  bool closeCut(Half& half, const glm::dvec3& faces, const glm::dvec3& origin,
                const std::vector<uint64_t>& inputInPlane,
                const std::vector<unsigned char>& partOpen)
  {
    MeshOut& mesh = *half.mesh;

    std::vector<uint64_t> have;
    for (size_t t = 0; t + 2 < mesh.i.size(); t += 3)
      for (int e = 0; e < 3; e++)
      {
        const uint32_t a = mesh.i[t + e], b = mesh.i[t + (e + 1) % 3];
        if (half.onPlane[a] && half.onPlane[b])
          have.push_back(directed(a, b));
      }
    std::sort(have.begin(), have.end());

    // An edge in the plane with a triangle on one side only is where the cap has to attach,
    // running the other way.
    std::vector<std::pair<uint32_t, uint32_t> > want;
    for (size_t k = 0; k < have.size();)
    {
      size_t m = k;
      while (m < have.size() && have[m] == have[k])
        m++;
      const uint32_t a = uint32_t(have[k] >> 32), b = uint32_t(have[k] & 0xFFFFFFFFu);
      size_t mine = m - k;
      const size_t paired = countOf(have, directed(b, a));
      if (half.source[a] != NONE && half.source[b] != NONE)
      {
        // An edge the input already had. It is part of the cut only if the input had a
        // triangle on its other side -- one that went to the other half. If not, this is the
        // mesh's own open rim, and a rim is not capped.
        mine = (std::min)(mine, countOf(inputInPlane, directed(half.source[b], half.source[a])));
      }
      for (size_t r = paired; r < mine; r++)
        want.push_back(std::make_pair(b, a));
      k = m;
    }
    if (want.empty())
      return true;
    std::sort(want.begin(), want.end());

    // Chain the edges into loops. A vertex where two loops touch has two ways on; whenever
    // the walk comes back to a vertex it has been at, the stretch since then is one loop.
    const size_t count = mesh.v.size();
    std::vector<uint32_t> first(count + 1, 0);
    // Per vertex: ways out minus ways in. Where an edge has three faces (geosets laid over
    // each other, a flap standing on a surface) or the mesh has a hole, a vertex can have more
    // of one than of the other, and cut edge has to begin or end there.
    std::vector<int64_t> surplus(count, 0);
    for (const std::pair<uint32_t, uint32_t>& edge : want)
    {
      first[edge.first + 1]++;
      surplus[edge.first]++;
      surplus[edge.second]--;
    }
    for (size_t k = 0; k < count; k++)
      first[k + 1] += first[k];
    std::vector<uint32_t> cursor(first.begin(), first.end() - 1);
    std::vector<unsigned char> used(want.size(), 0);
    std::vector<uint32_t> place(count, NONE);
    std::vector<uint32_t> path;
    std::vector<std::vector<uint32_t> > loops;
    std::vector<std::vector<uint32_t> > stretches;           // cut edge that did not close
    bool closed = true;
    // A part with a rim has no inside to close. Its loops are capped all the same -- for a
    // figure with a few holes in its skin that is what is wanted -- but whether a lid across
    // a sheet (an open helmet, a sleeve) is, only the caller can know, so it is told.
    for (const std::pair<uint32_t, uint32_t>& edge : want)
      if (partOpen[half.part[edge.first]])
        closed = false;

    auto wayOn = [&](uint32_t vertex) -> bool
    {
      uint32_t& next = cursor[vertex];
      while (next < first[vertex + 1] && used[next])
        next++;
      return next < first[vertex + 1];
    };
    // Walks on from `start` as long as there is a way on, taking out every loop on the way.
    // What is left at the end runs from `start` into a vertex with no way on: a stretch.
    auto walkFrom = [&](uint32_t start)
    {
      path.assign(1, start);
      place[start] = 0;
      while (wayOn(path.back()))
      {
        const uint32_t edge = cursor[path.back()];
        used[edge] = 1;
        const uint32_t to = want[edge].second;
        if (place[to] == NONE)
        {
          place[to] = uint32_t(path.size());
          path.push_back(to);
          continue;
        }
        const uint32_t from = place[to];
        std::vector<uint32_t> loop(path.begin() + from, path.end());
        for (size_t k = from + 1; k < path.size(); k++)
          place[path[k]] = NONE;
        path.resize(from + 1);
        if (loop.size() >= 3)
          loops.push_back(loop);
        else
          closed = false;
      }
      for (uint32_t k : path)
        place[k] = NONE;
      if (path.size() >= 2)
      {
        surplus[path.front()]--;
        surplus[path.back()]++;
        stretches.push_back(path);
      }
    };
    // Cut edge that cannot close begins where a vertex has ways out to spare, so the walks
    // start there first: each ends where ways out are missing and takes exactly one stretch
    // away. What is left is balanced and comes apart into loops alone. (A walk started
    // anywhere would get stuck at such a vertex in the middle of a loop, and stepping back
    // from there tears the whole cross-section into pieces.)
    for (uint32_t k = 0; k < uint32_t(count); k++)
      while (surplus[k] > 0 && wayOn(k))
        walkFrom(k);
    for (size_t s = 0; s < want.size(); s++)
      if (!used[s])
        walkFrom(want[s].first);
    // Lay the plane flat, seen from the side the cap faces, so that "counter-clockwise" means
    // the same for the 2D fill as for the finished triangles.
    const glm::dvec3 across = std::fabs(faces.x) < 0.9 ? glm::dvec3(1.0, 0.0, 0.0)
                                                       : glm::dvec3(0.0, 1.0, 0.0);
    const glm::dvec3 axisU = glm::normalize(glm::cross(faces, across));
    const glm::dvec3 axisV = glm::cross(faces, axisU);
    std::vector<Point> pts(count);
    for (const std::pair<uint32_t, uint32_t>& edge : want)
      for (int end = 0; end < 2; end++)
      {
        const uint32_t k = end == 0 ? edge.first : edge.second;
        const glm::dvec3 rel = glm::dvec3(mesh.v[k]) - origin;
        pts[k].x = glm::dot(rel, axisU);
        pts[k].y = glm::dot(rel, axisV);
      }

    if (!stretches.empty())
    {
      closed = false;
      mendStretches(mesh, half.onRim, stretches, loops);
      closeAlongCut(pts, half.onRim, stretches, loops);
    }
    fillLoops(pts, half.part, loops, mesh.i);
    return closed;
  }

  // ---- the plan --------------------------------------------------------------------------

  // The six ways to match the axes of a part to those of the bed: TURNS[t][k] is the bed axis
  // that part axis k lies along. As it is first, then turned flat on the bed, then the ways
  // that lay the part on its side.
  const int TURNS[6][3] = {{0, 1, 2}, {1, 0, 2}, {0, 2, 1}, {2, 1, 0}, {1, 2, 0}, {2, 0, 1}};

  // A hair of tolerance: a size that is "exactly the bed" after a float multiplication must
  // not cost a cut.
  const double FIT_SLACK = 1e-6;

  bool roomOnBed(const glm::vec3& bedMm, float marginMm, double room[3])
  {
    if (!std::isfinite(marginMm))
      return false;
    const double margin = marginMm > 0.0f ? double(marginMm) : 0.0;
    for (int k = 0; k < 3; k++)
    {
      if (!std::isfinite(bedMm[k]))
        return false;
      room[k] = double(bedMm[k]) - 2.0 * margin;
      if (!(room[k] > 0.0))
        return false;
    }
    return true;
  }

  // How many equal parts a length needs to fit into the room; 0 for "too many to be meant".
  size_t partsAlong(double length, double room)
  {
    const double ratio = length / room;
    if (ratio <= 1.0 + FIT_SLACK)
      return 1;
    if (!(ratio <= double(MAX_SPLIT_PARTS)))
      return 0;
    return size_t(std::ceil(ratio - FIT_SLACK));
  }
}

bool cutPlane(const std::vector<glm::vec3>& v, const std::vector<uint32_t>& i, glm::vec4 plane,
              MeshOut& below, MeshOut& above, bool* capped)
{
  if (&v == &below.v || &v == &above.v || &i == &below.i || &i == &above.i)
  {
    // The mesh to cut is one of the two that receive the halves: cut a copy of it.
    const std::vector<glm::vec3> points(v);
    const std::vector<uint32_t> indices(i);
    return cutPlane(points, indices, plane, below, above, capped);
  }
  below.v.clear();
  below.i.clear();
  above.v.clear();
  above.i.clear();
  if (capped)
    *capped = false;

  const glm::dvec3 given(plane.x, plane.y, plane.z);
  const double length = glm::length(given);
  if (!(length > 0.0) || !std::isfinite(length) || !std::isfinite(plane.w) || i.size() % 3 != 0)
    return false;
  for (size_t k = 0; k < i.size(); k++)
  {
    const uint32_t index = i[k];
    if (index >= v.size() || !std::isfinite(v[index].x) || !std::isfinite(v[index].y) ||
        !std::isfinite(v[index].z))
      return false;
  }

  try
  {
    const glm::dvec3 normal = given / length;
    const double offset = double(plane.w) / length;

    // Which side each vertex is on: +1 above, -1 below, 0 on the plane.
    glm::dvec3 lowest(std::numeric_limits<double>::infinity());
    glm::dvec3 highest(-std::numeric_limits<double>::infinity());
    for (size_t k = 0; k < i.size(); k++)
    {
      lowest = (glm::min)(lowest, glm::dvec3(v[i[k]]));
      highest = (glm::max)(highest, glm::dvec3(v[i[k]]));
    }
    const double band = i.empty() ? 0.0 : glm::length(highest - lowest) * ON_PLANE_SHARE;
    std::vector<double> height(v.size(), 0.0);
    std::vector<signed char> side(v.size(), 0);
    for (size_t k = 0; k < i.size(); k++)
    {
      const uint32_t index = i[k];
      height[index] = glm::dot(normal, glm::dvec3(v[index])) - offset;
      side[index] = height[index] > band ? 1 : (height[index] < -band ? -1 : 0);
    }

    // What hangs together, and where the mesh is open: the cap has to know which outline a
    // hole belongs to, and the caller whether what was cut can be watertight at all.
    Parts parts;
    findParts(v.size(), i, parts);

    // Where an edge crosses the plane. One point per edge, computed from its lower-numbered
    // end whichever triangle asks first: the triangles on both sides of the edge, and both
    // halves, get the very same point, and so the cut is closed and the halves fit.
    std::unordered_map<uint64_t, uint32_t> crossingOf;
    std::vector<glm::vec3> crossingAt;
    std::vector<uint32_t> crossingPart;                      // per crossing: the part it is on
    std::vector<unsigned char> crossingOnRim;                // per crossing: its edge is rim
    auto crossing = [&](uint32_t a, uint32_t b) -> uint32_t
    {
      const uint32_t lo = (std::min)(a, b), hi = (std::max)(a, b);
      const std::unordered_map<uint64_t, uint32_t>::const_iterator known =
        crossingOf.find(directed(lo, hi));
      if (known != crossingOf.end())
        return known->second;
      const double t = height[lo] / (height[lo] - height[hi]);
      const glm::dvec3 from(v[lo]), to(v[hi]);
      const uint32_t id = uint32_t(crossingAt.size());
      crossingAt.push_back(glm::vec3(from + (to - from) * t));
      crossingPart.push_back(parts.of[lo]);
      crossingOnRim.push_back(
        std::binary_search(parts.rim.begin(), parts.rim.end(), directed(lo, hi)) ? 1 : 0);
      crossingOf.emplace(directed(lo, hi), id);
      return id;
    };

    Half lower, upper;
    lower.mesh = &below;
    upper.mesh = &above;
    lower.ofVertex.assign(v.size(), NONE);
    upper.ofVertex.assign(v.size(), NONE);

    auto vertexIn = [&](Half& half, uint32_t k) -> uint32_t
    {
      if (half.ofVertex[k] == NONE)
      {
        half.ofVertex[k] = uint32_t(half.mesh->v.size());
        half.mesh->v.push_back(v[k]);
        half.source.push_back(k);
        half.part.push_back(parts.of[k]);
        half.onRim.push_back(parts.rimAt[k]);
        half.onPlane.push_back(side[k] == 0 ? 1 : 0);
      }
      return half.ofVertex[k];
    };
    auto crossingIn = [&](Half& half, uint32_t id) -> uint32_t
    {
      if (id >= half.ofCrossing.size())
        half.ofCrossing.resize(size_t(id) + 1, NONE);
      if (half.ofCrossing[id] == NONE)
      {
        half.ofCrossing[id] = uint32_t(half.mesh->v.size());
        half.mesh->v.push_back(crossingAt[id]);
        half.source.push_back(NONE);
        half.part.push_back(crossingPart[id]);
        half.onRim.push_back(crossingOnRim[id]);
        half.onPlane.push_back(1);
      }
      return half.ofCrossing[id];
    };

    std::vector<uint64_t> inputInPlane;
    for (size_t t = 0; t + 2 < i.size(); t += 3)
    {
      const uint32_t corner[3] = {i[t], i[t + 1], i[t + 2]};
      if (corner[0] == corner[1] || corner[1] == corner[2] || corner[0] == corner[2])
        continue;
      const int where[3] = {side[corner[0]], side[corner[1]], side[corner[2]]};
      int ups = 0, downs = 0;
      for (int c = 0; c < 3; c++)
      {
        if (where[c] > 0) ups++;
        if (where[c] < 0) downs++;
        if (where[c] == 0 && where[(c + 1) % 3] == 0)
          inputInPlane.push_back(directed(corner[c], corner[(c + 1) % 3]));
      }

      if (ups > 0 && downs > 0)
      {
        // The plane runs through: each half keeps its part of the triangle, cut along the
        // plane. Three or four corners, written as a fan.
        for (int pass = 0; pass < 2; pass++)
        {
          Half& half = pass == 0 ? upper : lower;
          const int sign = pass == 0 ? 1 : -1;
          uint32_t polygon[4];
          int corners = 0;
          for (int c = 0; c < 3; c++)
          {
            const int here = where[c] * sign, there = where[(c + 1) % 3] * sign;
            if (here >= 0)
              polygon[corners++] = vertexIn(half, corner[c]);
            if (here * there < 0)
              polygon[corners++] = crossingIn(half, crossing(corner[c], corner[(c + 1) % 3]));
          }
          for (int c = 1; c + 1 < corners; c++)
          {
            half.mesh->i.push_back(polygon[0]);
            half.mesh->i.push_back(polygon[c]);
            half.mesh->i.push_back(polygon[c + 1]);
          }
        }
        continue;
      }

      bool toUpper = ups > 0;
      if (ups == 0 && downs == 0)
      {
        // The triangle lies in the plane. Facing along the normal it is the lid of what is
        // below it, facing against it the floor of what is above.
        const glm::dvec3 a(v[corner[0]]), b(v[corner[1]]), c(v[corner[2]]);
        toUpper = !(glm::dot(glm::cross(b - a, c - a), normal) > 0.0);
      }
      Half& half = toUpper ? upper : lower;
      for (int c = 0; c < 3; c++)
        half.mesh->i.push_back(vertexIn(half, corner[c]));
    }
    std::sort(inputInPlane.begin(), inputInPlane.end());

    const glm::dvec3 origin = normal * offset;
    const bool lowerClosed = closeCut(lower, normal, origin, inputInPlane, parts.open);
    const bool upperClosed = closeCut(upper, -normal, origin, inputInPlane, parts.open);
    if (capped)
      *capped = lowerClosed && upperClosed;
    return true;
  }
  catch (const std::bad_alloc&)
  {
    below.v.clear();
    below.i.clear();
    above.v.clear();
    above.i.clear();
    if (capped)
      *capped = false;
    return false;
  }
}

std::vector<glm::vec4> planSplit(glm::vec3 minMm, glm::vec3 maxMm, glm::vec3 bedMm,
                                 float marginMm)
{
  std::vector<glm::vec4> planes;
  double room[3], size[3];
  if (!roomOnBed(bedMm, marginMm, room))
    return planes;
  for (int k = 0; k < 3; k++)
  {
    size[k] = double(maxMm[k]) - double(minMm[k]);
    if (!std::isfinite(minMm[k]) || !std::isfinite(maxMm[k]) || !(size[k] >= 0.0))
      return planes;
  }

  size_t best[3] = {0, 0, 0};
  size_t bestParts = 0, bestCuts = 0;
  for (int t = 0; t < 6; t++)
  {
    size_t parts[3];
    bool possible = true;
    for (int k = 0; k < 3; k++)
    {
      parts[k] = partsAlong(size[k], room[TURNS[t][k]]);
      if (parts[k] == 0)
        possible = false;
    }
    if (!possible)
      continue;
    const size_t total = parts[0] * parts[1] * parts[2];
    const size_t cuts = parts[0] + parts[1] + parts[2] - 3;
    if (bestParts == 0 || total < bestParts || (total == bestParts && cuts < bestCuts))
    {
      bestParts = total;
      bestCuts = cuts;
      for (int k = 0; k < 3; k++)
        best[k] = parts[k];
    }
  }
  if (bestParts == 0 || bestParts > MAX_SPLIT_PARTS)
    return planes;

  for (int k = 0; k < 3; k++)
    for (size_t part = 1; part < best[k]; part++)
    {
      glm::vec4 plane(0.0f);
      plane[k] = 1.0f;
      plane.w = float(double(minMm[k]) + size[k] * double(part) / double(best[k]));
      planes.push_back(plane);
    }
  return planes;
}

bool fitsBed(glm::vec3 sizeMm, glm::vec3 bedMm, float marginMm)
{
  double room[3];
  if (!roomOnBed(bedMm, marginMm, room))
    return false;
  for (int k = 0; k < 3; k++)
    if (!std::isfinite(sizeMm[k]) || sizeMm[k] < 0.0f)
      return false;
  for (int t = 0; t < 6; t++)
  {
    bool fits = true;
    for (int k = 0; k < 3; k++)
      if (double(sizeMm[k]) > room[TURNS[t][k]] * (1.0 + FIT_SLACK))
        fits = false;
    if (fits)
      return true;
  }
  return false;
}

} // namespace PrintCut
