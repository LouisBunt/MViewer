// Tests for the print path's mesh preparation, compiled straight from the engine's plugin
// source (engine/Source/plugins/exporters/stl/PrintRefine.cpp, PrintShell.cpp and PrintCut.cpp,
// with MeshOps.cpp and PrintMesh.cpp for the fixtures and as the judge). Pure C++ and glm like
// stltest and meshtest: no Qt, no game data, no window.
//
// What is proven here is what a wrong rule would silently ruin in a print: that smoothing
// keeps the edges an armour piece lives from, that a thickened sheet is a closed body of
// exactly the wall asked for, that a cut solid is two solids whose volumes add up, and that
// the cut plan is the fewest equal parts. Every expected number below was derived by hand
// from the shape, not copied from a run.
//
//   prepmeshtest
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "glm/glm.hpp"

#include "MeshOps.h"
#include "PrintCut.h"
#include "PrintMesh.h"
#include "PrintRefine.h"
#include "PrintShell.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                \
      failures++;                                                                \
    }                                                                            \
  } while (0)

bool about(double a, double b, double eps = 1e-3) { return std::fabs(a - b) <= eps; }

const double PI = 3.14159265358979323846;
const float WELD = 1e-4f;

// ---- fixtures ------------------------------------------------------------------------------

void quad(PrintMesh::Triangles& t, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c,
          const glm::vec3& d)
{
  const glm::mat4 same(1.0f);
  PrintMesh::appendTriangle(t, same, a, b, c);
  PrintMesh::appendTriangle(t, same, a, c, d);
}

// The six faces of an axis-aligned box; `open` leaves the top (+z) away. Faces point outward,
// or inward for the cavity of a hollow body.
void box(PrintMesh::Triangles& t, const glm::vec3& lo, const glm::vec3& hi, bool inward = false,
         bool open = false, bool tube = false)
{
  glm::vec3 p[8];
  for (int k = 0; k < 8; k++)
    p[k] = glm::vec3(k & 1 ? hi.x : lo.x, k & 2 ? hi.y : lo.y, k & 4 ? hi.z : lo.z);
  // bottom, top, then the four walls
  static const int FACE[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4},
                                 {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
  for (int f = 0; f < 6; f++)
  {
    if (f == 1 && (open || tube)) continue;
    if (f == 0 && tube) continue;
    const int* q = FACE[f];
    if (inward) quad(t, p[q[3]], p[q[2]], p[q[1]], p[q[0]]);
    else quad(t, p[q[0]], p[q[1]], p[q[2]], p[q[3]]);
  }
}

MeshOps::Mesh solidBox(const glm::vec3& lo, const glm::vec3& hi)
{
  PrintMesh::Triangles t;
  box(t, lo, hi);
  return MeshOps::weld(t, WELD);
}

// A solid made of cubes of edge `edge` on a grid: only the faces between a cube and the
// outside are written, each as one quad from grid point to grid point, so that the weld gives
// one watertight surface without a vertex in the middle of a neighbour's edge.
struct Cell { int x, y, z; };
MeshOps::Mesh cubes(const std::vector<Cell>& cells, float edge)
{
  auto filled = [&cells](int x, int y, int z)
  {
    for (const Cell& c : cells)
      if (c.x == x && c.y == y && c.z == z)
        return true;
    return false;
  };
  PrintMesh::Triangles t;
  for (const Cell& c : cells)
  {
    PrintMesh::Triangles one;
    const glm::vec3 lo(float(c.x) * edge, float(c.y) * edge, float(c.z) * edge);
    box(one, lo, lo + glm::vec3(edge));
    // box() writes bottom, top, -y, +y, -x, +x, two triangles each.
    static const int STEP[6][3] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0},
                                   {0, 1, 0},  {-1, 0, 0}, {1, 0, 0}};
    for (int f = 0; f < 6; f++)
      if (!filled(c.x + STEP[f][0], c.y + STEP[f][1], c.z + STEP[f][2]))
      {
        t.push_back(one[size_t(f) * 2]);
        t.push_back(one[size_t(f) * 2 + 1]);
      }
  }
  return MeshOps::weld(t, WELD);
}

// The eight faces of the octahedron with its corners on the axes at distance 1.
MeshOps::Mesh octahedron()
{
  PrintMesh::Triangles t;
  const glm::mat4 same(1.0f);
  for (int k = 0; k < 8; k++)
  {
    const float sx = k & 1 ? -1.0f : 1.0f, sy = k & 2 ? -1.0f : 1.0f, sz = k & 4 ? -1.0f : 1.0f;
    const glm::vec3 x(sx, 0, 0), y(0, sy, 0), z(0, 0, sz);
    if (sx * sy * sz > 0) PrintMesh::appendTriangle(t, same, x, y, z);
    else PrintMesh::appendTriangle(t, same, x, z, y);
  }
  return MeshOps::weld(t, WELD);
}

// A flat disc: a fan of n triangles around the origin, rim at radius 1, facing +z.
MeshOps::Mesh disc(int n)
{
  PrintMesh::Triangles t;
  const glm::mat4 same(1.0f);
  for (int k = 0; k < n; k++)
  {
    const double a = 2.0 * PI * k / n, b = 2.0 * PI * (k + 1) / n;
    PrintMesh::appendTriangle(t, same, glm::vec3(0.0f),
                              glm::vec3(float(std::cos(a)), float(std::sin(a)), 0.0f),
                              glm::vec3(float(std::cos(b)), float(std::sin(b)), 0.0f));
  }
  return MeshOps::weld(t, WELD);
}

// An upright prism over a regular n-gon of radius 1, from z = 0 to z = 2, with the first
// `missing` of its n side faces left out: a solid with a crack, or with a window.
MeshOps::Mesh prism(int n, int missing)
{
  PrintMesh::Triangles t;
  const glm::mat4 same(1.0f);
  for (int k = 0; k < n; k++)
  {
    const double a = 2.0 * PI * k / n, b = 2.0 * PI * (k + 1) / n;
    const glm::vec3 a0(float(std::cos(a)), float(std::sin(a)), 0), a1(a0.x, a0.y, 2);
    const glm::vec3 b0(float(std::cos(b)), float(std::sin(b)), 0), b1(b0.x, b0.y, 2);
    PrintMesh::appendTriangle(t, same, glm::vec3(0, 0, 0), b0, a0);
    PrintMesh::appendTriangle(t, same, glm::vec3(0, 0, 2), a1, b1);
    if (k >= missing)
      quad(t, a0, b0, b1, a1);
  }
  return MeshOps::weld(t, WELD);
}

// A prism 10 high over the outline `ring` (counter-clockwise, every point visible from the
// origin), its ends made as fans from the origin. Indexed by hand, without a weld, so that
// tens of thousands of points cost nothing to build.
MeshOps::Mesh outlinePrism(const std::vector<glm::dvec2>& ring)
{
  MeshOps::Mesh m;
  const uint32_t n = uint32_t(ring.size());
  for (uint32_t k = 0; k < n; k++)
  {
    m.v.push_back(glm::vec3(float(ring[k].x), float(ring[k].y), 0.0f));
    m.v.push_back(glm::vec3(float(ring[k].x), float(ring[k].y), 10.0f));
  }
  m.v.push_back(glm::vec3(0.0f));
  m.v.push_back(glm::vec3(0.0f, 0.0f, 10.0f));
  for (uint32_t k = 0; k < n; k++)
  {
    const uint32_t a = 2 * k, b = 2 * ((k + 1) % n);
    const uint32_t side[12] = {a, b, b + 1, a, b + 1, a + 1, 2 * n, b, a, 2 * n + 1, a + 1, b + 1};
    m.i.insert(m.i.end(), side, side + 12);
  }
  return m;
}

// Twice the area of the outline as the prism stores it, in floats.
double outlineArea(const std::vector<glm::dvec2>& ring)
{
  double sum = 0.0;
  for (size_t k = 0; k < ring.size(); k++)
  {
    const glm::dvec2 p(float(ring[k].x), float(ring[k].y));
    const glm::dvec2 q(float(ring[(k + 1) % ring.size()].x), float(ring[(k + 1) % ring.size()].y));
    sum += p.x * q.y - q.x * p.y;
  }
  return 0.5 * sum;
}

MeshOps::Mesh sheet10()
{
  PrintMesh::Triangles t;
  quad(t, glm::vec3(0, 0, 0), glm::vec3(10, 0, 0), glm::vec3(10, 10, 0), glm::vec3(0, 10, 0));
  return MeshOps::weld(t, WELD);
}

// Half a pipe along y: radius 1, length 4, `segments` flat strips, faces pointing away from
// the axis -- a surface that bends tightly, like the edge of a pauldron.
MeshOps::Mesh halfPipe(int segments)
{
  PrintMesh::Triangles t;
  for (int k = 0; k < segments; k++)
  {
    const double a = PI * k / segments, b = PI * (k + 1) / segments;
    const glm::vec3 a0(float(std::cos(a)), 0, float(std::sin(a))), a1(a0.x, 4, a0.z);
    const glm::vec3 b0(float(std::cos(b)), 0, float(std::sin(b))), b1(b0.x, 4, b0.z);
    quad(t, a0, a1, b1, b0);
  }
  return MeshOps::weld(t, WELD);
}

// The wall of an upright pipe: a regular polygon of `segments` sides and the given radius
// around (centreX, 0), from z = 0 to z = height, open at both ends, faces pointing away from
// the axis.
void pipe(PrintMesh::Triangles& t, int segments, double radius, double centreX, float height)
{
  auto at = [&](int k, float z)
  {
    const double a = 2.0 * PI * (k % segments) / segments;
    return glm::vec3(float(centreX + radius * std::cos(a)), float(radius * std::sin(a)), z);
  };
  for (int k = 0; k < segments; k++)
    quad(t, at(k, 0.0f), at(k + 1, 0.0f), at(k + 1, height), at(k, height));
}

// The cross-section of that pipe once it has a wall behind its faces: the polygon of the
// radius, less the polygon whose sides lie `wall` further in. The wall is measured at right
// angles to the sides, so the inner corners are wall / cos(pi / segments) further in.
double ringArea(int segments, double radius, double wall)
{
  const double inner = radius - wall / std::cos(PI / segments);
  return 0.5 * segments * std::sin(2.0 * PI / segments) * (radius * radius - inner * inner);
}

// ---- judges --------------------------------------------------------------------------------

MeshOps::Mesh mesh(const PrintCut::MeshOut& half)
{
  MeshOps::Mesh m;
  m.v = half.v;
  m.i = half.i;
  return m;
}

size_t triangles(const MeshOps::Mesh& m) { return m.i.size() / 3; }

// Stricter than "no open edge": every edge is walked exactly once in each direction, which
// also says that neighbouring faces agree about which side is outside.
bool sealed(const MeshOps::Mesh& m)
{
  std::map<std::pair<uint32_t, uint32_t>, int> walked;
  for (size_t t = 0; t + 2 < m.i.size(); t += 3)
    for (int e = 0; e < 3; e++)
      walked[std::make_pair(m.i[t + e], m.i[t + (e + 1) % 3])]++;
  if (walked.empty())
    return false;
  for (const auto& entry : walked)
  {
    if (entry.second != 1)
      return false;
    const auto back = walked.find(std::make_pair(entry.first.second, entry.first.first));
    if (back == walked.end() || back->second != 1)
      return false;
  }
  return true;
}

// The same for the edges in the plane z = level only: the cap neither leaves a gap nor lies
// over itself, and no triangle anywhere names a vertex twice. For a solid that touches itself
// along an edge elsewhere, where sealed() rightly says no.
bool cleanAt(const MeshOps::Mesh& m, float level)
{
  std::map<std::pair<uint32_t, uint32_t>, int> walked;
  for (size_t t = 0; t + 2 < m.i.size(); t += 3)
    for (int e = 0; e < 3; e++)
    {
      const uint32_t a = m.i[t + e], b = m.i[t + (e + 1) % 3];
      if (a == b)
        return false;
      if (m.v[a].z == level && m.v[b].z == level)
        walked[std::make_pair(a, b)]++;
    }
  if (walked.empty())
    return false;
  for (const auto& entry : walked)
  {
    const auto back = walked.find(std::make_pair(entry.first.second, entry.first.first));
    if (entry.second != 1 || back == walked.end() || back->second != 1)
      return false;
  }
  return true;
}

double area(const MeshOps::Mesh& m)
{
  double sum = 0.0;
  for (size_t t = 0; t + 2 < m.i.size(); t += 3)
  {
    const glm::dvec3 a(m.v[m.i[t]]), b(m.v[m.i[t + 1]]), c(m.v[m.i[t + 2]]);
    sum += 0.5 * glm::length(glm::cross(b - a, c - a));
  }
  return sum;
}

// Area of the triangles that lie in the plane z = level: the cap of a level cut.
double areaAt(const MeshOps::Mesh& m, float level)
{
  double sum = 0.0;
  for (size_t t = 0; t + 2 < m.i.size(); t += 3)
  {
    const glm::dvec3 a(m.v[m.i[t]]), b(m.v[m.i[t + 1]]), c(m.v[m.i[t + 2]]);
    if (m.v[m.i[t]].z == level && m.v[m.i[t + 1]].z == level && m.v[m.i[t + 2]].z == level)
      sum += 0.5 * glm::length(glm::cross(b - a, c - a));
  }
  return sum;
}

// The same, counting only the triangles that face down (way < 0) or up (way > 0).
double areaFacing(const MeshOps::Mesh& m, float level, double way)
{
  double sum = 0.0;
  for (size_t t = 0; t + 2 < m.i.size(); t += 3)
  {
    const glm::dvec3 a(m.v[m.i[t]]), b(m.v[m.i[t + 1]]), c(m.v[m.i[t + 2]]);
    const double up = 0.5 * glm::cross(b - a, c - a).z;
    if (m.v[m.i[t]].z == level && m.v[m.i[t + 1]].z == level && m.v[m.i[t + 2]].z == level &&
        up * way > 0.0)
      sum += std::fabs(up);
  }
  return sum;
}

// How many triangles in the plane z = level lie over the point (x, y): 0 where the cap has a
// gap, 1 where it covers once.
int coverAt(const MeshOps::Mesh& m, float level, double x, double y)
{
  int count = 0;
  for (size_t t = 0; t + 2 < m.i.size(); t += 3)
  {
    const glm::dvec3 a(m.v[m.i[t]]), b(m.v[m.i[t + 1]]), c(m.v[m.i[t + 2]]);
    if (m.v[m.i[t]].z != level || m.v[m.i[t + 1]].z != level || m.v[m.i[t + 2]].z != level)
      continue;
    const double d1 = (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
    const double d2 = (c.x - b.x) * (y - b.y) - (c.y - b.y) * (x - b.x);
    const double d3 = (a.x - c.x) * (y - c.y) - (a.y - c.y) * (x - c.x);
    if ((d1 > 0.0 && d2 > 0.0 && d3 > 0.0) || (d1 < 0.0 && d2 < 0.0 && d3 < 0.0))
      count++;
  }
  return count;
}

struct Box { glm::vec3 lo, hi; };
Box extent(const MeshOps::Mesh& m)
{
  Box b;
  b.lo = glm::vec3((std::numeric_limits<float>::max)());
  b.hi = glm::vec3(-(std::numeric_limits<float>::max)());
  for (uint32_t k : m.i)
  {
    b.lo = (glm::min)(b.lo, m.v[k]);
    b.hi = (glm::max)(b.hi, m.v[k]);
  }
  return b;
}

glm::vec4 levelAt(float z) { return glm::vec4(0, 0, 1, z); }

// ---- smoothing -----------------------------------------------------------------------------

void testRefineCounts()
{
  // Each level makes four triangles of one. For a closed surface the vertex count follows
  // from Euler's formula: V = F / 2 + 2.
  MeshOps::Mesh m = solidBox(glm::vec3(-1), glm::vec3(1));
  CHECK(m.v.size() == 8 && triangles(m) == 12);
  const std::vector<glm::vec3> corners = m.v;
  CHECK(PrintRefine::loopSubdivide(m.v, m.i, 1));
  CHECK(triangles(m) == 48 && m.v.size() == 26);
  CHECK(PrintRefine::loopSubdivide(m.v, m.i, 2));
  CHECK(triangles(m) == 768 && m.v.size() == 386);
  CHECK(sealed(m));
  CHECK(MeshOps::components(m) == 1);
  // The vertices it started with are still the first ones.
  bool kept = true;
  for (size_t k = 0; k < corners.size(); k++)
    if (m.v[k] != corners[k])
      kept = false;
  CHECK(kept);
}

void testRefineKeepsCreases()
{
  // Every edge of a cube is a 90 degree crease and every corner the meeting of three: nothing
  // may move. Volume 2^3 = 8, bounds -1..1, after three levels.
  MeshOps::Mesh sharp = solidBox(glm::vec3(-1), glm::vec3(1));
  CHECK(PrintRefine::loopSubdivide(sharp.v, sharp.i, 3));
  CHECK(triangles(sharp) == 12 * 64);
  CHECK(about(MeshOps::volume(sharp), 8.0, 1e-4));
  const Box b = extent(sharp);
  CHECK(b.lo == glm::vec3(-1) && b.hi == glm::vec3(1));
  CHECK(about(area(sharp), 24.0, 1e-3));

  // The same cube with the crease rule switched off rounds into a pebble: this is what the
  // rule is there to prevent.
  MeshOps::Mesh blob = solidBox(glm::vec3(-1), glm::vec3(1));
  CHECK(PrintRefine::loopSubdivide(blob.v, blob.i, 3, 180.0f));
  CHECK(sealed(blob));
  CHECK(MeshOps::volume(blob) < 6.0 && MeshOps::volume(blob) > 2.0);

  // A crease angle of zero keeps every facet: the mesh only gets finer.
  MeshOps::Mesh fine = octahedron();
  CHECK(PrintRefine::loopSubdivide(fine.v, fine.i, 2, 0.0f));
  CHECK(triangles(fine) == 8 * 16);
  CHECK(about(MeshOps::volume(fine), 4.0 / 3.0, 1e-5));
}

void testRefineSmoothRule()
{
  // The octahedron has four edges at every corner, and its faces meet at 70.5 degrees.
  // With the default 35 degrees every edge is a crease: volume stays 4/3.
  MeshOps::Mesh kept = octahedron();
  CHECK(kept.v.size() == 6 && triangles(kept) == 8);
  CHECK(PrintRefine::loopSubdivide(kept.v, kept.i, 1));
  CHECK(about(MeshOps::volume(kept), 4.0 / 3.0, 1e-5));

  // With creases off, Loop's rules by hand: a corner (1,0,0) has 4 neighbours that sum to
  // zero, weight 3/32 each, so it moves to (1 - 4 * 3/32) = 5/8 on its axis. The new point on
  // the edge to (0,1,0) is 3/8 * (1,1,0) + 1/8 * ((0,0,1) + (0,0,-1)) = (3/8, 3/8, 0).
  // One octant of the result is the fan from the origin over four triangles:
  //   three of [(5/8,0,0), (3/8,3/8,0), (3/8,0,3/8)]: det = 5/8 * 9/64        = 45/512
  //   one of   [(3/8,3/8,0), (0,3/8,3/8), (3/8,0,3/8)]: det = 2 * 3/8 * 9/64  = 54/512
  //   volume = (3 * 45 + 54) / 512 / 6 = 63/1024, times 8 octants = 63/128.
  MeshOps::Mesh smooth = octahedron();
  CHECK(PrintRefine::loopSubdivide(smooth.v, smooth.i, 1, 180.0f));
  CHECK(triangles(smooth) == 32 && smooth.v.size() == 18);
  CHECK(sealed(smooth));
  CHECK(about(MeshOps::volume(smooth), 63.0 / 128.0, 1e-6));
  bool cornersMoved = true, edgesPlaced = true;
  for (size_t k = 0; k < smooth.v.size(); k++)
  {
    const double r = glm::length(glm::dvec3(smooth.v[k]));
    if (k < 6 && !about(r, 0.625, 1e-6)) cornersMoved = false;
    if (k >= 6 && !about(r, 0.375 * std::sqrt(2.0), 1e-6)) edgesPlaced = false;
  }
  CHECK(cornersMoved);
  CHECK(edgesPlaced);

  // Three edges at a corner take Warren's weight 3/16, not 3/(8 n). The tetrahedron with the
  // corners (1,1,1), (1,-1,-1), (-1,1,-1), (-1,-1,1): a corner's three neighbours sum to -p,
  // so it moves to (1 - 9/16) p - 3/16 p = p / 4 (with 3/(8 n) = 1/8 it would be p / 2). The
  // new point on an edge is 3/8 (a + b) + 1/8 (c + d) = (a + b) / 4, as c + d = -(a + b):
  // the six of them are (+-1/2, 0, 0) and so on, an octahedron of volume 1/6, and over four of
  // its faces (the plane x + y + z = 1/2 for the first) stands a corner, 1 / (4 sqrt 3)
  // above a face of area sqrt(3) / 8: 1/96 each. 5/24 in all.
  MeshOps::Mesh tetra;
  tetra.v = {glm::vec3(1, 1, 1), glm::vec3(1, -1, -1), glm::vec3(-1, 1, -1), glm::vec3(-1, -1, 1)};
  tetra.i = {0, 1, 2, 0, 3, 1, 0, 2, 3, 1, 3, 2};
  CHECK(about(MeshOps::volume(tetra), 8.0 / 3.0, 1e-6));
  CHECK(PrintRefine::loopSubdivide(tetra.v, tetra.i, 1, 180.0f));
  CHECK(triangles(tetra) == 16 && tetra.v.size() == 10 && sealed(tetra));
  for (size_t k = 0; k < 4; k++)
    CHECK(about(glm::length(glm::dvec3(tetra.v[k])), std::sqrt(3.0) / 4.0, 1e-6));
  for (size_t k = 4; k < tetra.v.size(); k++)
    CHECK(about(glm::length(glm::dvec3(tetra.v[k])), 0.5, 1e-6));
  CHECK(about(MeshOps::volume(tetra), 5.0 / 24.0, 1e-6));
}

void testRefineRim()
{
  // A flat square sheet: its corners turn by 90 degrees and stay, its edges are straight and
  // stay straight. The outline, and with it the area of 100, is kept.
  MeshOps::Mesh sheet = sheet10();
  CHECK(PrintRefine::loopSubdivide(sheet.v, sheet.i, 2));
  CHECK(triangles(sheet) == 2 * 16);
  CHECK(about(area(sheet), 100.0, 1e-3));
  CHECK(MeshOps::openEdges(sheet) == 4 * 4);       // each side of the square is now four edges

  // A disc of 12: the rim turns by 30 degrees at each vertex, less than the 35 of the
  // default, so it is smoothed as a curve. A rim vertex moves to 3/4 of itself plus 1/8 of
  // each neighbour: radius 3/4 + 1/4 * cos(30). The new rim points sit in the middle of the
  // old chords: radius cos(15). The result is a 24-gon with those radii alternating.
  MeshOps::Mesh round = disc(12);
  CHECK(PrintRefine::loopSubdivide(round.v, round.i, 1));
  const double r1 = 0.75 + 0.25 * std::cos(PI / 6.0), r2 = std::cos(PI / 12.0);
  CHECK(about(area(round), 12.0 * r1 * r2 * std::sin(PI / 12.0), 1e-5));

  // A disc of 8 turns by 45 degrees at each rim vertex: corners, which stay. Area unchanged,
  // 8 triangles of sin(45) / 2.
  MeshOps::Mesh octagon = disc(8);
  CHECK(PrintRefine::loopSubdivide(octagon.v, octagon.i, 1));
  CHECK(about(area(octagon), 4.0 * std::sin(PI / 4.0), 1e-5));

  // The same octagon with the crease angle raised to 50 is a curve again.
  MeshOps::Mesh softer = disc(8);
  CHECK(PrintRefine::loopSubdivide(softer.v, softer.i, 1, 50.0f));
  const double s1 = 0.75 + 0.25 * std::cos(PI / 4.0), s2 = std::cos(PI / 8.0);
  CHECK(about(area(softer), 8.0 * s1 * s2 * std::sin(PI / 8.0), 1e-5));
}

void testRefineTwoSidedSheet()
{
  // The disc of 12 with every triangle twice, back to back -- what old helmets do where their
  // inside can be seen. It is smoothed like the single disc above, both sides alike: twice
  // the area, still back to back (no edge with a triangle on one side only), four times the
  // triangles. Treated as 24 separate triangles on edges with four faces it would only be cut
  // finer and keep the area of the 12-gon, 2 * 12 * sin(30) / 2 = 6.
  MeshOps::Mesh both = disc(12);
  const std::vector<uint32_t> front = both.i;
  for (size_t t = 0; t + 2 < front.size(); t += 3)
  {
    both.i.push_back(front[t]);
    both.i.push_back(front[t + 2]);
    both.i.push_back(front[t + 1]);
  }
  CHECK(PrintRefine::loopSubdivide(both.v, both.i, 1));
  CHECK(triangles(both) == 24 * 4);
  CHECK(MeshOps::openEdges(both) == 0);
  const double r1 = 0.75 + 0.25 * std::cos(PI / 6.0), r2 = std::cos(PI / 12.0);
  CHECK(about(area(both), 2.0 * 12.0 * r1 * r2 * std::sin(PI / 12.0), 1e-5));

  // Faces wound against each other bend as if one were turned over. The octahedron with half
  // of its faces the wrong way round, creases off, gets the same points as the proper one in
  // testRefineSmoothRule(). Its area, per octant: three triangles with the corners (5/8,0,0),
  // (3/8,3/8,0), (3/8,0,3/8) -- cross product (9, 6, 6) / 64, area sqrt(153) / 128 -- and one
  // equilateral triangle of side 3 * sqrt(2) / 8, area sqrt(3) / 4 * 18 / 64.
  MeshOps::Mesh twisted = octahedron();
  const size_t wrongWay[4] = {1, 2, 4, 7};
  for (size_t f : wrongWay)
    std::swap(twisted.i[f * 3 + 1], twisted.i[f * 3 + 2]);
  CHECK(PrintRefine::loopSubdivide(twisted.v, twisted.i, 1, 180.0f));
  CHECK(about(area(twisted), 8.0 * (3.0 * std::sqrt(153.0) / 128.0 + std::sqrt(3.0) * 18.0 / 256.0),
              1e-5));

  // The same at the default crease angle, where it decides something: the flat disc of 12
  // with one triangle the wrong way round. Its two spokes are still flat, not folds of 180
  // degrees, so the disc is smoothed like the proper one of testRefineRim(): the rim becomes
  // the same curve, and the new point on every spoke is pulled outward by the two rim corners
  // beside it -- 3/8 of the spoke's end plus 1/8 of each neighbour, radius 3/8 + cos(30) / 4.
  // Taken for folds, the two spokes would keep their midpoints at 1/2 and pin their corners.
  MeshOps::Mesh miswound = disc(12);
  CHECK(miswound.v.size() == 13 && miswound.v[0] == glm::vec3(0.0f));
  std::swap(miswound.i[4], miswound.i[5]);
  CHECK(PrintRefine::loopSubdivide(miswound.v, miswound.i, 1));
  CHECK(about(area(miswound), 12.0 * r1 * r2 * std::sin(PI / 12.0), 1e-5));
  // The centre is vertex 0, so the spokes are the first twelve edges and their new points the
  // first twelve new vertices.
  CHECK(miswound.v.size() == 13 + 24);
  bool spokes = miswound.v.size() == 13 + 24;
  for (size_t k = 13; spokes && k < 25; k++)
    if (!about(glm::length(glm::dvec3(miswound.v[k])), 0.375 + 0.25 * std::cos(PI / 6.0), 1e-6))
      spokes = false;
  CHECK(spokes);
}

void testRefineRefusals()
{
  const MeshOps::Mesh cube = solidBox(glm::vec3(-1), glm::vec3(1));

  // The limit counts the triangles of the result: 12 * 4^3 = 768.
  MeshOps::Mesh m = cube;
  CHECK(!PrintRefine::loopSubdivide(m.v, m.i, 3, 35.0f, 767));
  CHECK(m.v == cube.v && m.i == cube.i);
  CHECK(PrintRefine::loopSubdivide(m.v, m.i, 3, 35.0f, 768));
  CHECK(triangles(m) == 768);

  m = cube;
  CHECK(PrintRefine::loopSubdivide(m.v, m.i, 0));
  CHECK(m.v == cube.v && m.i == cube.i);
  CHECK(!PrintRefine::loopSubdivide(m.v, m.i, -1));
  CHECK(!PrintRefine::loopSubdivide(m.v, m.i, 1, std::numeric_limits<float>::quiet_NaN()));
  CHECK(m.v == cube.v && m.i == cube.i);

  MeshOps::Mesh broken = cube;
  broken.i[5] = 99;                                // no such vertex
  const MeshOps::Mesh before = broken;
  CHECK(!PrintRefine::loopSubdivide(broken.v, broken.i, 1));
  CHECK(broken.v == before.v && broken.i == before.i);

  broken = cube;
  broken.i.pop_back();                             // not whole triangles
  CHECK(!PrintRefine::loopSubdivide(broken.v, broken.i, 1));

  broken = cube;
  broken.v[3].y = std::numeric_limits<float>::infinity();
  CHECK(!PrintRefine::loopSubdivide(broken.v, broken.i, 1));

  // Three triangles on one edge (a fin) cannot be smoothed across; they are refined as they
  // are, without a crash and without losing one.
  MeshOps::Mesh fin;
  fin.v = {glm::vec3(0, 0, 0), glm::vec3(0, 0, 1), glm::vec3(1, 0, 0), glm::vec3(0, 1, 0),
           glm::vec3(-1, -1, 0)};
  fin.i = {0, 1, 2, 0, 1, 3, 0, 1, 4};
  CHECK(PrintRefine::loopSubdivide(fin.v, fin.i, 2));
  CHECK(triangles(fin) == 3 * 16);
  CHECK(about(area(fin), 0.5 + 0.5 + 0.5 * std::sqrt(2.0), 1e-5));

  // A triangle that names a vertex twice is dropped, the rest refined.
  MeshOps::Mesh doubled = cube;
  doubled.i.push_back(0);
  doubled.i.push_back(0);
  doubled.i.push_back(1);
  CHECK(PrintRefine::loopSubdivide(doubled.v, doubled.i, 1));
  CHECK(triangles(doubled) == 48);

  // With no triangle at all, or none that has an area, there is nothing to refine -- and
  // nothing that could grow past the limit and end the count of levels early. A number of
  // levels nobody checked must not be counted through: the answer comes at once.
  const std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
  MeshOps::Mesh nothing;
  CHECK(PrintRefine::loopSubdivide(nothing.v, nothing.i, 100000000));
  CHECK(nothing.v.empty() && nothing.i.empty());
  MeshOps::Mesh sliver;
  sliver.v = {glm::vec3(0, 0, 0), glm::vec3(1, 0, 0), glm::vec3(0, 1, 0)};
  sliver.i = {0, 0, 1};
  CHECK(PrintRefine::loopSubdivide(sliver.v, sliver.i, 100000000));
  CHECK(sliver.v.size() == 3 && sliver.i.empty());
  CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(1));
}

// ---- wall ----------------------------------------------------------------------------------

void testShellSheet()
{
  // A 10 x 10 sheet with a wall of 1.2: a slab of 10 * 10 * 1.2 = 120. Two faces of two
  // triangles and four rim edges with two triangles each: 12 triangles on 8 vertices.
  const MeshOps::Mesh flat = sheet10();
  MeshOps::Mesh in = flat;
  std::string warn = "old";
  CHECK(PrintShell::offsetShell(in.v, in.i, 1.2f, true, &warn));
  CHECK(warn.empty());
  CHECK(sealed(in));
  CHECK(triangles(in) == 12 && in.v.size() == 8);
  CHECK(about(MeshOps::volume(in), 120.0, 1e-3));
  // The sheet faces +z; the wall grows behind it and the sheet itself has not moved.
  Box b = extent(in);
  CHECK(about(b.lo.z, -1.2, 1e-5) && about(b.hi.z, 0.0, 1e-6));
  bool kept = true;
  for (size_t k = 0; k < flat.v.size(); k++)
    if (in.v[k] != flat.v[k])
      kept = false;
  CHECK(kept);

  // Outward: the same slab on the other side, and still wound outward (positive volume).
  MeshOps::Mesh out = flat;
  CHECK(PrintShell::offsetShell(out.v, out.i, 1.2f, false, &warn));
  CHECK(warn.empty());
  CHECK(sealed(out));
  CHECK(about(MeshOps::volume(out), 120.0, 1e-3));
  b = extent(out);
  CHECK(about(b.lo.z, 0.0, 1e-6) && about(b.hi.z, 1.2, 1e-5));

  // Smoothed first, then thickened -- the order of the pipeline. Still 120.
  MeshOps::Mesh fine = flat;
  CHECK(PrintRefine::loopSubdivide(fine.v, fine.i, 2));
  CHECK(PrintShell::offsetShell(fine.v, fine.i, 1.2f, true, nullptr));
  CHECK(sealed(fine));
  CHECK(about(MeshOps::volume(fine), 120.0, 1e-2));
  CHECK(triangles(fine) == 32 + 32 + 16 * 2);
}

void testShellFold()
{
  // Two 10 x 10 flanges at a right angle: one in the plane z = 0 facing +z, one in the plane
  // x = 0 facing +x. The wall has to be full on both flanks, so along the fold the second
  // surface lies a whole wall away in x AND in z.
  // Inward (behind both faces), cross-section in x/z: two strips of 10 * t and the corner
  // square t * t. Length 10 in y. For t = 1: 10 * (20 + 1) = 210.
  // Outward (in front of both): the strips overlap in the corner square: 10 * (20 - 1) = 190.
  PrintMesh::Triangles t;
  quad(t, glm::vec3(0, 0, 0), glm::vec3(10, 0, 0), glm::vec3(10, 10, 0), glm::vec3(0, 10, 0));
  quad(t, glm::vec3(0, 0, 0), glm::vec3(0, 10, 0), glm::vec3(0, 10, 10), glm::vec3(0, 0, 10));
  const MeshOps::Mesh fold = MeshOps::weld(t, WELD);
  CHECK(fold.v.size() == 6);

  MeshOps::Mesh in = fold;
  std::string warn;
  CHECK(PrintShell::offsetShell(in.v, in.i, 1.0f, true, &warn));
  CHECK(warn.empty());
  CHECK(sealed(in));
  CHECK(about(MeshOps::volume(in), 210.0, 1e-3));
  const Box b = extent(in);
  CHECK(about(b.lo.x, -1.0, 1e-5) && about(b.lo.z, -1.0, 1e-5));

  MeshOps::Mesh out = fold;
  CHECK(PrintShell::offsetShell(out.v, out.i, 1.0f, false, &warn));
  CHECK(sealed(out));
  CHECK(about(MeshOps::volume(out), 190.0, 1e-3));
}

void testShellCup()
{
  // A 4 x 4 x 4 box without its lid, wall 1 inward: the cavity is 2 x 2 wide and reaches from
  // the floor's inner side at z = 1 up to the rim at z = 4. Volume 64 - 2 * 2 * 3 = 52.
  // Triangles: 10 outside, 10 inside, 4 rim edges with two each.
  PrintMesh::Triangles t;
  box(t, glm::vec3(0), glm::vec3(4), false, true);
  MeshOps::Mesh cup = MeshOps::weld(t, WELD);
  CHECK(MeshOps::openEdges(cup) == 4);
  std::string warn;
  CHECK(PrintShell::offsetShell(cup.v, cup.i, 1.0f, true, &warn));
  CHECK(warn.empty());
  CHECK(sealed(cup));
  CHECK(triangles(cup) == 28 && cup.v.size() == 16);
  CHECK(about(MeshOps::volume(cup), 52.0, 1e-3));
  CHECK(MeshOps::components(cup) == 1);
}

void testShellLeavesSolidsAlone()
{
  // A closed box and a loose sheet in one mesh: only the sheet gets a wall. 24 + 120.
  PrintMesh::Triangles t;
  box(t, glm::vec3(20, 0, 0), glm::vec3(22, 3, 4));
  quad(t, glm::vec3(0, 0, 0), glm::vec3(10, 0, 0), glm::vec3(10, 10, 0), glm::vec3(0, 10, 0));
  MeshOps::Mesh m = MeshOps::weld(t, WELD);
  CHECK(m.v.size() == 12);
  CHECK(PrintShell::offsetShell(m.v, m.i, 1.2f, true, nullptr));
  CHECK(sealed(m));
  CHECK(m.v.size() == 16 && triangles(m) == 12 + 12);
  CHECK(about(MeshOps::volume(m), 144.0, 1e-3));
  CHECK(MeshOps::components(m) == 2);

  // Nothing open at all: unchanged, and that is a success.
  const MeshOps::Mesh solid = solidBox(glm::vec3(0), glm::vec3(2, 3, 4));
  MeshOps::Mesh same = solid;
  std::string warn = "old";
  CHECK(PrintShell::offsetShell(same.v, same.i, 1.0f, true, &warn));
  CHECK(warn.empty());
  CHECK(same.v == solid.v && same.i == solid.i);

  // A closed plate of wearable size, 1000 x 1000 x 2 mm, is a body and not two sides of a
  // skin: it holds 2e6 mm^3, 2 mm on average (twice the volume over the area), although that
  // is little against its area to the power of 3/2. No word about it.
  const MeshOps::Mesh plate = solidBox(glm::vec3(0), glm::vec3(1000, 1000, 2));
  same = plate;
  CHECK(PrintShell::offsetShell(same.v, same.i, 2.0f, true, &warn));
  CHECK(warn.empty());
  CHECK(same.v == plate.v && same.i == plate.i);
  // The same for a sheet of that size given its wall, then handed in again.
  PrintMesh::Triangles wide;
  quad(wide, glm::vec3(0, 0, 0), glm::vec3(1000, 0, 0), glm::vec3(1000, 1000, 0),
       glm::vec3(0, 1000, 0));
  MeshOps::Mesh cloak = MeshOps::weld(wide, WELD);
  CHECK(PrintShell::offsetShell(cloak.v, cloak.i, 2.0f, true, &warn) && warn.empty());
  CHECK(about(MeshOps::volume(cloak), 2.0e6, 1.0));
  const MeshOps::Mesh thick = cloak;
  CHECK(PrintShell::offsetShell(cloak.v, cloak.i, 2.0f, true, &warn));
  CHECK(warn.empty());
  CHECK(cloak.v == thick.v && cloak.i == thick.i);

  // Parts hang together through edges, not through a vertex alone: a cube of 10 with a loose
  // triangle on one of its corners keeps its inside (1000), and the triangle (area 50) gets
  // its wall of 1 behind it: 1050 in all.
  PrintMesh::Triangles corner;
  box(corner, glm::vec3(0), glm::vec3(10));
  PrintMesh::appendTriangle(corner, glm::mat4(1.0f), glm::vec3(10, 10, 10),
                            glm::vec3(20, 10, 10), glm::vec3(10, 20, 10));
  MeshOps::Mesh gem = MeshOps::weld(corner, WELD);
  CHECK(gem.v.size() == 10);
  CHECK(PrintShell::offsetShell(gem.v, gem.i, 1.0f, true, &warn));
  CHECK(warn.empty());
  CHECK(about(MeshOps::volume(gem), 1050.0, 1e-3));
  CHECK(MeshOps::openEdges(gem) == 0 && triangles(gem) == 12 + 1 + 1 + 3 * 2);

  // Nor through an edge that has three or more faces: a stud of 2 x 2 x 2 set into a hole of
  // a sheet (10 x 10 with the hole 4..6 x 4..6) on the very ring of edges around the hole.
  // The stud stays solid (8); the sheet is open along the ring as well as outside, and its
  // wall of 1, behind it and away from the stud, is closed along both: 96 more.
  PrintMesh::Triangles studded;
  const float line[4] = {0, 4, 6, 10};
  for (int a = 0; a < 3; a++)
    for (int b = 0; b < 3; b++)
      if (a != 1 || b != 1)
        quad(studded, glm::vec3(line[a], line[b], 0), glm::vec3(line[a + 1], line[b], 0),
             glm::vec3(line[a + 1], line[b + 1], 0), glm::vec3(line[a], line[b + 1], 0));
  box(studded, glm::vec3(4, 4, 0), glm::vec3(6, 6, 2));
  MeshOps::Mesh stud = MeshOps::weld(studded, WELD);
  CHECK(MeshOps::openEdges(stud) == 4 * 3);
  CHECK(PrintShell::offsetShell(stud.v, stud.i, 1.0f, true, &warn));
  CHECK(warn.find("Kanten nicht sauber geschlossen") != std::string::npos);   // the ring
  CHECK(MeshOps::openEdges(stud) == 0);
  CHECK(about(MeshOps::volume(stud), 8.0 + 96.0, 1e-3));
  CHECK(extent(stud).lo.z == -1.0f && extent(stud).hi.z == 2.0f);
}

void testShellTwoSidedSheet()
{
  // What game helmets do where their inside can be seen: every triangle twice, back to back
  // on the same vertices. No edge is open, yet nothing is enclosed. It is one sheet and gets
  // one wall: the 10 x 10 sheet at 1.2 is the same slab of 120 as before, 12 triangles on 8
  // vertices, whichever of the two sides comes first in the file.
  for (int backFirst = 0; backFirst < 2; backFirst++)
  {
    MeshOps::Mesh both = sheet10();
    const std::vector<uint32_t> front = both.i;
    std::vector<uint32_t> back;
    for (size_t t = 0; t + 2 < front.size(); t += 3)
    {
      back.push_back(front[t]);
      back.push_back(front[t + 2]);
      back.push_back(front[t + 1]);
    }
    both.i = backFirst ? back : front;
    both.i.insert(both.i.end(), backFirst ? front.begin() : back.begin(),
                  backFirst ? front.end() : back.end());
    CHECK(MeshOps::openEdges(both) == 0);
    CHECK(about(MeshOps::volume(both), 0.0, 1e-6));
    std::string warn;
    CHECK(PrintShell::offsetShell(both.v, both.i, 1.2f, true, &warn));
    CHECK(warn.empty());
    CHECK(sealed(both));
    CHECK(triangles(both) == 12 && both.v.size() == 8);
    CHECK(about(MeshOps::volume(both), 120.0, 1e-3));
    // The wall lies behind the side that came first.
    const Box b = extent(both);
    CHECK(about(b.lo.z, backFirst ? 0.0 : -1.2, 1e-5));
    CHECK(about(b.hi.z, backFirst ? 1.2 : 0.0, 1e-5));
  }

  // A two-sided flap on a one-sided sheet. Of the flap's two triangles one is stored back
  // first and the other front first, so the two that are kept disagree with each other. Both
  // are turned to run on from the sheet the flap hangs on, and the whole is one slab again:
  // 20 x 10 at 1.0 is 200, behind the side the sheet faces.
  PrintMesh::Triangles t;
  quad(t, glm::vec3(0, 0, 0), glm::vec3(10, 0, 0), glm::vec3(10, 10, 0), glm::vec3(0, 10, 0));
  MeshOps::Mesh flap = MeshOps::weld(t, WELD);
  // The sheet's corners are 0 (0,0), 1 (10,0), 2 (10,10), 3 (0,10); it faces +z.
  flap.v.push_back(glm::vec3(20, 0, 0));           // 4
  flap.v.push_back(glm::vec3(20, 10, 0));          // 5
  const uint32_t more[12] = {1, 5, 4,              // lower triangle, facing -z
                             1, 5, 2,              // upper triangle, facing +z
                             1, 4, 5,              // lower triangle, facing +z
                             1, 2, 5};             // upper triangle, facing -z
  flap.i.insert(flap.i.end(), more, more + 12);
  std::string warn;
  CHECK(PrintShell::offsetShell(flap.v, flap.i, 1.0f, true, &warn));
  CHECK(warn.empty());
  CHECK(sealed(flap));
  CHECK(about(MeshOps::volume(flap), 200.0, 1e-3));
  CHECK(about(extent(flap).lo.z, -1.0, 1e-5) && about(extent(flap).hi.z, 0.0, 1e-5));

  // The same face twice the same way round (a second material) is one face, too.
  MeshOps::Mesh twice = sheet10();
  twice.i.insert(twice.i.end(), twice.i.begin(), twice.i.begin() + 6);
  CHECK(PrintShell::offsetShell(twice.v, twice.i, 1.2f, true, &warn));
  CHECK(sealed(twice));
  CHECK(triangles(twice) == 12);
  CHECK(about(MeshOps::volume(twice), 120.0, 1e-3));
}

void testShellClosedTwoSided()
{
  // A closed box that has both of its sides -- a lantern whose inside can be seen -- with the
  // inward copies first in the file. No edge is open, so no wall is built; but one of the two
  // sides has to go and the one that stays has to face outward: the solid 2 * 3 * 4 = 24, on
  // the 8 vertices and 12 triangles of a box.
  const MeshOps::Mesh solid = solidBox(glm::vec3(0), glm::vec3(2, 3, 4));
  MeshOps::Mesh lantern;
  lantern.v = solid.v;
  for (size_t t = 0; t + 2 < solid.i.size(); t += 3)
  {
    lantern.i.push_back(solid.i[t]);
    lantern.i.push_back(solid.i[t + 2]);
    lantern.i.push_back(solid.i[t + 1]);
  }
  lantern.i.insert(lantern.i.end(), solid.i.begin(), solid.i.end());
  CHECK(MeshOps::openEdges(lantern) == 0 && about(MeshOps::volume(lantern), 0.0, 1e-6));

  MeshOps::Mesh alone = lantern;
  std::string warn = "old";
  CHECK(PrintShell::offsetShell(alone.v, alone.i, 1.0f, true, &warn));
  CHECK(warn.empty());
  CHECK(triangles(alone) == 12 && alone.v.size() == 8);
  CHECK(sealed(alone));
  CHECK(about(MeshOps::volume(alone), 24.0, 1e-4));

  // The same lantern next to an open sheet, which takes the other way through the function:
  // the sheet becomes its slab of 120, the lantern the solid of 24, not a hole of 24.
  const MeshOps::Mesh flat = sheet10();
  MeshOps::Mesh beside = lantern;
  for (const glm::vec3& corner : flat.v)
    beside.v.push_back(corner + glm::vec3(20, 0, 0));
  for (uint32_t index : flat.i)
    beside.i.push_back(uint32_t(lantern.v.size()) + index);
  CHECK(PrintShell::offsetShell(beside.v, beside.i, 1.2f, true, &warn));
  CHECK(warn.empty());
  CHECK(sealed(beside));
  CHECK(triangles(beside) == 12 + 12);
  CHECK(about(MeshOps::volume(beside), 24.0 + 120.0, 1e-3));

  // A hollow body is modelled with one side, and its cavity faces inward on purpose. That
  // is not an accident of the file and stays: 4^3 - 2^3 = 56, plus the slab.
  PrintMesh::Triangles t;
  box(t, glm::vec3(0), glm::vec3(4));
  box(t, glm::vec3(1), glm::vec3(3), true);
  quad(t, glm::vec3(20, 0, 0), glm::vec3(30, 0, 0), glm::vec3(30, 10, 0), glm::vec3(20, 10, 0));
  MeshOps::Mesh hollow = MeshOps::weld(t, WELD);
  CHECK(PrintShell::offsetShell(hollow.v, hollow.i, 1.2f, true, &warn));
  CHECK(warn.empty());
  CHECK(sealed(hollow));
  CHECK(about(MeshOps::volume(hollow), 56.0 + 120.0, 1e-3));

  // The two sides of a sheet cut into triangles along different diagonals: no edge is open
  // and no two triangles lie on the same three vertices, so this is a closed part -- one
  // that encloses nothing. It cannot be given a wall, and must not pass without a word.
  MeshOps::Mesh pillow = sheet10();
  pillow.i = {0, 1, 2, 0, 2, 3, 1, 0, 3, 1, 3, 2};
  CHECK(MeshOps::openEdges(pillow) == 0);
  const MeshOps::Mesh before = pillow;
  CHECK(PrintShell::offsetShell(pillow.v, pillow.i, 2.0f, true, &warn));
  CHECK(warn.find("1 Stelle ist eine doppelte Haut ohne Inneres") != std::string::npos);
  CHECK(pillow.v == before.v && pillow.i == before.i);
  // Next to an open sheet the remark is made as well.
  for (const glm::vec3& corner : flat.v)
    pillow.v.push_back(corner + glm::vec3(20, 0, 0));
  for (uint32_t index : flat.i)
    pillow.i.push_back(4 + index);
  CHECK(PrintShell::offsetShell(pillow.v, pillow.i, 1.2f, true, &warn));
  CHECK(warn.find("1 Stelle ist eine doppelte Haut ohne Inneres") != std::string::npos);
}

void testShellTightBend()
{
  // A half pipe of radius 1 and a wall of 3 behind it: the second surface would have to
  // cross the axis and come out inside out on the far side. It must not: the wall is made
  // thinner instead, the body stays closed and right side out, and the report says so.
  const MeshOps::Mesh pipe = halfPipe(8);
  const size_t faces = triangles(pipe);
  MeshOps::Mesh thick = pipe;
  std::string warn;
  CHECK(PrintShell::offsetShell(thick.v, thick.i, 3.0f, true, &warn));
  CHECK(!warn.empty());
  CHECK(sealed(thick));
  CHECK(MeshOps::volume(thick) > 0.0);
  // The second surface follows the first in the index list, triangle for triangle, turned
  // over. Turned back, each must still face the way its original does.
  bool rightSideOut = true;
  for (size_t f = 0; f < faces; f++)
  {
    const glm::dvec3 a(thick.v[thick.i[f * 3]]), b(thick.v[thick.i[f * 3 + 1]]),
      c(thick.v[thick.i[f * 3 + 2]]);
    const size_t g = (faces + f) * 3;
    const glm::dvec3 d(thick.v[thick.i[g]]), e(thick.v[thick.i[g + 2]]), h(thick.v[thick.i[g + 1]]);
    if (glm::dot(glm::cross(b - a, c - a), glm::cross(e - d, h - d)) <= 0.0)
      rightSideOut = false;
  }
  CHECK(rightSideOut);
  // Thinner, not absent: the second surface is still inside the pipe, off the first.
  CHECK(MeshOps::volume(thick) > 1.0);

  // A wall the bend has room for is made in full and without a remark. Seen along the pipe
  // the body lies between two 8-sided half polygons; the wall is 0.5 at right angles to each
  // strip, so the inner polygon is the outer one scaled to an inradius 0.5 smaller: outer
  // inradius r = cos(pi/16), and half a polygon of inradius r has the area 8 * tan(pi/16) *
  // r^2. At the two straight rims the wall ends square to its strip instead of on the line
  // to the axis, which adds a triangle with the legs 0.5 and 0.5 * tan(pi/16) at each.
  MeshOps::Mesh thin = pipe;
  CHECK(PrintShell::offsetShell(thin.v, thin.i, 0.5f, true, &warn));
  CHECK(warn.empty());
  CHECK(sealed(thin));
  const double inradius = std::cos(PI / 16.0), slope = std::tan(PI / 16.0);
  const double between = 8.0 * slope * (inradius * inradius - (inradius - 0.5) * (inradius - 0.5));
  const double ends = 2.0 * 0.5 * 0.5 * (0.5 * slope);
  CHECK(about(MeshOps::volume(thin), 4.0 * (between + ends), 1e-3));
}

void testShellRefusals()
{
  const MeshOps::Mesh flat = sheet10();
  MeshOps::Mesh m = flat;
  std::string warn = "old";
  CHECK(!PrintShell::offsetShell(m.v, m.i, 0.0f, true, &warn));
  CHECK(warn.empty());
  CHECK(!PrintShell::offsetShell(m.v, m.i, -1.0f, true, nullptr));
  CHECK(!PrintShell::offsetShell(m.v, m.i, std::numeric_limits<float>::quiet_NaN(), true, nullptr));
  CHECK(m.v == flat.v && m.i == flat.i);

  m.i[2] = 77;
  const MeshOps::Mesh before = m;
  CHECK(!PrintShell::offsetShell(m.v, m.i, 1.0f, true, nullptr));
  CHECK(m.v == before.v && m.i == before.i);

  // A fin: three triangles on one edge. Such an edge joins no parts, so each triangle is a
  // part of its own, open along all three of its edges: each becomes a closed wedge of its
  // own triangle, its twin and a strip of two along each edge. The report names the edge
  // the body is not cleanly closed at.
  MeshOps::Mesh fin;
  fin.v = {glm::vec3(0, 0, 0), glm::vec3(0, 0, 1), glm::vec3(1, 0, 0), glm::vec3(0, 1, 0),
           glm::vec3(-1, -1, 0)};
  fin.i = {0, 1, 2, 0, 1, 3, 0, 1, 4};
  CHECK(PrintShell::offsetShell(fin.v, fin.i, 0.1f, true, &warn));
  CHECK(warn.find("Kante") != std::string::npos);
  CHECK(triangles(fin) == 3 * (1 + 1 + 3 * 2));
  CHECK(MeshOps::openEdges(fin) == 0);
}

// ---- cut -----------------------------------------------------------------------------------

void testCutBox()
{
  // A 2 x 3 x 4 box cut level at z = 1: 2 * 3 * 1 = 6 below, 2 * 3 * 3 = 18 above.
  // Each wall is two triangles; the plane cuts one into a triangle and a quad, the other into
  // a quad and a triangle, so each half gets 3 triangles per wall: 12. Plus 2 for its own
  // floor or lid, plus the cap: the cut edge has 4 points on the upright edges and 4 on the
  // wall diagonals, and 8 points make 6 triangles. 20 triangles on 4 + 8 = 12 vertices.
  const MeshOps::Mesh m = solidBox(glm::vec3(0), glm::vec3(2, 3, 4));
  PrintCut::MeshOut below, above;
  bool capped = false;
  CHECK(PrintCut::cutPlane(m.v, m.i, levelAt(1.0f), below, above, &capped));
  CHECK(capped);
  const MeshOps::Mesh lo = mesh(below), hi = mesh(above);
  CHECK(sealed(lo) && sealed(hi));
  CHECK(about(MeshOps::volume(lo), 6.0) && about(MeshOps::volume(hi), 18.0));
  CHECK(triangles(lo) == 20 && lo.v.size() == 12);
  CHECK(triangles(hi) == 20 && hi.v.size() == 12);
  CHECK(MeshOps::components(lo) == 1 && MeshOps::components(hi) == 1);
  CHECK(about(extent(lo).hi.z, 1.0, 1e-6) && about(extent(hi).lo.z, 1.0, 1e-6));

  // The cap is the last 6 triangles of each half: 2 * 3 = 6 in area, facing up on the lower
  // half and down on the upper one.
  for (int pass = 0; pass < 2; pass++)
  {
    const MeshOps::Mesh& half = pass == 0 ? lo : hi;
    double capArea = 0.0;
    bool faces = true;
    for (size_t t = half.i.size() - 18; t + 2 < half.i.size(); t += 3)
    {
      const glm::dvec3 a(half.v[half.i[t]]), b(half.v[half.i[t + 1]]), c(half.v[half.i[t + 2]]);
      const glm::dvec3 n = glm::cross(b - a, c - a);
      capArea += 0.5 * glm::length(n);
      if (pass == 0 ? n.z <= 0.0 : n.z >= 0.0)
        faces = false;
    }
    CHECK(about(capArea, 6.0));
    CHECK(faces);
  }

  // The normal need not be a unit vector: (0, 0, 2 | 2) is the same plane z = 1.
  CHECK(PrintCut::cutPlane(m.v, m.i, glm::vec4(0, 0, 2, 2), below, above, &capped));
  CHECK(about(MeshOps::volume(mesh(below)), 6.0) && about(MeshOps::volume(mesh(above)), 18.0));
  // Turned over, the halves swap.
  CHECK(PrintCut::cutPlane(m.v, m.i, glm::vec4(0, 0, -1, -1), below, above, &capped));
  CHECK(about(MeshOps::volume(mesh(below)), 18.0) && about(MeshOps::volume(mesh(above)), 6.0));
}

void testCutOblique()
{
  // The plane x + y + z = 3 through the same box. Below it is the corner pyramid of the
  // first octant, 3^3 / 6 = 4.5, minus the tip that sticks out beyond x = 2, 1^3 / 6:
  // 13/3. Above is the rest of 24: 59/3. The plane passes exactly through the corner (0,3,0).
  const MeshOps::Mesh m = solidBox(glm::vec3(0), glm::vec3(2, 3, 4));
  PrintCut::MeshOut below, above;
  bool capped = false;
  CHECK(PrintCut::cutPlane(m.v, m.i, glm::vec4(1, 1, 1, 3), below, above, &capped));
  CHECK(capped);
  CHECK(sealed(mesh(below)) && sealed(mesh(above)));
  CHECK(about(MeshOps::volume(mesh(below)), 13.0 / 3.0));
  CHECK(about(MeshOps::volume(mesh(above)), 59.0 / 3.0));
}

void testCutSeveralLoops()
{
  // Two legs of 1 x 1 x 4, cut at z = 1: two loops, two caps, 2 * 3 above and 2 * 1 below.
  PrintMesh::Triangles t;
  box(t, glm::vec3(0), glm::vec3(1, 1, 4));
  box(t, glm::vec3(3, 0, 0), glm::vec3(4, 1, 4));
  const MeshOps::Mesh legs = MeshOps::weld(t, WELD);
  CHECK(MeshOps::components(legs) == 2);
  PrintCut::MeshOut below, above;
  bool capped = false;
  CHECK(PrintCut::cutPlane(legs.v, legs.i, levelAt(1.0f), below, above, &capped));
  CHECK(capped);
  CHECK(sealed(mesh(below)) && sealed(mesh(above)));
  CHECK(about(MeshOps::volume(mesh(above)), 6.0) && about(MeshOps::volume(mesh(below)), 2.0));
  CHECK(MeshOps::components(mesh(above)) == 2 && MeshOps::components(mesh(below)) == 2);

  // Two cubes of edge 2 that touch along one upright edge only: the cut edge is two squares
  // meeting in a point. Each half is 2 * (2 * 2 * 1) = 8 and has no open edge.
  const MeshOps::Mesh touching = cubes({{0, 0, 0}, {1, 1, 0}}, 2.0f);
  CHECK(PrintCut::cutPlane(touching.v, touching.i, levelAt(1.0f), below, above, &capped));
  CHECK(capped);
  CHECK(MeshOps::openEdges(mesh(below)) == 0 && MeshOps::openEdges(mesh(above)) == 0);
  CHECK(about(MeshOps::volume(mesh(below)), 8.0) && about(MeshOps::volume(mesh(above)), 8.0));
}

void testCutHollow()
{
  // A 4^3 box with a 2^3 cavity: 64 - 8 = 56, halved at z = 2 into 28 and 28. The cap is a
  // square ring; it joins outside and cavity into one piece.
  PrintMesh::Triangles t;
  box(t, glm::vec3(0), glm::vec3(4));
  box(t, glm::vec3(1), glm::vec3(3), true);
  const MeshOps::Mesh hollow = MeshOps::weld(t, WELD);
  CHECK(about(MeshOps::volume(hollow), 56.0));
  CHECK(MeshOps::components(hollow) == 2);
  PrintCut::MeshOut below, above;
  bool capped = false;
  CHECK(PrintCut::cutPlane(hollow.v, hollow.i, levelAt(2.0f), below, above, &capped));
  CHECK(capped);
  CHECK(sealed(mesh(below)) && sealed(mesh(above)));
  CHECK(about(MeshOps::volume(mesh(below)), 28.0) && about(MeshOps::volume(mesh(above)), 28.0));
  CHECK(MeshOps::components(mesh(below)) == 1 && MeshOps::components(mesh(above)) == 1);

  // A hole that touches the outline: a 3 x 3 square of cubes (edge 2) without the middle one
  // and without one corner. The missing corner brings the outside to the very edge the well
  // in the middle starts at, so the cut edge is an outline and a hole that share one point.
  // Seven cubes, cut at half height: 7 * 2 * 2 * 1 = 28 per half. Each of the four corners in
  // turn, so that the shared point is once on every side of the hole.
  for (int corner = 0; corner < 4; corner++)
  {
    std::vector<Cell> cells;
    for (int x = 0; x < 3; x++)
      for (int y = 0; y < 3; y++)
      {
        const bool middle = x == 1 && y == 1;
        const bool gone = x == (corner & 1 ? 2 : 0) && y == (corner & 2 ? 2 : 0);
        if (!middle && !gone)
          cells.push_back(Cell{x, y, 0});
      }
    const MeshOps::Mesh ring = cubes(cells, 2.0f);
    CHECK(about(MeshOps::volume(ring), 56.0));
    CHECK(PrintCut::cutPlane(ring.v, ring.i, levelAt(1.0f), below, above, &capped));
    CHECK(capped);
    for (int pass = 0; pass < 2; pass++)
    {
      const MeshOps::Mesh half = mesh(pass == 0 ? below : above);
      CHECK(MeshOps::openEdges(half) == 0);
      CHECK(about(MeshOps::volume(half), 28.0));
      CHECK(cleanAt(half, 1.0f));
    }
  }

  // One level deeper: a 6^3 box, a 4^3 cavity, and a 2^3 block floating in the cavity.
  // 216 - 64 + 8 = 160, halved at z = 3 into 80 and 80: a ring and an island inside it.
  t.clear();
  box(t, glm::vec3(0), glm::vec3(6));
  box(t, glm::vec3(1), glm::vec3(5), true);
  box(t, glm::vec3(2), glm::vec3(4));
  const MeshOps::Mesh nested = MeshOps::weld(t, WELD);
  CHECK(about(MeshOps::volume(nested), 160.0));
  CHECK(PrintCut::cutPlane(nested.v, nested.i, levelAt(3.0f), below, above, &capped));
  CHECK(capped);
  CHECK(sealed(mesh(below)) && sealed(mesh(above)));
  CHECK(about(MeshOps::volume(mesh(below)), 80.0) && about(MeshOps::volume(mesh(above)), 80.0));
  CHECK(MeshOps::components(mesh(below)) == 2 && MeshOps::components(mesh(above)) == 2);

  // And one deeper still: the island has a cavity of its own. Boxes of 8, 6, 4 and 2, each
  // inside the one before, facing out, in, out, in: 512 - 216 + 64 - 8 = 352, halved at z = 4
  // into 176 and 176. The cut shows two outlines and two holes, and the innermost hole lies
  // inside both outlines: it belongs to the smaller one. The cap is two square rings,
  // (64 - 36) + (16 - 4) = 40, and each half two pieces.
  t.clear();
  box(t, glm::vec3(0), glm::vec3(8));
  box(t, glm::vec3(1), glm::vec3(7), true);
  box(t, glm::vec3(2), glm::vec3(6));
  box(t, glm::vec3(3), glm::vec3(5), true);
  const MeshOps::Mesh deeper = MeshOps::weld(t, WELD);
  CHECK(about(MeshOps::volume(deeper), 352.0));
  CHECK(PrintCut::cutPlane(deeper.v, deeper.i, levelAt(4.0f), below, above, &capped));
  CHECK(capped);
  for (int pass = 0; pass < 2; pass++)
  {
    const MeshOps::Mesh half = mesh(pass == 0 ? below : above);
    CHECK(sealed(half));
    CHECK(about(MeshOps::volume(half), 176.0));
    CHECK(about(areaAt(half, 4.0f), 40.0));
    CHECK(MeshOps::components(half) == 2);
  }

  // The case the pipeline produces: a sleeve (a box without floor and lid, 4 x 4 x 4) given a
  // wall of 1 and then cut across. Wall cross-section 16 - 4 = 12, so 24 per half.
  t.clear();
  box(t, glm::vec3(0), glm::vec3(4), false, false, true);
  MeshOps::Mesh sleeve = MeshOps::weld(t, WELD);
  CHECK(PrintShell::offsetShell(sleeve.v, sleeve.i, 1.0f, true, nullptr));
  CHECK(sealed(sleeve));
  CHECK(about(MeshOps::volume(sleeve), 48.0));
  CHECK(PrintCut::cutPlane(sleeve.v, sleeve.i, levelAt(2.0f), below, above, &capped));
  CHECK(capped);
  CHECK(sealed(mesh(below)) && sealed(mesh(above)));
  CHECK(about(MeshOps::volume(mesh(below)), 24.0) && about(MeshOps::volume(mesh(above)), 24.0));
}

void testCutOverlappingShells()
{
  // Two pipes with a wall of 2 in one mesh, cut across at half height. Each shows as a ring,
  // an outline with a hole. First two pipes of radius 80, one 50 beside the other -- a collar
  // inside a helmet's neck: the outline of each runs around most of the hole of the other and
  // is no larger than its own. Then a pipe of radius 9 inside one of radius 10, closer
  // together than the walls are thick: the outline of the inner pipe is the smallest around
  // the hole of the outer. Either way a hole belongs to the outline of its own pipe: the cap
  // is the two rings, nothing lies across an opening, and all of it faces the cut.
  for (int nested = 0; nested < 2; nested++)
  {
    const double radius[2] = {nested ? 10.0 : 80.0, nested ? 9.0 : 80.0};
    MeshOps::Mesh both;
    for (int k = 0; k < 2; k++)
    {
      PrintMesh::Triangles t;
      pipe(t, 32, radius[k], k == 1 && !nested ? 50.0 : 0.0, 10.0f);
      MeshOps::Mesh one = MeshOps::weld(t, WELD);
      CHECK(PrintShell::offsetShell(one.v, one.i, 2.0f, true, nullptr));
      CHECK(sealed(one));
      const uint32_t base = uint32_t(both.v.size());
      both.v.insert(both.v.end(), one.v.begin(), one.v.end());
      for (uint32_t index : one.i)
        both.i.push_back(base + index);
    }
    const double rings = ringArea(32, radius[0], 2.0) + ringArea(32, radius[1], 2.0);
    CHECK(about(MeshOps::volume(both), rings * 10.0, 0.5));

    PrintCut::MeshOut below, above;
    bool capped = false;
    CHECK(PrintCut::cutPlane(both.v, both.i, levelAt(5.0f), below, above, &capped));
    CHECK(capped);
    for (int pass = 0; pass < 2; pass++)
    {
      const MeshOps::Mesh half = mesh(pass == 0 ? below : above);
      CHECK(sealed(half));
      CHECK(about(areaAt(half, 5.0f), rings, 0.05));
      CHECK(areaFacing(half, 5.0f, pass == 0 ? -1.0 : 1.0) == 0.0);
      CHECK(about(MeshOps::volume(half), rings * 5.0, 0.5));
    }
  }
}

void testCutThroughVertices()
{
  // A plane that lies exactly in a face of the box cuts nothing: the whole box on one side,
  // nothing on the other -- not a film without thickness.
  const MeshOps::Mesh m = solidBox(glm::vec3(0), glm::vec3(2, 3, 4));
  PrintCut::MeshOut below, above;
  bool capped = false;
  CHECK(PrintCut::cutPlane(m.v, m.i, levelAt(4.0f), below, above, &capped));
  CHECK(capped);
  CHECK(above.i.empty() && above.v.empty());
  CHECK(below.i.size() == m.i.size() && below.v.size() == 8);
  CHECK(sealed(mesh(below)) && about(MeshOps::volume(mesh(below)), 24.0));
  CHECK(PrintCut::cutPlane(m.v, m.i, levelAt(0.0f), below, above, &capped));
  CHECK(below.i.empty() && above.i.size() == m.i.size());
  // A plane a hair below the lid -- two steps of a float, a ten-millionth of the box's size
  // -- is still the plane of the lid: the vertices up there count as lying on it. Without
  // that, what float leaves of a round number would slice a film off the box.
  const float hair = std::nextafter(std::nextafter(4.0f, 0.0f), 0.0f);
  CHECK(hair < 4.0f);
  CHECK(PrintCut::cutPlane(m.v, m.i, levelAt(hair), below, above, &capped));
  CHECK(capped);
  CHECK(above.i.empty() && above.v.empty());
  CHECK(below.i.size() == m.i.size() && below.v.size() == 8);
  // And a plane that misses the box altogether.
  CHECK(PrintCut::cutPlane(m.v, m.i, levelAt(10.0f), below, above, &capped));
  CHECK(capped);
  CHECK(above.i.empty() && below.i == m.i && below.v == m.v);

  // A step: four cubes of edge 2 in a square and a fifth on top of one. Cut at the level of
  // the step, z = 2: the plane runs along existing faces and edges everywhere. Below are the
  // four cubes, 32, above is the one, 8. The lower half keeps the three step faces it had and
  // gets a cap only where the fifth cube stood: 15 quads + 2 = 32 triangles on 18 vertices.
  const MeshOps::Mesh step = cubes({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}, {0, 0, 1}}, 2.0f);
  CHECK(sealed(step) && about(MeshOps::volume(step), 40.0));
  CHECK(PrintCut::cutPlane(step.v, step.i, levelAt(2.0f), below, above, &capped));
  CHECK(capped);
  CHECK(sealed(mesh(below)) && sealed(mesh(above)));
  CHECK(about(MeshOps::volume(mesh(below)), 32.0) && about(MeshOps::volume(mesh(above)), 8.0));
  CHECK(triangles(mesh(below)) == 32 && below.v.size() == 18);
  CHECK(triangles(mesh(above)) == 12 && above.v.size() == 8);

  // A smoothed box has rows of vertices at z = 1, 2 and 3 and many points in a line along
  // every edge. Cut exactly through a row, and somewhere in between.
  MeshOps::Mesh fine = solidBox(glm::vec3(0), glm::vec3(2, 3, 4));
  CHECK(PrintRefine::loopSubdivide(fine.v, fine.i, 2));
  CHECK(PrintCut::cutPlane(fine.v, fine.i, levelAt(1.0f), below, above, &capped));
  CHECK(capped);
  CHECK(sealed(mesh(below)) && sealed(mesh(above)));
  CHECK(about(MeshOps::volume(mesh(below)), 6.0) && about(MeshOps::volume(mesh(above)), 18.0));
  CHECK(PrintCut::cutPlane(fine.v, fine.i, levelAt(1.3f), below, above, &capped));
  CHECK(capped);
  CHECK(sealed(mesh(below)) && sealed(mesh(above)));
  CHECK(about(MeshOps::volume(mesh(below)), 7.8) && about(MeshOps::volume(mesh(above)), 16.2));
}

void testCutOpenMesh()
{
  // A sheet has no inside: the cut edge is a line, not a loop. No cap, and the caller is told.
  // The two triangles of the 10 x 10 sheet become a triangle and a quad on each side: 3 and 3.
  const MeshOps::Mesh flat = sheet10();
  PrintCut::MeshOut below, above;
  bool capped = true;
  CHECK(PrintCut::cutPlane(flat.v, flat.i, glm::vec4(1, 0, 0, 5), below, above, &capped));
  CHECK(!capped);
  CHECK(triangles(mesh(below)) == 3 && triangles(mesh(above)) == 3);
  CHECK(about(area(mesh(below)), 50.0) && about(area(mesh(above)), 50.0));
  CHECK(MeshOps::openEdges(mesh(below)) > 0);

  // A cup (a 4^3 box without its lid). Its rim lies in the plane z = 4, but a rim is not a
  // cut: nothing is capped and nothing reported.
  PrintMesh::Triangles t;
  box(t, glm::vec3(0), glm::vec3(4), false, true);
  const MeshOps::Mesh cup = MeshOps::weld(t, WELD);
  CHECK(PrintCut::cutPlane(cup.v, cup.i, levelAt(4.0f), below, above, &capped));
  CHECK(capped);
  CHECK(above.i.empty() && triangles(mesh(below)) == 10);
  CHECK(MeshOps::openEdges(mesh(below)) == 4);

  // Cut level halfway, the edge runs round in a loop and is capped although the cup is open:
  // the lower half becomes a closed dish of 4 * 4 * 2 = 32, the upper one keeps its open rim.
  // Whether that lid is wanted (a body with a hole in it) or not (a helmet without a wall)
  // the cut cannot know, so the caller is told that what was cut is not a closed body.
  capped = true;
  CHECK(PrintCut::cutPlane(cup.v, cup.i, levelAt(2.0f), below, above, &capped));
  CHECK(!capped);
  CHECK(sealed(mesh(below)) && about(MeshOps::volume(mesh(below)), 32.0));
  CHECK(MeshOps::openEdges(mesh(above)) == 4);

  // That is said per part. A solid box and, above it, a loose sheet (10 x 10 at z = 10): a
  // level cut through the box alone has nothing to report, 6 below as in testCutBox().
  MeshOps::Mesh mixed = solidBox(glm::vec3(0), glm::vec3(2, 3, 4));
  const uint32_t first = uint32_t(mixed.v.size());
  for (const glm::vec3& corner : flat.v)
    mixed.v.push_back(corner + glm::vec3(0, 0, 10));
  for (uint32_t index : flat.i)
    mixed.i.push_back(first + index);
  capped = false;
  CHECK(PrintCut::cutPlane(mixed.v, mixed.i, levelAt(1.0f), below, above, &capped));
  CHECK(capped);
  CHECK(sealed(mesh(below)) && about(MeshOps::volume(mesh(below)), 6.0));
  // An upright cut at x = 1 runs through both. The box is closed again, the sheet is not:
  // its strip below the plane is a triangle and a quad with five edges around them.
  CHECK(PrintCut::cutPlane(mixed.v, mixed.i, glm::vec4(1, 0, 0, 1), below, above, &capped));
  CHECK(!capped);
  CHECK(MeshOps::openEdges(mesh(below)) == 5);
  CHECK(MeshOps::components(mesh(below)) == 2 && MeshOps::components(mesh(above)) == 2);
}

void testCutCrack()
{
  // A 12-sided prism of radius 1, complete: the cap of a level cut is the 12-gon,
  // 12 * sin(30) / 2 = 3.
  PrintCut::MeshOut below, above;
  bool capped = false;
  const MeshOps::Mesh whole = prism(12, 0);
  CHECK(sealed(whole));
  CHECK(PrintCut::cutPlane(whole.v, whole.i, levelAt(1.0f), below, above, &capped));
  CHECK(capped);
  CHECK(about(areaAt(mesh(below), 1.0f), 3.0, 1e-5) && about(areaAt(mesh(above), 1.0f), 3.0, 1e-5));

  // One side face missing. The cut edge is the 12-gon with one side open, and it ends on the
  // rim of the hole: there the surface stops. The gap is short -- 1 part in 12 -- but a
  // sleeve with a slit in it looks no different, and a lid across a sleeve is worse than an
  // open cut. So: no cap, and the caller is told. Each half keeps the cut edge open, two
  // edges on each of the 11 side faces (one per triangle), and the three sides of the hole
  // that fall to it: 22 + 3 = 25.
  const MeshOps::Mesh cracked = prism(12, 1);
  CHECK(MeshOps::openEdges(cracked) == 4);
  capped = true;
  CHECK(PrintCut::cutPlane(cracked.v, cracked.i, levelAt(1.0f), below, above, &capped));
  CHECK(!capped);
  CHECK(areaAt(mesh(below), 1.0f) == 0.0 && areaAt(mesh(above), 1.0f) == 0.0);
  CHECK(MeshOps::openEdges(mesh(below)) == 25 && MeshOps::openEdges(mesh(above)) == 25);

  // Four side faces missing -- a window. Nothing is laid across that either.
  const MeshOps::Mesh windowed = prism(12, 4);
  capped = true;
  CHECK(PrintCut::cutPlane(windowed.v, windowed.i, levelAt(1.0f), below, above, &capped));
  CHECK(!capped);
  CHECK(areaAt(mesh(below), 1.0f) == 0.0 && areaAt(mesh(above), 1.0f) == 0.0);
}

void testCutRidgeBetweenFlaps()
{
  // Cut edge that ends far from where it began is left open also where it does not end on a
  // rim. A strip along z, 10 long: a flap that has both of its sides (x from 0 to 3), a ridge
  // with one side only (up from (3, 0) to (5, 2) and down to (7, 0)), and another two-sided
  // flap (7 to 10). The edges between ridge and flaps carry three faces each and are no rim.
  // Cut across at z = 5, the flaps show nothing (front and back cancel) and the ridge shows
  // its outline: two flanks of sqrt(8) each, with the ends 4 apart -- 71 % of the length, far
  // beyond the quarter that is still closed. Nothing is laid under the ridge (it would be a
  // triangle of 4 * 2 / 2 = 4), and each half has just its clipped faces: three triangles for
  // each of the six quads.
  PrintMesh::Triangles t;
  const glm::vec3 foot[4] = {glm::vec3(0, 0, 0), glm::vec3(3, 0, 0), glm::vec3(7, 0, 0),
                             glm::vec3(10, 0, 0)};
  const glm::vec3 top(5, 2, 0), along(0, 0, 10);
  quad(t, foot[1], top, top + along, foot[1] + along);
  quad(t, top, foot[2], foot[2] + along, top + along);
  for (int k = 0; k < 3; k += 2)
  {
    quad(t, foot[k], foot[k + 1], foot[k + 1] + along, foot[k] + along);
    quad(t, foot[k], foot[k] + along, foot[k + 1] + along, foot[k + 1]);
  }
  const MeshOps::Mesh m = MeshOps::weld(t, WELD);
  CHECK(m.v.size() == 10 && triangles(m) == 12);
  PrintCut::MeshOut below, above;
  bool capped = true;
  CHECK(PrintCut::cutPlane(m.v, m.i, levelAt(5.0f), below, above, &capped));
  CHECK(!capped);
  for (int pass = 0; pass < 2; pass++)
  {
    const MeshOps::Mesh half = mesh(pass == 0 ? below : above);
    CHECK(triangles(half) == 18);
    CHECK(areaAt(half, 5.0f) == 0.0);
  }
}

void testCutFinOnSheet()
{
  // What the pipeline meets on real armour: a fin standing on a sheet, three faces on one
  // edge. The sheet lies in the plane y = 0 (10 x 10, facing +y), the fin in the plane x = 5
  // (5 high, facing +x). Of the three faces on the foot, the two halves of the sheet have
  // the room under the sheet between them and stay one part; the fin is a part of its own,
  // open along the foot as well, and gets a wall that is closed there too. The two walls
  // share the vertices along the foot. There the normal is the mean of +y (the sheet takes
  // up 180 degrees) and +x (the fin 90): (1, 2, 0) / sqrt(5). It leans 63 degrees away from
  // the fin's face, more than the limit of 60, so the foot is pushed twice the wall along it:
  // to x = 5 - 2 / sqrt(5), y = -4 / sqrt(5).
  PrintMesh::Triangles t;
  quad(t, glm::vec3(0, 0, 0), glm::vec3(0, 0, 10), glm::vec3(5, 0, 10), glm::vec3(5, 0, 0));
  quad(t, glm::vec3(5, 0, 0), glm::vec3(5, 0, 10), glm::vec3(10, 0, 10), glm::vec3(10, 0, 0));
  quad(t, glm::vec3(5, 0, 0), glm::vec3(5, 5, 0), glm::vec3(5, 5, 10), glm::vec3(5, 0, 10));
  MeshOps::Mesh m = MeshOps::weld(t, WELD);
  std::string warn;
  CHECK(PrintShell::offsetShell(m.v, m.i, 1.0f, true, &warn));
  CHECK(warn.find("Kante") != std::string::npos);          // the foot is named
  CHECK(MeshOps::openEdges(m) == 0);
  // Per part its triangles, their twins and a strip of two along each rim edge: the sheet
  // has four triangles and six rim edges (not the foot), the fin two and four.
  CHECK(triangles(m) == (4 + 4 + 6 * 2) + (2 + 2 + 4 * 2));

  // Cut across at z = 5. The cut edge of both walls closes, also that of the fin, whose
  // wall ends on the strip along its foot. So both walls are capped:
  //   sheet: the strip 10 x 1 plus the triangle down to the foot, 10 * (4 / sqrt(5) - 1) / 2
  //   fin:   the corners (5, 0), (5, 5), (4, 5), foot, by the shoelace rule
  // Nothing stays open: where the fin's strip meets the sheet's wall, the cut edge runs on.
  const double footX = 5.0 - 2.0 / std::sqrt(5.0), footY = -4.0 / std::sqrt(5.0);
  const double sheetCap = 10.0 + 5.0 * (-footY - 1.0);
  const double finCap = 0.5 * std::fabs((5.0 * 5.0 - 5.0 * 0.0) + (5.0 * 5.0 - 4.0 * 5.0) +
                                        (4.0 * footY - footX * 5.0) + (footX * 0.0 - 5.0 * footY));
  PrintCut::MeshOut below, above;
  bool capped = false;
  CHECK(PrintCut::cutPlane(m.v, m.i, levelAt(5.0f), below, above, &capped));
  CHECK(capped);
  for (int pass = 0; pass < 2; pass++)
  {
    const MeshOps::Mesh half = mesh(pass == 0 ? below : above);
    CHECK(about(areaAt(half, 5.0f), sheetCap + finCap, 1e-3));
    CHECK(MeshOps::openEdges(half) == 0);
    CHECK(about(MeshOps::volume(half), 5.0 * (sheetCap + finCap), 1e-3));
  }
}

void testCutHandleOnSheet()
{
  // A handle on a sheet: up at x = 3, across at y = 2, down at x = 7, standing on the sheet
  // y = 0 with both feet. The feet are edges with three faces: the strips of the sheet on
  // either side enclose the room under it and stay one part, the handle is a part of its own
  // and gets a wall closed at the feet. Thickened by 0.5 and cut across, both walls show as
  // closed loops and are capped.
  // Cap area, corner by corner with the shoelace rule: the sheet's wall is 10 x 0.5 plus the
  // trapezium down to the two feet (which are pushed to y = -2 / sqrt(5), 1 / sqrt(5) in
  // from the handle), 7.58; the handle's wall runs down to the same two points, 3.87. The
  // two overlap at the feet as the walls do. With the tunnel filled in it would be 15.58.
  PrintMesh::Triangles t;
  const float strip[4] = {0, 3, 7, 10};
  for (int k = 0; k < 3; k++)
    quad(t, glm::vec3(strip[k], 0, 0), glm::vec3(strip[k], 0, 10), glm::vec3(strip[k + 1], 0, 10),
         glm::vec3(strip[k + 1], 0, 0));
  quad(t, glm::vec3(3, 0, 0), glm::vec3(3, 0, 10), glm::vec3(3, 2, 10), glm::vec3(3, 2, 0));
  quad(t, glm::vec3(3, 2, 0), glm::vec3(3, 2, 10), glm::vec3(7, 2, 10), glm::vec3(7, 2, 0));
  quad(t, glm::vec3(7, 0, 0), glm::vec3(7, 2, 0), glm::vec3(7, 2, 10), glm::vec3(7, 0, 10));
  MeshOps::Mesh m = MeshOps::weld(t, WELD);
  std::string warn;
  CHECK(PrintShell::offsetShell(m.v, m.i, 0.5f, true, &warn));
  CHECK(warn.find("Kante") != std::string::npos);
  // The handle's wall grows into the tunnel: its inner corners are at (3.5, 1.5), (6.5, 1.5).
  CHECK(about(extent(m).hi.y, 2.0, 1e-6) && about(extent(m).lo.y, -2.0 / std::sqrt(5.0), 1e-5));

  const double in = 1.0 / std::sqrt(5.0), down = -2.0 / std::sqrt(5.0);
  auto shoelace = [](const std::vector<glm::dvec2>& p)
  {
    double sum = 0.0;
    for (size_t k = 0; k < p.size(); k++)
      sum += p[k].x * p[(k + 1) % p.size()].y - p[(k + 1) % p.size()].x * p[k].y;
    return 0.5 * std::fabs(sum);
  };
  const double sheetCap = shoelace({glm::dvec2(0, 0), glm::dvec2(0, -0.5), glm::dvec2(3 + in, down),
                                    glm::dvec2(7 - in, down), glm::dvec2(10, -0.5),
                                    glm::dvec2(10, 0)});
  const double handleCap = shoelace({glm::dvec2(3, 0), glm::dvec2(3, 2), glm::dvec2(7, 2),
                                     glm::dvec2(7, 0), glm::dvec2(7 - in, down),
                                     glm::dvec2(6.5, 1.5), glm::dvec2(3.5, 1.5),
                                     glm::dvec2(3 + in, down)});
  CHECK(about(sheetCap, 7.5846, 1e-4) && about(handleCap, 3.8680, 1e-4));

  PrintCut::MeshOut below, above;
  bool capped = false;
  CHECK(PrintCut::cutPlane(m.v, m.i, levelAt(5.0f), below, above, &capped));
  CHECK(capped);
  for (int pass = 0; pass < 2; pass++)
  {
    const MeshOps::Mesh half = mesh(pass == 0 ? below : above);
    CHECK(MeshOps::openEdges(half) == 0);
    CHECK(about(areaAt(half, 5.0f), sheetCap + handleCap, 1e-4));
    CHECK(coverAt(half, 5.0f, 5.1, 0.9) == 0);   // the tunnel stays open
  }
}

void testCutGapNotToRim()
{
  // Cut edge that is mended across a short gap. A rib, up from (3, 0) to (3, 5), across to
  // (3.5, 5) and down to (3.5, 0), stands between two flaps that have both of their sides
  // (x from 0 to 3 and from 3.5 to 6.5): its feet are edges with three faces, no rim. Cut
  // across at z = 5, the flaps show nothing and the rib its outline, 10.5 long with its ends
  // 0.5 apart -- well within a quarter. It is closed across the feet and capped: 0.5 x 5.
  // Two scraps of sheet without a wall, facing either way, hang just below the feet (0.3
  // and 0.35 under them, 0.4 wide): their cut edge runs from rim to rim and gets no lid.
  // Whichever way the rib's cut edge runs, the beginning of one scrap is nearer to its end
  // than its own beginning is; but a gap may not end on the rim, so no scrap is a partner.
  PrintMesh::Triangles t;
  const glm::vec3 along(0, 0, 10);
  const glm::vec3 rib[4] = {glm::vec3(3, 0, 0), glm::vec3(3, 5, 0), glm::vec3(3.5f, 5, 0),
                            glm::vec3(3.5f, 0, 0)};
  for (int k = 0; k < 3; k++)
    quad(t, rib[k], rib[k + 1], rib[k + 1] + along, rib[k] + along);
  const glm::vec3 flap[4] = {glm::vec3(0, 0, 0), glm::vec3(3, 0, 0), glm::vec3(3.5f, 0, 0),
                             glm::vec3(6.5f, 0, 0)};
  for (int k = 0; k < 4; k += 2)
  {
    quad(t, flap[k], flap[k + 1], flap[k + 1] + along, flap[k] + along);
    quad(t, flap[k], flap[k] + along, flap[k + 1] + along, flap[k + 1]);
  }
  const MeshOps::Mesh m = MeshOps::weld(t, WELD);
  PrintCut::MeshOut below, above;
  bool capped = true;
  CHECK(PrintCut::cutPlane(m.v, m.i, levelAt(5.0f), below, above, &capped));
  CHECK(!capped);
  size_t ribOpen[2];
  for (int pass = 0; pass < 2; pass++)
  {
    const MeshOps::Mesh half = mesh(pass == 0 ? below : above);
    CHECK(about(areaAt(half, 5.0f), 2.5, 1e-5));
    ribOpen[pass] = MeshOps::openEdges(half);
  }

  PrintMesh::Triangles scraps;
  quad(scraps, glm::vec3(3.05f, -0.3f, 4), glm::vec3(3.45f, -0.3f, 4),
       glm::vec3(3.45f, -0.3f, 6), glm::vec3(3.05f, -0.3f, 6));
  quad(scraps, glm::vec3(3.05f, -0.35f, 4), glm::vec3(3.05f, -0.35f, 6),
       glm::vec3(3.45f, -0.35f, 6), glm::vec3(3.45f, -0.35f, 4));
  const MeshOps::Mesh loose = MeshOps::weld(scraps, WELD);
  PrintCut::MeshOut looseBelow, looseAbove;
  CHECK(PrintCut::cutPlane(loose.v, loose.i, levelAt(5.0f), looseBelow, looseAbove, &capped));
  MeshOps::Mesh both = m;
  for (uint32_t k : loose.i)
    both.i.push_back(uint32_t(m.v.size()) + k);
  both.v.insert(both.v.end(), loose.v.begin(), loose.v.end());
  CHECK(PrintCut::cutPlane(both.v, both.i, levelAt(5.0f), below, above, &capped));
  for (int pass = 0; pass < 2; pass++)
  {
    const MeshOps::Mesh half = mesh(pass == 0 ? below : above);
    const size_t looseOpen = MeshOps::openEdges(mesh(pass == 0 ? looseBelow : looseAbove));
    CHECK(looseOpen >= 8);
    CHECK(about(areaAt(half, 5.0f), 2.5, 1e-5));
    CHECK(MeshOps::openEdges(half) == ribOpen[pass] + looseOpen);
  }
}

void testCutPairedStretches()
{
  // Two stretches that close only together: the wall of a handle, drawn as it comes out of a
  // wall that stands on other faces. Its outside goes up from (3, 0) to (3, 5), across to
  // (7, 5) and down to (7, 0); its inside, the other way round, from (6.5, 0) up to 4.6,
  // across to 3.5 and down to (3.5, 0). Both stand on flaps that have both of their sides,
  // so their feet are no rim. Neither closes alone (the outside's ends are 4 apart, 29 % of
  // its 14). End to end, across the two feet (0.5 each, 1 of 26.2), they do: the wall,
  // 4 x 5 less 3 x 4.6 = 6.2. Without the other, the inside alone (3 apart, 24.6 % of 12.2)
  // would be closed across the tunnel and fill it: 13.8.
  PrintMesh::Triangles t;
  const glm::vec3 along(0, 0, 10);
  const glm::vec3 outside[4] = {glm::vec3(3, 0, 0), glm::vec3(3, 5, 0), glm::vec3(7, 5, 0),
                                glm::vec3(7, 0, 0)};
  const glm::vec3 inside[4] = {glm::vec3(6.5f, 0, 0), glm::vec3(6.5f, 4.6f, 0),
                               glm::vec3(3.5f, 4.6f, 0), glm::vec3(3.5f, 0, 0)};
  for (int k = 0; k < 3; k++)
  {
    quad(t, outside[k], outside[k + 1], outside[k + 1] + along, outside[k] + along);
    quad(t, inside[k], inside[k + 1], inside[k + 1] + along, inside[k] + along);
  }
  const float flap[5] = {0, 3, 3.5f, 6.5f, 7};
  for (int k = 0; k < 4; k++)
  {
    if (k == 2)
      continue;                                    // no floor under the tunnel
    const glm::vec3 a(flap[k], 0, 0), b(flap[k + 1], 0, 0);
    quad(t, a, b, b + along, a + along);
    quad(t, a, a + along, b + along, b);
  }
  quad(t, glm::vec3(7, 0, 0), glm::vec3(10, 0, 0), glm::vec3(10, 0, 10), glm::vec3(7, 0, 10));
  quad(t, glm::vec3(7, 0, 0), glm::vec3(7, 0, 10), glm::vec3(10, 0, 10), glm::vec3(10, 0, 0));
  const MeshOps::Mesh m = MeshOps::weld(t, WELD);
  PrintCut::MeshOut below, above;
  bool capped = true;
  CHECK(PrintCut::cutPlane(m.v, m.i, levelAt(5.0f), below, above, &capped));
  CHECK(!capped);
  for (int pass = 0; pass < 2; pass++)
  {
    const MeshOps::Mesh half = mesh(pass == 0 ? below : above);
    CHECK(about(areaAt(half, 5.0f), 6.2, 1e-5));
    CHECK(coverAt(half, 5.0f, 5.1, 2.1) == 0);   // the tunnel stays open
    CHECK(coverAt(half, 5.0f, 5.1, 4.8) == 1);   // the wall is closed
  }
}

// A closed body: the box 10 x 10 x 10, its faces split at x = 2 and 8, so that other geosets
// can share its edges there.
void splitBody(PrintMesh::Triangles& t)
{
  const float column[4] = {0, 2, 8, 10};
  for (int k = 0; k < 3; k++)
  {
    const float x0 = column[k], x1 = column[k + 1];
    quad(t, glm::vec3(x0, 0, 0), glm::vec3(x0, 10, 0), glm::vec3(x1, 10, 0), glm::vec3(x1, 0, 0));
    quad(t, glm::vec3(x0, 0, 10), glm::vec3(x1, 0, 10), glm::vec3(x1, 10, 10),
         glm::vec3(x0, 10, 10));
    quad(t, glm::vec3(x0, 0, 0), glm::vec3(x1, 0, 0), glm::vec3(x1, 0, 10), glm::vec3(x0, 0, 10));
    quad(t, glm::vec3(x0, 10, 0), glm::vec3(x0, 10, 10), glm::vec3(x1, 10, 10),
         glm::vec3(x1, 10, 0));
  }
  quad(t, glm::vec3(0, 0, 0), glm::vec3(0, 0, 10), glm::vec3(0, 10, 10), glm::vec3(0, 10, 0));
  quad(t, glm::vec3(10, 0, 0), glm::vec3(10, 10, 0), glm::vec3(10, 10, 10), glm::vec3(10, 0, 10));
}

// That body with two geosets over its front that share its edges at x = 2 and 8, as trousers
// and a skirt share a figure's hips: the trousers a box open at top and bottom, out to
// y = -4, the skirt flaring out to y = -6. Three and four faces meet in the edges x = 2 and
// x = 8 at y = 0, and no wall was built.
MeshOps::Mesh overlaidGeosets()
{
  PrintMesh::Triangles t;
  splitBody(t);
  // The trousers, facing away from the body.
  quad(t, glm::vec3(2, -4, 0), glm::vec3(2, -4, 10), glm::vec3(2, 0, 10), glm::vec3(2, 0, 0));
  quad(t, glm::vec3(2, -4, 0), glm::vec3(8, -4, 0), glm::vec3(8, -4, 10), glm::vec3(2, -4, 10));
  quad(t, glm::vec3(8, -4, 0), glm::vec3(8, 0, 0), glm::vec3(8, 0, 10), glm::vec3(8, -4, 10));
  // The skirt, from the same edges out to (1, -6) and (9, -6).
  quad(t, glm::vec3(1, -6, 0), glm::vec3(1, -6, 10), glm::vec3(2, 0, 10), glm::vec3(2, 0, 0));
  quad(t, glm::vec3(1, -6, 0), glm::vec3(9, -6, 0), glm::vec3(9, -6, 10), glm::vec3(1, -6, 10));
  quad(t, glm::vec3(9, -6, 0), glm::vec3(8, 0, 0), glm::vec3(8, 0, 10), glm::vec3(9, -6, 10));
  return MeshOps::weld(t, WELD);
}

void testCutOverlaidGeosets()
{
  // The pipeline cuts the figure's body without a wall, and such bodies are full of geosets
  // laid over each other. Cut level, the body is one loop and each geoset an arc from x = 2
  // to x = 8 beside the loop's own: there are more ways out of (2, 0) than in, and the arcs
  // end 6 apart, too far to be bridged by a straight line (more than a quarter of 14 and of
  // 20.2). Each arc the loop did not take is led back along the others. If the loop took the
  // box's front, the trousers and the skirt each get the room between their arc and the
  // front: 100 + 24 + 42. If it took a geoset's arc (124 or 142), the box's front comes back
  // the long way round as the box (100), and the third arc gets its bulge: 266 either way.
  // Every point of the union is covered, nothing outside it, every cap faces the right way,
  // and what stays open is the geosets' own rim: three edges each at the bottom (and top).
  const MeshOps::Mesh m = overlaidGeosets();
  CHECK(MeshOps::openEdges(m) == 12);
  PrintCut::MeshOut below, above;
  bool capped = true;
  CHECK(PrintCut::cutPlane(m.v, m.i, levelAt(5.0f), below, above, &capped));
  CHECK(!capped);                                  // the geosets are open
  for (int pass = 0; pass < 2; pass++)
  {
    const MeshOps::Mesh half = mesh(pass == 0 ? below : above);
    CHECK(MeshOps::openEdges(half) == 6);
    const double caps = areaAt(half, 5.0f);
    CHECK(about(caps, 100.0 + 24.0 + 42.0, 1e-3) || about(caps, 100.0 + 124.0 + 42.0, 1e-3));
    CHECK(about(areaFacing(half, 5.0f, pass == 0 ? 1.0 : -1.0), caps, 1e-9));
    CHECK(coverAt(half, 5.0f, 4.3, 6.1) >= 1);     // the body
    CHECK(coverAt(half, 5.0f, 4.3, -2.1) >= 2);    // inside the trousers and the skirt
    CHECK(coverAt(half, 5.0f, 4.3, -5.1) >= 1);    // inside the skirt only
    CHECK(coverAt(half, 5.0f, 1.2, -5.5) >= 1);
    CHECK(coverAt(half, 5.0f, 0.5, -5.0) == 0);    // beside the skirt
    CHECK(coverAt(half, 5.0f, 4.3, -7.1) == 0);
  }

  // A lining inside the body, from the same edges in to y = 4, facing into the room it
  // shares with the front. Its arc runs the other way round that room: led back along the
  // front, the ring would be clockwise -- a hole cut out of the body's cap. So it is led back
  // the way the loop runs, round the body, and covers the body less that room (76), or, if
  // the loop took the lining, the front comes back as that room (24). Either way the room
  // and the rest of the body are covered.
  {
    PrintMesh::Triangles lined;
    splitBody(lined);
    quad(lined, glm::vec3(2, 4, 0), glm::vec3(2, 4, 10), glm::vec3(2, 0, 10), glm::vec3(2, 0, 0));
    quad(lined, glm::vec3(8, 4, 0), glm::vec3(8, 4, 10), glm::vec3(2, 4, 10), glm::vec3(2, 4, 0));
    quad(lined, glm::vec3(8, 0, 0), glm::vec3(8, 0, 10), glm::vec3(8, 4, 10), glm::vec3(8, 4, 0));
    const MeshOps::Mesh body = MeshOps::weld(lined, WELD);
    CHECK(PrintCut::cutPlane(body.v, body.i, levelAt(5.0f), below, above, &capped));
    for (int pass = 0; pass < 2; pass++)
    {
      const MeshOps::Mesh half = mesh(pass == 0 ? below : above);
      const double caps = areaAt(half, 5.0f);
      CHECK(about(caps, 100.0 + 76.0, 1e-3) || about(caps, 76.0 + 24.0, 1e-3));
      CHECK(MeshOps::openEdges(half) == 3);        // the lining's own rim
      CHECK(about(areaFacing(half, 5.0f, pass == 0 ? 1.0 : -1.0), caps, 1e-9));
      CHECK(coverAt(half, 5.0f, 4.3, 2.1) >= 1);   // the room behind the lining
      CHECK(coverAt(half, 5.0f, 4.3, 7.1) >= 1);
      CHECK(coverAt(half, 5.0f, 1.1, 2.1) >= 1);
    }
  }

  // A face given twice (once more for a second material) has three faces on its edges too,
  // but its cut edge runs along the loop's own: the loop's cap is all there is to it. A unit
  // box with its -x face repeated, cut at z = 0.5: one cap of 1 per half, and half the box.
  MeshOps::Mesh twice = solidBox(glm::vec3(0), glm::vec3(1));
  const size_t count = twice.i.size();
  for (size_t t = 0; t + 2 < count; t += 3)
    if (twice.v[twice.i[t]].x == 0.0f && twice.v[twice.i[t + 1]].x == 0.0f &&
        twice.v[twice.i[t + 2]].x == 0.0f)
      twice.i.insert(twice.i.end(), twice.i.begin() + std::ptrdiff_t(t),
                     twice.i.begin() + std::ptrdiff_t(t + 3));
  CHECK(triangles(twice) == 14);
  CHECK(PrintCut::cutPlane(twice.v, twice.i, levelAt(0.5f), below, above, &capped));
  for (int pass = 0; pass < 2; pass++)
  {
    const MeshOps::Mesh half = mesh(pass == 0 ? below : above);
    CHECK(about(areaAt(half, 0.5f), 1.0, 1e-6));
    CHECK(about(MeshOps::volume(half), 0.5, 1e-6));
  }
}

void testCutLongLoops()
{
  // Caps with tens of thousands of points: a circle of 20,000 (every corner bulges, so
  // every ear has to be checked against points near it only), a square with 4,000 points on
  // each side (the corners in a row have no area and are passed over), and a star of 3,000
  // spikes (half its corners point inward and stand right next to the ears). Each cap must
  // be the outline, exactly once: its area to the last digits, and no gap. And it must not
  // take long: looking at every point for every ear, and walking past every corner in a row
  // for every triangle, took 4 and 6 seconds for the first two (and half a minute for a
  // circle of 40,000); now it is a tenth of that and less. Timed in an optimised build only.
  const double PI2 = 2.0 * PI;
  std::vector<std::vector<glm::dvec2> > rings(3);
  for (int k = 0; k < 20000; k++)
  {
    const double angle = PI2 * k / 20000;
    rings[0].push_back(glm::dvec2(100.0 * std::cos(angle), 100.0 * std::sin(angle)));
  }
  const glm::dvec2 corner[4] = {glm::dvec2(-50, -50), glm::dvec2(50, -50), glm::dvec2(50, 50),
                                glm::dvec2(-50, 50)};
  for (int e = 0; e < 4; e++)
    for (int k = 0; k < 4000; k++)
      rings[1].push_back(corner[e] + (corner[(e + 1) % 4] - corner[e]) * (k / 4000.0));
  for (int k = 0; k < 6000; k++)
  {
    const double radius = k % 2 == 0 ? 100.0 : 60.0, angle = PI2 * k / 6000;
    rings[2].push_back(glm::dvec2(radius * std::cos(angle), radius * std::sin(angle)));
  }
  for (const std::vector<glm::dvec2>& ring : rings)
  {
    const MeshOps::Mesh m = outlinePrism(ring);
    PrintCut::MeshOut below, above;
    bool capped = false;
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    CHECK(PrintCut::cutPlane(m.v, m.i, levelAt(5.0f), below, above, &capped));
    const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    CHECK(capped);
#ifdef NDEBUG
    CHECK(seconds < 3.0);
#else
    (void)seconds;
#endif
    const double expected = outlineArea(ring);
    for (int pass = 0; pass < 2; pass++)
    {
      const MeshOps::Mesh half = mesh(pass == 0 ? below : above);
      CHECK(about(areaAt(half, 5.0f), expected, 1e-6 * expected));
      CHECK(MeshOps::openEdges(half) == 0);
    }
    CHECK(coverAt(mesh(below), 5.0f, 0.3, 0.7) == 1);
  }
}

void testCutRefusals()
{
  const MeshOps::Mesh m = solidBox(glm::vec3(0), glm::vec3(2, 3, 4));
  PrintCut::MeshOut below, above;
  below.v.push_back(glm::vec3(1));                 // left over from an earlier call
  bool capped = true;
  CHECK(!PrintCut::cutPlane(m.v, m.i, glm::vec4(0, 0, 0, 1), below, above, &capped));
  CHECK(!capped && below.v.empty() && below.i.empty() && above.v.empty() && above.i.empty());

  MeshOps::Mesh broken = m;
  broken.i[4] = 1000;
  capped = true;
  CHECK(!PrintCut::cutPlane(broken.v, broken.i, levelAt(1.0f), below, above, &capped));
  CHECK(!capped && below.i.empty() && above.i.empty());

  broken = m;
  broken.v[0].x = std::numeric_limits<float>::quiet_NaN();
  CHECK(!PrintCut::cutPlane(broken.v, broken.i, levelAt(1.0f), below, above, nullptr));

  // The mesh to cut may itself receive one of the halves.
  PrintCut::MeshOut whole, rest;
  whole.v = m.v;
  whole.i = m.i;
  CHECK(PrintCut::cutPlane(whole.v, whole.i, levelAt(1.0f), whole, rest, &capped));
  CHECK(capped);
  CHECK(about(MeshOps::volume(mesh(whole)), 6.0) && about(MeshOps::volume(mesh(rest)), 18.0));

  // Nothing to cut is not a failure.
  const std::vector<glm::vec3> noPoints;
  const std::vector<uint32_t> noTriangles;
  CHECK(PrintCut::cutPlane(noPoints, noTriangles, levelAt(1.0f), below, above, &capped));
  CHECK(capped && below.i.empty() && above.i.empty());
}

// ---- plan ----------------------------------------------------------------------------------

void testPlan()
{
  const glm::vec3 bed(256.0f);
  const float margin = 5.0f;                       // leaves 246 in every direction

  // Fits: no plane. Exactly the room left is still a fit.
  CHECK(PrintCut::planSplit(glm::vec3(0), glm::vec3(100), bed, margin).empty());
  CHECK(PrintCut::planSplit(glm::vec3(0), glm::vec3(246, 100, 100), bed, margin).empty());
  CHECK(PrintCut::fitsBed(glm::vec3(246, 100, 100), bed, margin));
  CHECK(!PrintCut::fitsBed(glm::vec3(247, 100, 100), bed, margin));

  // 300 long: two halves of 150, not 246 and a rest of 54. One plane across X in the middle
  // of the piece, wherever the piece lies.
  std::vector<glm::vec4> planes =
    PrintCut::planSplit(glm::vec3(-20, 0, 0), glm::vec3(280, 100, 100), bed, margin);
  CHECK(planes.size() == 1);
  CHECK(planes.size() == 1 && planes[0] == glm::vec4(1, 0, 0, 130));

  // 500 long needs three (2 * 246 = 492 is not enough): planes at one and two thirds.
  planes = PrintCut::planSplit(glm::vec3(0), glm::vec3(500, 100, 100), bed, margin);
  CHECK(planes.size() == 2);
  CHECK(planes.size() == 2 && about(planes[0].w, 500.0 / 3.0) && about(planes[1].w, 1000.0 / 3.0));
  // 492 is exactly two.
  CHECK(PrintCut::planSplit(glm::vec3(0), glm::vec3(492, 100, 100), bed, margin).size() == 1);

  // Too large in two directions: 2 x 2 parts from one plane across X and one across Y, in
  // that order.
  planes = PrintCut::planSplit(glm::vec3(0), glm::vec3(300, 400, 100), bed, margin);
  CHECK(planes.size() == 2);
  CHECK(planes.size() == 2 && planes[0] == glm::vec4(1, 0, 0, 150) &&
        planes[1] == glm::vec4(0, 1, 0, 200));
  // Across Z as well: the planes come X, Y, Z.
  planes = PrintCut::planSplit(glm::vec3(0), glm::vec3(300, 400, 600), bed, margin);
  CHECK(planes.size() == 1 + 1 + 2);
  CHECK(planes.size() == 4 && planes[2] == glm::vec4(0, 0, 1, 200) &&
        planes[3] == glm::vec4(0, 0, 1, 400));

  // A bed that is taller than wide (210 x 210 x 240 of room): a part 230 long fits standing
  // up and is not cut, and neither is one that only has to be turned flat on the bed.
  const glm::vec3 tall(220, 220, 250);
  CHECK(PrintCut::planSplit(glm::vec3(0), glm::vec3(230, 100, 100), tall, margin).empty());
  CHECK(PrintCut::fitsBed(glm::vec3(230, 100, 100), tall, margin));
  // 230 in two directions cannot both stand up: two parts, by the single cut that does it.
  planes = PrintCut::planSplit(glm::vec3(0), glm::vec3(230, 230, 100), tall, margin);
  CHECK(planes.size() == 1);
  // A wide flat bed (300 x 150 x 150 of room) and a part 280 long in Y: turned, it fits.
  CHECK(PrintCut::planSplit(glm::vec3(0), glm::vec3(100, 280, 100), glm::vec3(310, 160, 160),
                            margin).empty());

  // Two ways to the same number of parts: a piece of 100 x 400 x 200 on a bed with room for
  // 100 x 100 x 200. As it lies it needs four parts along Y: three cuts. Laid so that its Y
  // runs up the 200 of the bed it needs two along Y and two along Z: four parts as well, by
  // two cuts. Fewer cuts are fewer seams to glue.
  planes = PrintCut::planSplit(glm::vec3(0), glm::vec3(100, 400, 200), glm::vec3(110, 110, 210),
                               margin);
  CHECK(planes.size() == 2);
  CHECK(planes.size() == 2 && planes[0] == glm::vec4(0, 1, 0, 200) &&
        planes[1] == glm::vec4(0, 0, 1, 100));

  // No plan: a margin that eats the bed, numbers that are none, a piece in kilometres.
  CHECK(PrintCut::planSplit(glm::vec3(0), glm::vec3(300, 100, 100), glm::vec3(10), margin).empty());
  CHECK(!PrintCut::fitsBed(glm::vec3(1, 1, 1), glm::vec3(10), margin));
  CHECK(PrintCut::planSplit(glm::vec3(0), glm::vec3(std::numeric_limits<float>::infinity(), 1, 1),
                            bed, margin).empty());
  CHECK(PrintCut::planSplit(glm::vec3(0), glm::vec3(1e9f, 100, 100), bed, margin).empty());
  CHECK(PrintCut::planSplit(glm::vec3(5), glm::vec3(0), bed, margin).empty());
  // 8 x 8 x 8 = 512 parts is the most that is still planned; one more row is not.
  CHECK(PrintCut::planSplit(glm::vec3(0), glm::vec3(1900), bed, margin).size() == 21);
  CHECK(PrintCut::planSplit(glm::vec3(0), glm::vec3(1900, 1900, 2000), bed, margin).empty());
}

void testPlanApplied()
{
  // The whole way: a beam of 600 x 100 x 100 mm on a 256 mm bed. Three parts of 200, each a
  // closed solid of 2,000,000 mm^3 that fits the bed, and together the beam.
  const glm::vec3 bed(256.0f);
  const MeshOps::Mesh beam = solidBox(glm::vec3(-300, 0, 0), glm::vec3(300, 100, 100));
  const Box whole = extent(beam);
  const std::vector<glm::vec4> planes = PrintCut::planSplit(whole.lo, whole.hi, bed, 5.0f);
  CHECK(planes.size() == 2);

  std::vector<MeshOps::Mesh> parts(1, beam);
  bool allCapped = true;
  for (const glm::vec4& plane : planes)
  {
    std::vector<MeshOps::Mesh> next;
    for (const MeshOps::Mesh& part : parts)
    {
      PrintCut::MeshOut below, above;
      bool capped = false;
      CHECK(PrintCut::cutPlane(part.v, part.i, plane, below, above, &capped));
      allCapped = allCapped && capped;
      if (!below.i.empty()) next.push_back(mesh(below));
      if (!above.i.empty()) next.push_back(mesh(above));
    }
    parts.swap(next);
  }
  CHECK(allCapped);
  CHECK(parts.size() == 3);
  double total = 0.0;
  for (const MeshOps::Mesh& part : parts)
  {
    CHECK(sealed(part));
    CHECK(about(MeshOps::volume(part), 2.0e6, 1.0));
    const Box b = extent(part);
    CHECK(about(b.hi.x - b.lo.x, 200.0, 1e-3));
    CHECK(PrintCut::fitsBed(b.hi - b.lo, bed, 5.0f));
    total += MeshOps::volume(part);
  }
  CHECK(about(total, 6.0e6, 1.0));
}

} // namespace

int main()
{
  testRefineCounts();
  testRefineKeepsCreases();
  testRefineSmoothRule();
  testRefineRim();
  testRefineTwoSidedSheet();
  testRefineRefusals();
  testShellSheet();
  testShellFold();
  testShellCup();
  testShellLeavesSolidsAlone();
  testShellTwoSidedSheet();
  testShellClosedTwoSided();
  testShellTightBend();
  testShellRefusals();
  testCutBox();
  testCutOblique();
  testCutSeveralLoops();
  testCutHollow();
  testCutOverlappingShells();
  testCutThroughVertices();
  testCutOpenMesh();
  testCutCrack();
  testCutRidgeBetweenFlaps();
  testCutFinOnSheet();
  testCutHandleOnSheet();
  testCutGapNotToRim();
  testCutPairedStretches();
  testCutOverlaidGeosets();
  testCutLongLoops();
  testCutRefusals();
  testPlan();
  testPlanApplied();

  if (failures == 0)
    std::printf("prepmeshtest: all checks passed\n");
  else
    std::printf("prepmeshtest: %d check(s) FAILED\n", failures);
  return failures;
}
