// Tests for the print path's mesh basics, compiled straight from the engine's plugin source
// (engine/Source/plugins/exporters/stl/MeshOps.cpp and ThreeMF.cpp, with PrintMesh.cpp).
// Pure C++ and glm like stltest: no Qt, no game data, no window.
//
// What is proven here is what the set export rests on: that the doubled vertices of a game
// model weld into a mesh with neighbours (and nothing else moves), that "closed", "one piece"
// and "volume" mean what the report says, and that the 3MF file is a ZIP any reader opens,
// in millimetres, with every piece at its own name, size and place.
//
//   meshtest [file.3mf]
//
// With a path the two-piece test file is also written there, so it can be opened with other
// readers (python3 -m zipfile, a slicer). Exit code = number of failing checks.
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <new>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "glm/glm.hpp"

#include "MeshOps.h"
#include "PrintMesh.h"
#include "ThreeMF.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                \
      failures++;                                                                \
    }                                                                            \
  } while (0)

bool about(double a, double b, double eps = 1e-6) { return std::fabs(a - b) <= eps; }

// ---- fixtures ------------------------------------------------------------------------------

void quad(PrintMesh::Triangles& t, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c,
          const glm::vec3& d)
{
  const glm::mat4 same(1.0f);
  PrintMesh::appendTriangle(t, same, a, b, c);
  PrintMesh::appendTriangle(t, same, a, c, d);
}

// An axis-aligned box as 12 independent triangles -- 36 vertices for 8 corners, the way a
// model file repeats them. Faces point outward, or inward for the cavity of a hollow body.
void box(PrintMesh::Triangles& t, const glm::vec3& lo, const glm::vec3& hi, bool inward = false)
{
  glm::vec3 p[8];
  for (int k = 0; k < 8; k++)
    p[k] = glm::vec3((k & 1) ? hi.x : lo.x, (k & 2) ? hi.y : lo.y, (k & 4) ? hi.z : lo.z);
  const int face[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
  for (int f = 0; f < 6; f++)
  {
    if (inward)
      quad(t, p[face[f][3]], p[face[f][2]], p[face[f][1]], p[face[f][0]]);
    else
      quad(t, p[face[f][0]], p[face[f][1]], p[face[f][2]], p[face[f][3]]);
  }
}

// Repeatable noise in [-1, 1): the test must fail the same way on every machine.
struct Noise
{
  uint32_t state;
  explicit Noise(uint32_t seed) : state(seed) {}
  uint32_t bits()
  {
    state = state * 1664525u + 1013904223u;
    return state;
  }
  float unit() { return (float)(bits() >> 8) / 8388608.0f - 1.0f; }
};

PrintMesh::Bounds boundsOf(const MeshOps::Mesh& m)
{
  return PrintMesh::bounds(MeshOps::soup(m));
}

// ---- weld ----------------------------------------------------------------------------------

void testWeldBox()
{
  PrintMesh::Triangles t;
  box(t, glm::vec3(0.0f), glm::vec3(2, 3, 4));
  CHECK(t.size() == 12);

  const MeshOps::Mesh m = MeshOps::weld(t, 1e-4f);
  CHECK(m.v.size() == 8);
  CHECK(m.i.size() == 12 * 3);
  CHECK(MeshOps::openEdges(m) == 0);
  CHECK(MeshOps::components(m) == 1);
  CHECK(about(MeshOps::volume(m), 24.0, 1e-9));

  // Welding moves nothing: the triangles come back exactly as they went in.
  const PrintMesh::Triangles back = MeshOps::soup(m);
  CHECK(back.size() == t.size());
  bool same = back.size() == t.size();
  for (size_t k = 0; same && k < t.size(); k++)
    for (int c = 0; c < 3; c++)
      same = same && back[k].v[c] == t[k].v[c];
  CHECK(same);

  // ... and doing it again changes nothing.
  const MeshOps::Mesh again = MeshOps::weld(back, 1e-4f);
  CHECK(again.v == m.v && again.i == m.i);

  // The unwelded list is what a slicer would get from the raw model: twelve loose faces.
  const MeshOps::Mesh loose = MeshOps::weld(PrintMesh::Triangles(), 1e-4f);
  CHECK(loose.v.empty() && loose.i.empty());
}

// Two triangles that share exactly one corner if -- and only if -- a and b are welded: four
// vertices then, five otherwise.
size_t verticesWith(const glm::vec3& a, const glm::vec3& b, float eps)
{
  const glm::vec3 x(10, 0, 0), y(0, 10, 0), z(0, 0, 10);
  PrintMesh::Triangles t;
  PrintMesh::appendTriangle(t, glm::mat4(1.0f), a, x, y);
  PrintMesh::appendTriangle(t, glm::mat4(1.0f), b, y, z);
  return MeshOps::weld(t, eps).v.size();
}

void testWeldTolerance()
{
  const float eps = 1e-3f;
  // A hair apart, but on either side of a grid line -- wherever the grid lines are. Rounding
  // each coordinate to the grid and comparing would keep every one of these apart.
  CHECK(verticesWith(glm::vec3(0.00199f, 0, 0), glm::vec3(0.00201f, 0, 0), eps) == 4);
  CHECK(verticesWith(glm::vec3(0.00149f, 0, 0), glm::vec3(0.00151f, 0, 0), eps) == 4);
  CHECK(verticesWith(glm::vec3(0.00099f, 0, 0), glm::vec3(0.00101f, 0, 0), eps) == 4);
  CHECK(verticesWith(glm::vec3(0, 0.00049f, 0), glm::vec3(0, 0.00051f, 0), eps) == 4);
  CHECK(verticesWith(glm::vec3(-0.00001f), glm::vec3(0.00001f), eps) == 4);
  CHECK(verticesWith(glm::vec3(-5.00001f, 7.00001f, -0.00199f), glm::vec3(-4.99999f, 6.99999f, -0.00201f), eps) == 4);

  // Further apart than eps stays apart, also inside one grid cell and also when every single
  // coordinate is within eps (the distance counts, not the box).
  CHECK(verticesWith(glm::vec3(0.0001f, 0, 0), glm::vec3(0.0016f, 0, 0), eps) == 5);
  CHECK(verticesWith(glm::vec3(0.0f), glm::vec3(0.0007f), eps) == 5);
  CHECK(verticesWith(glm::vec3(0.0f), glm::vec3(0.0005f), eps) == 4);

  // Exactly eps apart is within eps.
  CHECK(verticesWith(glm::vec3(0.0f), glm::vec3(0.5f, 0, 0), 0.5f) == 4);
  CHECK(verticesWith(glm::vec3(0.0f), glm::vec3(0.5f, 0, 0), 0.4999f) == 5);

  // No tolerance: only the same position, and +0 and -0 are the same position.
  CHECK(verticesWith(glm::vec3(0.0f), glm::vec3(-0.0f), 0.0f) == 4);
  CHECK(verticesWith(glm::vec3(1.5f, -2.5f, 3.5f), glm::vec3(1.5f, -2.5f, 3.5f), 0.0f) == 4);
  CHECK(verticesWith(glm::vec3(0.0f), glm::vec3(1e-30f, 0, 0), 0.0f) == 5);
  CHECK(verticesWith(glm::vec3(0.0f), glm::vec3(1e-30f, 0, 0), -1.0f) == 5);
  CHECK(verticesWith(glm::vec3(0.0f), glm::vec3(1e-30f, 0, 0), std::nanf("")) == 5);

  // The merged vertex is the one seen first, not the later one and not a mean.
  PrintMesh::Triangles t;
  const glm::vec3 first(0.00199f, 0, 0), second(0.00201f, 0, 0);
  PrintMesh::appendTriangle(t, glm::mat4(1.0f), first, glm::vec3(10, 0, 0), glm::vec3(0, 10, 0));
  PrintMesh::appendTriangle(t, glm::mat4(1.0f), second, glm::vec3(0, 10, 0), glm::vec3(0, 0, 10));
  const MeshOps::Mesh m = MeshOps::weld(t, eps);
  CHECK(m.v.size() == 4 && m.v[0] == first);
  CHECK(m.i.size() == 6 && m.i[0] == 0 && m.i[3] == 0);

  // A triangle whose corners fall together has no area left and goes, together with the
  // vertices only it had. So does one with a coordinate that is not a number.
  PrintMesh::Triangles sliver;
  box(sliver, glm::vec3(0.0f), glm::vec3(1.0f));
  PrintMesh::Triangle thin;
  thin.v[0] = glm::vec3(5, 5, 5);
  thin.v[1] = glm::vec3(5.0002f, 5, 5);
  thin.v[2] = glm::vec3(9, 9, 9);
  sliver.insert(sliver.begin() + 3, thin);
  PrintMesh::Triangle broken;
  broken.v[0] = glm::vec3(0.0f);
  broken.v[1] = glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0, 0);
  broken.v[2] = glm::vec3(0, std::numeric_limits<float>::infinity(), 0);
  sliver.push_back(broken);
  const MeshOps::Mesh clean = MeshOps::weld(sliver, eps);
  CHECK(clean.v.size() == 8 && clean.i.size() == 36);
  CHECK(MeshOps::openEdges(clean) == 0 && about(MeshOps::volume(clean), 1.0, 1e-9));
  std::set<uint32_t> used(clean.i.begin(), clean.i.end());
  CHECK(used.size() == clean.v.size());
}

// A flat grid of n x n quads as loose triangles, one unit per quad, 100 units up.
PrintMesh::Triangles gridSoup(int n)
{
  PrintMesh::Triangles t;
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++)
      quad(t, glm::vec3((float)x, (float)y, 100.0f), glm::vec3((float)x + 1.0f, (float)y, 100.0f),
           glm::vec3((float)x + 1.0f, (float)y + 1.0f, 100.0f), glm::vec3((float)x, (float)y + 1.0f, 100.0f));
  return t;
}

double secondsToWeld(const PrintMesh::Triangles& t, float eps, size_t& vertices)
{
  const std::chrono::steady_clock::time_point from = std::chrono::steady_clock::now();
  vertices = MeshOps::weld(t, eps).v.size();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
}

void testWeldTinyTolerance()
{
  // A tolerance below the step between two floats is "identical positions only", like 0 ...
  const float tiny[] = {1e-20f, (std::numeric_limits<float>::min)(), std::numeric_limits<float>::denorm_min()};
  const glm::vec3 at(5.0f, -7.0f, 3.0f);
  const glm::vec3 next(std::nextafter(5.0f, 6.0f), -7.0f, 3.0f);
  for (size_t k = 0; k < sizeof(tiny) / sizeof(tiny[0]); k++)
  {
    CHECK(verticesWith(at, at, tiny[k]) == 4);
    CHECK(verticesWith(at, next, tiny[k]) == 5);
    CHECK(verticesWith(next, at, tiny[k]) == 5);
  }
  // ... but still a distance where the coordinates are fine enough to have one: here x and y
  // are far beyond the tolerance's resolution and z is not.
  CHECK(verticesWith(glm::vec3(5.0f, -7.0f, 0.0f), glm::vec3(5.0f, -7.0f, 5e-21f), 1e-20f) == 4);
  CHECK(verticesWith(glm::vec3(5.0f, -7.0f, 0.0f), glm::vec3(5.0f, -7.0f, 2e-20f), 1e-20f) == 5);
  CHECK(verticesWith(glm::vec3(5.0f, -7.0f, 0.0f), glm::vec3(next.x, -7.0f, 5e-21f), 1e-20f) == 5);
  // The same where the coordinates outgrow the grid (2^24 cells of 2 eps each). With eps =
  // 2^-20 that is at 32; floats are eps apart below 16, 2 eps apart from 16 and 4 eps from 32.
  const float fine = std::ldexp(1.0f, -20);
  CHECK(verticesWith(glm::vec3(16.0f - fine, 0, 0), glm::vec3(16.0f, 0, 0), fine) == 4);
  CHECK(verticesWith(glm::vec3(16.0f, 0, 0), glm::vec3(16.0f + 2.0f * fine, 0, 0), fine) == 5);
  CHECK(verticesWith(glm::vec3(32.0f - 2.0f * fine, 0, 0), glm::vec3(32.0f, 0, 0), fine) == 5);
  CHECK(verticesWith(glm::vec3(32.0f, 0, 0), glm::vec3(32.0f - 2.0f * fine, 0, 0), fine) == 5);
  CHECK(verticesWith(glm::vec3(32.0f, 0, 0), glm::vec3(32.0f, 0, 0), fine) == 4);
  CHECK(verticesWith(glm::vec3(32.0f, 0, 0), glm::vec3(32.0f + 4.0f * fine, 0, 0), fine) == 5);
  CHECK(glm::vec3(16.0f - fine, 0, 0) != glm::vec3(16.0f, 0, 0));      // the test's own premise

  // And it costs what any other tolerance costs. With all vertices clamped into one grid cell
  // every lookup walks every vertex: a second here, hours for a refined part. Measured against
  // an ordinary tolerance on the same mesh, so the speed of the machine cancels out.
  const PrintMesh::Triangles grid = gridSoup(160);
  size_t ordinary = 0, smallest = 0, none = 0;
  const double reference = secondsToWeld(grid, 1e-3f, ordinary);
  const double seconds = secondsToWeld(grid, (std::numeric_limits<float>::min)(), smallest);
  secondsToWeld(grid, 0.0f, none);
  CHECK(ordinary == 161 * 161 && smallest == ordinary && none == ordinary);
  if (!(seconds <= 20.0 * reference + 0.5))
    std::printf("  weld: %.3f s with the smallest tolerance, %.3f s with 0.001\n", seconds, reference);
  CHECK(seconds <= 20.0 * reference + 0.5);
}

void testWeldSeams()
{
  // What a real model looks like: every face brings its own copy of each corner, and the
  // copies do not agree to the last bit. Here each of the 36 is nudged by up to 0.02 mm.
  PrintMesh::Triangles t;
  box(t, glm::vec3(-20, -30, 0), glm::vec3(20, 30, 50));
  Noise noise(2024);
  for (PrintMesh::Triangle& tri : t)
    for (int c = 0; c < 3; c++)
      tri.v[c] += 0.02f * glm::vec3(noise.unit(), noise.unit(), noise.unit());

  // Unwelded it is twelve loose triangles, and no slicer would call it a body.
  const MeshOps::Mesh loose = MeshOps::weld(t, 0.0f);
  CHECK(loose.v.size() == 36);
  CHECK(MeshOps::components(loose) == 12);
  CHECK(MeshOps::openEdges(loose) == 36);

  // Welded with a tolerance above the noise it is one closed box of the right size.
  const MeshOps::Mesh m = MeshOps::weld(t, 0.1f);
  CHECK(m.v.size() == 8 && m.i.size() == 36);
  CHECK(MeshOps::components(m) == 1);
  CHECK(MeshOps::openEdges(m) == 0);
  CHECK(about(MeshOps::volume(m), 40.0 * 60.0 * 50.0, 40.0 * 60.0 * 50.0 * 0.01));
}

// ---- questions about a mesh ----------------------------------------------------------------

void testComponents()
{
  PrintMesh::Triangles t;
  box(t, glm::vec3(0.0f), glm::vec3(1, 1, 4));
  box(t, glm::vec3(3, 0, 0), glm::vec3(4, 1, 4));
  MeshOps::Mesh m = MeshOps::weld(t, 1e-4f);
  CHECK(m.v.size() == 16);
  CHECK(MeshOps::components(m) == 2);
  CHECK(MeshOps::openEdges(m) == 0);
  CHECK(about(MeshOps::volume(m), 8.0, 1e-9));

  // Touching in a single corner is one piece: they share a vertex.
  PrintMesh::Triangles touching;
  box(touching, glm::vec3(0.0f), glm::vec3(1.0f));
  box(touching, glm::vec3(1.0f), glm::vec3(2.0f));
  m = MeshOps::weld(touching, 1e-4f);
  CHECK(m.v.size() == 15);
  CHECK(MeshOps::components(m) == 1);

  // A vertex nothing uses is not a piece.
  m.v.push_back(glm::vec3(100.0f));
  CHECK(MeshOps::components(m) == 1);

  CHECK(MeshOps::components(MeshOps::Mesh()) == 0);
}

void testOpenEdges()
{
  PrintMesh::Triangles t;
  box(t, glm::vec3(0.0f), glm::vec3(1.0f));
  MeshOps::Mesh m = MeshOps::weld(t, 1e-4f);
  CHECK(MeshOps::openEdges(m) == 0);

  // Take one face (two triangles) off: the hole has four edges.
  m.i.resize(m.i.size() - 6);
  CHECK(MeshOps::openEdges(m) == 4);
  CHECK(MeshOps::components(m) == 1);

  // A lone sheet: the rim of a quad, the three sides of a triangle.
  PrintMesh::Triangles sheet;
  quad(sheet, glm::vec3(0.0f), glm::vec3(10, 0, 0), glm::vec3(10, 10, 0), glm::vec3(0, 10, 0));
  m = MeshOps::weld(sheet, 1e-4f);
  CHECK(m.v.size() == 4);
  CHECK(MeshOps::openEdges(m) == 4);
  m.i.resize(3);
  CHECK(MeshOps::openEdges(m) == 3);

  CHECK(MeshOps::openEdges(MeshOps::Mesh()) == 0);
}

// A sheet of n x n quads with every face present twice, once per side, the way two-sided
// cloth can be modelled. `bend` lifts it out of the plane; the back faces start at another
// corner than the front ones, as an exporter is free to write them.
PrintMesh::Triangles twoSidedSheet(int n, float bend, const glm::vec3& offset)
{
  PrintMesh::Triangles t;
  const glm::mat4 same(1.0f);
  std::vector<glm::vec3> p((size_t)(n + 1) * (size_t)(n + 1));
  for (int y = 0; y <= n; y++)
    for (int x = 0; x <= n; x++)
    {
      const float u = 3.7f * (float)x, v = 2.9f * (float)y;
      p[(size_t)y * (size_t)(n + 1) + (size_t)x] =
        offset + glm::vec3(u, v, bend * std::sin(0.13f * u) * std::cos(0.11f * v));
    }
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++)
    {
      const size_t k = (size_t)y * (size_t)(n + 1) + (size_t)x;
      const glm::vec3 a = p[k], b = p[k + 1], c = p[k + (size_t)n + 2], d = p[k + (size_t)n + 1];
      PrintMesh::appendTriangle(t, same, a, b, c);
      PrintMesh::appendTriangle(t, same, a, c, d);
      PrintMesh::appendTriangle(t, same, c, b, a);
      PrintMesh::appendTriangle(t, same, d, c, a);
    }
  return t;
}

void testWatertight()
{
  // A body: closed, whichever way it faces, wherever it sits, however thin, hollow or in
  // several pieces.
  PrintMesh::Triangles t;
  box(t, glm::vec3(0.0f), glm::vec3(2, 3, 4));
  MeshOps::Mesh m = MeshOps::weld(t, 1e-4f);
  CHECK(MeshOps::watertight(m));
  PrintMesh::translate(t, glm::vec3(5000.0f, -7000.0f, 9000.0f));
  CHECK(MeshOps::watertight(MeshOps::weld(t, 1e-4f)));

  t.clear();
  box(t, glm::vec3(0.0f), glm::vec3(2, 3, 4), true);
  CHECK(MeshOps::watertight(MeshOps::weld(t, 1e-4f)));

  t.clear();
  box(t, glm::vec3(300.0f, 300.0f, 10.0f), glm::vec3(500.0f, 500.0f, 10.2f));
  CHECK(MeshOps::watertight(MeshOps::weld(t, 1e-4f)));

  t.clear();
  box(t, glm::vec3(0.0f), glm::vec3(4.0f));
  box(t, glm::vec3(1.0f), glm::vec3(3.0f), true);
  box(t, glm::vec3(10.0f), glm::vec3(11.0f));
  CHECK(MeshOps::watertight(MeshOps::weld(t, 1e-4f)));

  // Not a body: nothing, a hole, a sheet.
  CHECK(!MeshOps::watertight(MeshOps::Mesh()));
  m.i.resize(m.i.size() - 6);
  CHECK(!MeshOps::watertight(m));
  t.clear();
  quad(t, glm::vec3(0.0f), glm::vec3(10, 0, 0), glm::vec3(10, 10, 0), glm::vec3(0, 10, 0));
  CHECK(!MeshOps::watertight(MeshOps::weld(t, 1e-4f)));

  // The trap: a sheet with a front and a back. Every rim edge has its two triangles, so no
  // edge is open -- and there is nothing inside for a slicer to fill. Flat or curved, at the
  // origin or away from it (where the two sides no longer cancel to an exact zero volume).
  const glm::vec3 places[] = {glm::vec3(0.0f), glm::vec3(123.4f, -77.7f, 900.1f)};
  const float bends[] = {0.0f, 40.0f};
  for (int place = 0; place < 2; place++)
    for (int bend = 0; bend < 2; bend++)
    {
      m = MeshOps::weld(twoSidedSheet(12, bends[bend], places[place]), 1e-4f);
      CHECK(m.v.size() == 13 * 13 && m.i.size() == 12 * 12 * 4 * 3);
      CHECK(MeshOps::openEdges(m) == 0);
      CHECK(MeshOps::components(m) == 1);
      CHECK(!MeshOps::watertight(m));
    }
  // One doubled triangle has no edge with more than two triangles; only its volume tells.
  m = MeshOps::Mesh();
  m.v.push_back(glm::vec3(100.25f, 7.5f, -3.125f));
  m.v.push_back(glm::vec3(117.3f, 9.1f, 2.7f));
  m.v.push_back(glm::vec3(104.9f, 31.6f, 12.2f));
  const uint32_t doubled[] = {0, 1, 2, 1, 0, 2};
  m.i.assign(doubled, doubled + 6);
  CHECK(MeshOps::openEdges(m) == 0);
  CHECK(!MeshOps::watertight(m));
  // ... and for forty loose ones away from the origin that volume is not an exact zero but
  // what rounding leaves of it (around 1e-12 here), so "volume() != 0" would not do.
  m = MeshOps::Mesh();
  Noise noise(99);
  for (uint32_t k = 0; k < 40; k++)
  {
    const glm::vec3 at(400.0f + 30.0f * noise.unit(), -250.0f + 30.0f * noise.unit(), 120.0f + 30.0f * noise.unit());
    for (int corner = 0; corner < 3; corner++)
      m.v.push_back(at + 9.0f * glm::vec3(noise.unit(), noise.unit(), noise.unit()));
    const uint32_t scale[] = {3 * k, 3 * k + 1, 3 * k + 2, 3 * k + 2, 3 * k + 1, 3 * k};
    m.i.insert(m.i.end(), scale, scale + 6);
  }
  CHECK(MeshOps::openEdges(m) == 0 && MeshOps::components(m) == 40);
  CHECK(!MeshOps::watertight(m));

  // A body with a two-sided fin on it is not one either: the fin would vanish in the slicer.
  t.clear();
  box(t, glm::vec3(0.0f), glm::vec3(50.0f));
  const PrintMesh::Triangles fin = twoSidedSheet(3, 0.0f, glm::vec3(60.0f, 0.0f, 0.0f));
  t.insert(t.end(), fin.begin(), fin.end());
  m = MeshOps::weld(t, 1e-4f);
  CHECK(MeshOps::openEdges(m) == 0 && MeshOps::volume(m) > 1000.0);
  CHECK(!MeshOps::watertight(m));

  // Two bodies glued along one edge: that edge has four triangles, and which two belong
  // together is anybody's guess.
  t.clear();
  box(t, glm::vec3(0.0f), glm::vec3(1.0f));
  box(t, glm::vec3(1.0f, 1.0f, 0.0f), glm::vec3(2.0f, 2.0f, 1.0f));
  m = MeshOps::weld(t, 1e-4f);
  CHECK(m.v.size() == 14 && MeshOps::openEdges(m) == 0);
  CHECK(!MeshOps::watertight(m));

  // A triangle without area changes nothing, an index without a vertex is skipped.
  t.clear();
  box(t, glm::vec3(0.0f), glm::vec3(2, 3, 4));
  m = MeshOps::weld(t, 1e-4f);
  m.i.push_back(0); m.i.push_back(0); m.i.push_back(1);
  m.i.push_back(0); m.i.push_back(1); m.i.push_back(99);
  CHECK(MeshOps::watertight(m));
}

void testVolume()
{
  PrintMesh::Triangles t;
  box(t, glm::vec3(0.0f), glm::vec3(2, 3, 4));
  CHECK(about(MeshOps::volume(MeshOps::weld(t, 1e-4f)), 24.0, 1e-9));

  // Where the body sits does not matter, as long as it is closed.
  PrintMesh::translate(t, glm::vec3(1000, -2000, 3000));
  CHECK(about(MeshOps::volume(MeshOps::weld(t, 1e-4f)), 24.0, 1e-6));

  // Not even with coordinates that are no round numbers. Here the twelve terms are around
  // 1e10 each and nearly cancel: summed in float the result would be off by hundreds. The
  // box is still a box after the move (every corner of a face gets the same rounding), so
  // its volume is the product of its sides as they are stored.
  PrintMesh::Triangles odd;
  box(odd, glm::vec3(0.1f, 0.2f, 0.3f), glm::vec3(2.3f, 3.1f, 4.7f));
  PrintMesh::translate(odd, glm::vec3(1234.567f, -2345.678f, 3456.789f));
  const MeshOps::Mesh moved = MeshOps::weld(odd, 0.0f);
  CHECK(moved.v.size() == 8);
  const PrintMesh::Bounds sides = boundsOf(moved);
  const double expected = ((double)sides.max.x - (double)sides.min.x) * ((double)sides.max.y - (double)sides.min.y) *
                          ((double)sides.max.z - (double)sides.min.z);
  CHECK(about(expected, 2.2 * 2.9 * 4.4, 0.01));
  CHECK(about(MeshOps::volume(moved), expected, 1e-3));

  // Inside out is negative: the sign is the winding test.
  PrintMesh::Triangles inverted;
  box(inverted, glm::vec3(0.0f), glm::vec3(2, 3, 4), true);
  CHECK(about(MeshOps::volume(MeshOps::weld(inverted, 1e-4f)), -24.0, 1e-9));

  // A hollow body: the cavity's faces point into it and take their volume off.
  PrintMesh::Triangles hollow;
  box(hollow, glm::vec3(0.0f), glm::vec3(4.0f));
  box(hollow, glm::vec3(1.0f), glm::vec3(3.0f), true);
  const MeshOps::Mesh m = MeshOps::weld(hollow, 1e-4f);
  CHECK(about(MeshOps::volume(m), 64.0 - 8.0, 1e-9));
  CHECK(MeshOps::openEdges(m) == 0 && MeshOps::components(m) == 2);

  CHECK(MeshOps::volume(MeshOps::Mesh()) == 0.0);
}

void testBadIndices()
{
  // An index without a vertex is skipped everywhere, never read.
  MeshOps::Mesh m;
  m.v.push_back(glm::vec3(0.0f));
  m.v.push_back(glm::vec3(1, 0, 0));
  m.v.push_back(glm::vec3(0, 1, 0));
  const uint32_t idx[] = {0, 1, 2, 0, 1, 99, 0, 1};      // one good, one bad, one cut off
  m.i.assign(idx, idx + 8);
  CHECK(MeshOps::soup(m).size() == 1);
  CHECK(MeshOps::components(m) == 1);
  CHECK(MeshOps::openEdges(m) == 3);
  CHECK(MeshOps::volume(m) == 0.0);
}

// ---- 3MF: the container, read without the code under test ------------------------------------

uint32_t le16(const std::string& d, size_t at)
{
  return (uint32_t)(unsigned char)d[at] | ((uint32_t)(unsigned char)d[at + 1] << 8);
}
uint32_t le32(const std::string& d, size_t at)
{
  return le16(d, at) | (le16(d, at + 2) << 16);
}

// CRC-32 one bit at a time: slow, short, and not the table the writer uses.
uint32_t crcOf(const std::string& d, size_t at, size_t length)
{
  uint32_t c = 0xFFFFFFFFu;
  for (size_t k = 0; k < length; k++)
  {
    c ^= (unsigned char)d[at + k];
    for (int bit = 0; bit < 8; bit++)
      c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
  }
  return ~c;
}

struct ZipEntry
{
  std::string path, data;
  size_t headerAt;
  uint32_t crc;
};

// Walks the local headers from the front, the way a streaming reader does, and then checks
// that the directory at the end says the same. Returns false at the first thing a ZIP reader
// would stumble over.
bool walkZip(const std::string& d, std::vector<ZipEntry>& entries)
{
  size_t at = 0;
  while (at + 30 <= d.size() && le32(d, at) == 0x04034b50u)
  {
    ZipEntry e;
    e.headerAt = at;
    const uint32_t flags = le16(d, at + 6), method = le16(d, at + 8);
    e.crc = le32(d, at + 14);
    const size_t packed = le32(d, at + 18), size = le32(d, at + 22);
    const size_t nameLength = le16(d, at + 26), extraLength = le16(d, at + 28);
    if (flags != 0 || method != 0 || packed != size)
      return false;                                   // stored, sizes up front, not encrypted
    const size_t data = at + 30 + nameLength + extraLength;
    if (data + size > d.size())
      return false;
    e.path = d.substr(at + 30, nameLength);
    e.data = d.substr(data, size);
    if (crcOf(d, data, size) != e.crc)
      return false;
    entries.push_back(e);
    at = data + size;
  }

  const size_t directory = at;
  for (size_t k = 0; k < entries.size(); k++)
  {
    if (at + 46 > d.size() || le32(d, at) != 0x02014b50u)
      return false;
    const size_t nameLength = le16(d, at + 28);
    if (le16(d, at + 10) != 0 || le32(d, at + 16) != entries[k].crc ||
        le32(d, at + 20) != entries[k].data.size() || le32(d, at + 24) != entries[k].data.size() ||
        le32(d, at + 42) != entries[k].headerAt || d.substr(at + 46, nameLength) != entries[k].path)
      return false;
    at += 46 + nameLength + le16(d, at + 30) + le16(d, at + 32);
  }
  // The end record: 22 bytes, the last thing in the file.
  if (at + 22 != d.size() || le32(d, at) != 0x06054b50u)
    return false;
  return le16(d, at + 8) == entries.size() && le16(d, at + 10) == entries.size() &&
         le32(d, at + 12) == at - directory && le32(d, at + 16) == directory && le16(d, at + 20) == 0;
}

size_t countOf(const std::string& text, const std::string& what)
{
  size_t n = 0;
  for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size()))
    n++;
  return n;
}

bool has(const std::string& text, const std::string& what)
{
  return text.find(what) != std::string::npos;
}

std::string written(const std::vector<ThreeMF::Part>& parts, bool* ok = nullptr, std::string* err = nullptr)
{
  std::ostringstream out(std::ios::out | std::ios::binary);
  const bool good = ThreeMF::write(out, parts, err);
  if (ok)
    *ok = good;
  return out.str();
}

bool readBack(const std::string& bytes, ThreeMF::Model& model, std::string* err = nullptr)
{
  std::istringstream in(bytes, std::ios::in | std::ios::binary);
  return ThreeMF::read(in, model, err);
}

// The two pieces of a set after the shared scale: a helmet-sized box and, 200 mm to the side
// and 125 mm up, one half as large. In model units they were 1 and 0.5 wide and 2 and 1.25 apart.
void makeSet(MeshOps::Mesh& helm, MeshOps::Mesh& shoulder)
{
  PrintMesh::Triangles a, b;
  box(a, glm::vec3(0.0f), glm::vec3(1.0f));
  box(b, glm::vec3(2.0f, 0.0f, 1.25f), glm::vec3(2.5f, 0.5f, 1.75f));
  PrintMesh::scaleUniform(a, 100.0);
  PrintMesh::scaleUniform(b, 100.0);
  PrintMesh::translate(a, glm::vec3(-50.0f, -50.0f, 0.0f));
  PrintMesh::translate(b, glm::vec3(-50.0f, -50.0f, 0.0f));
  helm = MeshOps::weld(a, 1e-3f);
  shoulder = MeshOps::weld(b, 1e-3f);
}

void testContainer(const char* savePath)
{
  CHECK(crcOf("123456789", 0, 9) == 0xCBF43926u);     // the published check value of CRC-32

  MeshOps::Mesh helm, shoulder;
  makeSet(helm, shoulder);
  std::vector<ThreeMF::Part> parts;
  parts.push_back(ThreeMF::Part{"Helm", &helm});
  parts.push_back(ThreeMF::Part{"Schulter links", &shoulder});

  bool ok = false;
  std::string err = "stale";
  const std::string bytes = written(parts, &ok, &err);
  CHECK(ok);
  CHECK(err.empty());

  std::vector<ZipEntry> entries;
  CHECK(walkZip(bytes, entries));
  CHECK(entries.size() == 3);
  if (entries.size() != 3)
    return;
  // The three parts every 3MF consists of, content types first as the packaging rules ask.
  CHECK(entries[0].path == "[Content_Types].xml");
  CHECK(entries[1].path == "_rels/.rels");
  CHECK(entries[2].path == "3D/3dmodel.model");
  CHECK(has(entries[0].data, "Extension=\"model\" "
                             "ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\""));
  CHECK(has(entries[0].data, "Extension=\"rels\" "
                             "ContentType=\"application/vnd.openxmlformats-package.relationships+xml\""));
  CHECK(has(entries[1].data, "Target=\"/3D/3dmodel.model\""));
  CHECK(has(entries[1].data, "Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\""));

  const std::string& model = entries[2].data;
  CHECK(model.compare(0, 38, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>") == 0);
  CHECK(has(model, "<model unit=\"millimeter\""));
  CHECK(has(model, "xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\""));
  CHECK(has(model, "<object id=\"1\" type=\"model\" name=\"Helm\">"));
  CHECK(has(model, "<object id=\"2\" type=\"model\" name=\"Schulter links\">"));
  CHECK(countOf(model, "<vertex ") == 16);
  CHECK(countOf(model, "<triangle ") == 24);
  CHECK(countOf(model, "<item ") == 2);
  CHECK(has(model, "<item objectid=\"1\"/>") && has(model, "<item objectid=\"2\"/>"));
  // Size and place are in the vertices; a transform would be one more thing to get wrong.
  CHECK(!has(model, "transform"));
  CHECK(has(model, "<vertex x=\"-50\" y=\"-50\" z=\"0\"/>"));
  CHECK(has(model, "<vertex x=\"200\" y=\"0\" z=\"175\"/>"));

  // No clock in the file: the same parts are the same bytes.
  CHECK(written(parts) == bytes);

  if (savePath)
  {
    std::ofstream file(savePath, std::ios::out | std::ios::binary | std::ios::trunc);
    std::string fileErr;
    CHECK(ThreeMF::write(file, parts, &fileErr));
    file.close();
    CHECK(file.good());
    std::ifstream in(savePath, std::ios::in | std::ios::binary);
    ThreeMF::Model fromDisk;
    CHECK(ThreeMF::read(in, fromDisk, &fileErr));
    CHECK(fromDisk.objects.size() == 2);
  }
}

void testSetKeepsRatioAndOffset()
{
  MeshOps::Mesh helm, shoulder;
  makeSet(helm, shoulder);
  std::vector<ThreeMF::Part> parts;
  parts.push_back(ThreeMF::Part{"Helm", &helm});
  parts.push_back(ThreeMF::Part{"Schulter links", &shoulder});

  ThreeMF::Model model;
  std::string err;
  CHECK(readBack(written(parts), model, &err));
  CHECK(err.empty());
  CHECK(model.unit == "millimeter");
  CHECK(model.objects.size() == 2);
  if (model.objects.size() != 2)
    return;
  CHECK(model.objects[0].name == "Helm" && model.objects[1].name == "Schulter links");

  // What went in comes out, vertex for vertex and index for index.
  CHECK(model.objects[0].mesh.v == helm.v && model.objects[0].mesh.i == helm.i);
  CHECK(model.objects[1].mesh.v == shoulder.v && model.objects[1].mesh.i == shoulder.i);

  const PrintMesh::Bounds a = boundsOf(model.objects[0].mesh), b = boundsOf(model.objects[1].mesh);
  // Millimetres: 100 and 50 on every side, so the ratio of the two is still 2 ...
  CHECK(about(a.size().x, 100.0) && about(a.size().y, 100.0) && about(a.size().z, 100.0));
  CHECK(about(b.size().x, 50.0) && about(b.size().y, 50.0) && about(b.size().z, 50.0));
  CHECK(about(a.size().x / b.size().x, 2.0));
  // ... and the second piece is still where it belongs relative to the first.
  CHECK(about(b.min.x - a.min.x, 200.0) && about(b.min.y - a.min.y, 0.0) && about(b.min.z - a.min.z, 125.0));
  // Both arrive closed and right side out.
  CHECK(MeshOps::openEdges(model.objects[0].mesh) == 0 && MeshOps::openEdges(model.objects[1].mesh) == 0);
  CHECK(about(MeshOps::volume(model.objects[0].mesh), 1.0e6, 1e-3));
  CHECK(about(MeshOps::volume(model.objects[1].mesh), 1.25e5, 1e-3));
}

// ---- 3MF: numbers ----------------------------------------------------------------------------

// A mesh whose coordinates are exactly `values` (padded to whole vertices), one triangle per
// three vertices.
MeshOps::Mesh meshOfValues(const std::vector<float>& values)
{
  MeshOps::Mesh m;
  for (size_t k = 0; k < values.size(); k += 3)
    m.v.push_back(glm::vec3(values[k], k + 1 < values.size() ? values[k + 1] : 0.0f,
                            k + 2 < values.size() ? values[k + 2] : 0.0f));
  while (m.v.size() % 3 != 0)
    m.v.push_back(glm::vec3(0.0f));
  for (size_t k = 0; k < m.v.size(); k++)
    m.i.push_back((uint32_t)k);
  return m;
}

// True if every attribute value between <vertices> and </vertices> consists of digits, at
// most one leading minus and at most one point: no exponent, no comma, no "inf".
bool plainNumbers(const std::string& text)
{
  const size_t from = text.find("<vertices>"), to = text.find("</vertices>");
  if (from == std::string::npos || to == std::string::npos)
    return false;
  size_t values = 0;
  for (size_t open = text.find('"', from); open < to; open = text.find('"', open))
  {
    const size_t close = text.find('"', open + 1);
    const std::string value = text.substr(open + 1, close - open - 1);
    const std::string digits = value.substr(value[0] == '-' ? 1 : 0);
    if (digits.empty() || digits.find_first_not_of("0123456789.") != std::string::npos ||
        countOf(digits, ".") > 1 || digits[0] == '.' || digits[digits.size() - 1] == '.')
      return false;
    if (value == "-0")
      return false;
    values++;
    open = close + 1;
  }
  return values > 0 && values % 3 == 0;
}

void testNumbers()
{
  // Short where a short text is exact, and never an exponent, a "-0" or a decimal comma.
  std::vector<float> v;
  v.push_back(0.1f);       v.push_back(-123.456f);     v.push_back(256.0f);
  v.push_back(-0.0f);      v.push_back(2743.2f);       v.push_back(0.000125f);
  v.push_back(1.0f / 3.0f); v.push_back(16777216.0f);  v.push_back(-999999936.0f);
  v.push_back(1e-7f);      v.push_back(3e-13f);        v.push_back((std::numeric_limits<float>::min)());
  const MeshOps::Mesh m = meshOfValues(v);
  std::vector<ThreeMF::Part> parts;
  parts.push_back(ThreeMF::Part{"Zahlen", &m});
  const std::string bytes = written(parts);
  std::vector<ZipEntry> entries;
  CHECK(walkZip(bytes, entries) && entries.size() == 3);
  if (entries.size() != 3)
    return;
  const std::string& text = entries[2].data;
  CHECK(has(text, "<vertex x=\"0.1\" y=\"-123.456\" z=\"256\"/>"));
  CHECK(has(text, "<vertex x=\"0\" y=\"2743.2\" z=\"0.000125\"/>"));
  CHECK(has(text, "<vertex x=\"0.33333334\" y=\"16777216\" z=\"-999999936\"/>"));
  CHECK(has(text, "<vertex x=\"0.0000001\" y=\"0\" z=\"0\"/>"));
  CHECK(plainNumbers(text));

  ThreeMF::Model model;
  CHECK(readBack(bytes, model));
  CHECK(model.objects.size() == 1);
  if (model.objects.size() == 1)
  {
    const std::vector<glm::vec3>& r = model.objects[0].mesh.v;
    CHECK(r.size() == m.v.size());
    CHECK(r.size() > 3 && r[0] == m.v[0] && r[2] == m.v[2]);
    // Below a billionth of a millimetre the text is 0: nothing a printer could tell apart.
    CHECK(r.size() > 3 && r[3].x == 1e-7f && r[3].y == 0.0f && r[3].z == 0.0f);
  }

  // Every float a part can have reads back as exactly the same float: 30000 of them, from a
  // micrometre to a kilometre, both signs.
  Noise noise(7);
  std::vector<float> many;
  for (int k = 0; k < 30000; k++)
  {
    const float mantissa = 1.0f + (float)(noise.bits() >> 9) / 8388608.0f;      // [1, 2)
    const int exponent = (int)(noise.bits() >> 16) % 31 - 10;                    // 2^-10 .. 2^20
    const float value = std::ldexp(mantissa, exponent);
    many.push_back((noise.bits() & 0x10000u) ? -value : value);
  }
  const MeshOps::Mesh big = meshOfValues(many);
  parts.clear();
  parts.push_back(ThreeMF::Part{"Viele", &big});
  CHECK(readBack(written(parts), model));
  CHECK(model.objects.size() == 1 && model.objects[0].mesh.v == big.v && model.objects[0].mesh.i == big.i);
}

void testLocale()
{
  // The application runs with the user's locale, and a German one prints 1,5. Whatever
  // locale this machine has by that name, the file must not notice; where none is installed
  // the comparison is trivially true and the text check in testNumbers is what guards it.
  MeshOps::Mesh helm, shoulder;
  makeSet(helm, shoulder);
  helm.v[0] = glm::vec3(1.5f, -2.25f, 0.125f);
  std::vector<ThreeMF::Part> parts;
  parts.push_back(ThreeMF::Part{"Helm", &helm});
  const std::string plain = written(parts);

  const char* names[] = {"de_DE.UTF-8", "de_DE.utf8", "de-DE", "German_Germany.1252", "de_DE"};
  bool german = false;
  for (size_t k = 0; k < sizeof(names) / sizeof(names[0]) && !german; k++)
    german = std::setlocale(LC_ALL, names[k]) != nullptr;
  if (german)
  {
    char probe[32];
    std::snprintf(probe, sizeof(probe), "%.1f", 1.5);
    std::printf("meshtest: German locale active, printf gives %s\n", probe);
  }
  CHECK(written(parts) == plain);
  ThreeMF::Model model;
  CHECK(readBack(plain, model));
  CHECK(model.objects.size() == 1 && model.objects[0].mesh.v == helm.v);
  std::setlocale(LC_ALL, "C");
}

// ---- 3MF: names ------------------------------------------------------------------------------

void testNames()
{
  MeshOps::Mesh helm, shoulder;
  makeSet(helm, shoulder);
  const std::string umlaut = "Sch\xC3\xBC" "rze";                 // "Schuerze" with a real u-umlaut
  const std::string ue = "\xC3\xBC";                              // the u-umlaut alone, two bytes
  const std::string smiley = "\xF0\x9F\x98\x80";                  // one character, two UTF-16 units

  const char* given[] = {
    "Schulter", "Schulter", "", "schulter", "  A&B <\"x\"> \t", umlaut.c_str(),
    "\xFF\xFE" "abc", "Zeile1\nZeile2", "Schulter (2)", " \t ", "Teil"};
  const char* expected[] = {
    "Schulter", "Schulter (2)", "Teil", "schulter (3)", "A&B <\"x\">", umlaut.c_str(),
    "??abc", "Zeile1 Zeile2", "Schulter (2) (2)", "Teil (2)", "Teil (3)"};
  const size_t count = sizeof(given) / sizeof(given[0]);

  std::vector<ThreeMF::Part> parts;
  for (size_t k = 0; k < count; k++)
    parts.push_back(ThreeMF::Part{given[k], &helm});
  const std::vector<std::string> names = ThreeMF::objectNames(parts);
  CHECK(names.size() == count);
  for (size_t k = 0; k < count && k < names.size(); k++)
  {
    if (names[k] != expected[k])
      std::printf("  name %d: got \"%s\", expected \"%s\"\n", (int)k, names[k].c_str(), expected[k]);
    CHECK(names[k] == expected[k]);
  }

  // The file carries exactly these names, and the characters XML reserves survive the trip.
  const std::string bytes = written(parts);
  std::vector<ZipEntry> entries;
  CHECK(walkZip(bytes, entries) && entries.size() == 3);
  if (entries.size() == 3)
  {
    CHECK(has(entries[2].data, "name=\"A&amp;B &lt;&quot;x&quot;&gt;\""));
    CHECK(has(entries[2].data, "name=\"" + umlaut + "\""));
  }
  ThreeMF::Model model;
  CHECK(readBack(bytes, model));
  CHECK(model.objects.size() == count);
  for (size_t k = 0; k < count && k < model.objects.size(); k++)
    CHECK(model.objects[k].name == names[k]);

  // White space is more than the space bar. Formwerk trims names the JavaScript way before
  // it compares them, so a no-break space at the end must not make a second "Helm", and a
  // name made of such characters is an empty one. U+200B (zero width space) is the counter
  // example: JavaScript keeps it, so it stays and keeps the name apart.
  const char* spaced[] = {
    "Helm", "Helm\xC2\xA0", "\xE3\x80\x80Helm", "\xC2\xA0", "\xEF\xBB\xBF\xE2\x80\xA8\xE2\x80\xA9",
    "Bein\xE2\x80\xAFlinks", "Arm\xE1\x9A\x80", "\xE2\x81\x9FRock", "Knie\xE2\x80\x80",
    "Hand\xE2\x80\x8A", "Hand\xE2\x80\x8B"};
  const char* trimmed[] = {
    "Helm", "Helm (2)", "Helm (3)", "Teil", "Teil (2)",
    "Bein links", "Arm", "Rock", "Knie",
    "Hand", "Hand\xE2\x80\x8B"};
  const size_t spacedCount = sizeof(spaced) / sizeof(spaced[0]);
  parts.clear();
  for (size_t k = 0; k < spacedCount; k++)
    parts.push_back(ThreeMF::Part{spaced[k], &helm});
  const std::vector<std::string> plain = ThreeMF::objectNames(parts);
  CHECK(plain.size() == spacedCount);
  for (size_t k = 0; k < spacedCount && k < plain.size(); k++)
  {
    if (plain[k] != trimmed[k])
      std::printf("  spaced name %d: got \"%s\", expected \"%s\"\n", (int)k, plain[k].c_str(), trimmed[k]);
    CHECK(plain[k] == trimmed[k]);
  }
  CHECK(readBack(written(parts), model) && model.objects.size() == spacedCount);
  for (size_t k = 0; k < spacedCount && k < model.objects.size(); k++)
    CHECK(model.objects[k].name == plain[k]);

  // Fifty pieces with one name: fifty different names.
  parts.assign(50, ThreeMF::Part{"Platte", &shoulder});
  const std::vector<std::string> plates = ThreeMF::objectNames(parts);
  CHECK(std::set<std::string>(plates.begin(), plates.end()).size() == 50);
  CHECK(plates[0] == "Platte" && plates[49] == "Platte (50)");

  // Long names are cut where the receiver would cut them, on a whole character, and stay
  // different after the cut.
  parts.clear();
  parts.push_back(ThreeMF::Part{std::string(400, 'x'), &helm});
  parts.push_back(ThreeMF::Part{std::string(400, 'x') + "y", &helm});
  parts.push_back(ThreeMF::Part{std::string(149, 'x') + ue + ue, &helm});
  std::string faces;
  for (int k = 0; k < 100; k++)
    faces += smiley;
  parts.push_back(ThreeMF::Part{faces, &helm});
  const std::vector<std::string> cut = ThreeMF::objectNames(parts);
  CHECK(cut.size() == 4);
  if (cut.size() == 4)
  {
    CHECK(cut[0] == std::string(150, 'x'));
    CHECK(cut[1] == std::string(150, 'x') + " (2)");
    CHECK(cut[2] == std::string(149, 'x') + ue);
    CHECK(cut[3].size() == 75 * 4 && cut[3].compare(cut[3].size() - 4, 4, smiley) == 0);
  }
  CHECK(readBack(written(parts), model) && model.objects.size() == 4);
}

// ---- 3MF: what is refused --------------------------------------------------------------------

// write() must say no, say why, and leave the stream untouched.
bool refused(const std::vector<ThreeMF::Part>& parts)
{
  bool ok = true;
  std::string err;
  const std::string bytes = written(parts, &ok, &err);
  return !ok && !err.empty() && bytes.empty();
}

void testRefusals()
{
  MeshOps::Mesh helm, shoulder;
  makeSet(helm, shoulder);
  std::vector<ThreeMF::Part> parts;

  CHECK(refused(parts));                                            // nothing at all

  parts.push_back(ThreeMF::Part{"Helm", &helm});
  parts.push_back(ThreeMF::Part{"Nichts", nullptr});
  CHECK(refused(parts));                                            // a part without a mesh

  // ... which is what a part is until it is given one, whatever was in its memory before.
  // (Placement new without braces: the part is built the way "ThreeMF::Part p;" builds it.)
  alignas(ThreeMF::Part) unsigned char memory[sizeof(ThreeMF::Part)];
  std::memset(memory, 0xFF, sizeof(memory));
  ThreeMF::Part* fresh = new (memory) ThreeMF::Part;
  CHECK(fresh->mesh == nullptr);
  fresh->name = "Vergessen";
  std::vector<ThreeMF::Part> forgotten(parts);
  forgotten[1] = *fresh;
  fresh->~Part();
  CHECK(refused(forgotten));

  MeshOps::Mesh empty;
  parts[1].mesh = &empty;
  CHECK(refused(parts));                                            // ... or without triangles
  std::string err;
  written(parts, nullptr, &err);
  CHECK(has(err, "\"Nichts\""));                                    // and the message names it

  MeshOps::Mesh bad = shoulder;
  bad.i.push_back(0);
  parts[1].mesh = &bad;
  CHECK(refused(parts));                                            // a cut-off triangle

  bad = shoulder;
  bad.i[5] = (uint32_t)bad.v.size();
  CHECK(refused(parts));                                            // an index without a vertex

  bad = shoulder;
  bad.v[3].y = std::numeric_limits<float>::quiet_NaN();
  CHECK(refused(parts));                                            // not a number
  bad.v[3].y = std::numeric_limits<float>::infinity();
  CHECK(refused(parts));
  bad.v[3].y = -2.0e9f;
  CHECK(refused(parts));                                            // 2000 km is not a print

  bad = shoulder;
  bad.i.assign(3, 0);
  bad.i[2] = 1;
  CHECK(refused(parts));                                            // nothing but a collapsed triangle

  // One collapsed triangle among good ones is dropped, not written: the format forbids it.
  bad = shoulder;
  bad.i.push_back(0);
  bad.i.push_back(0);
  bad.i.push_back(1);
  bool ok = false;
  const std::string bytes = written(parts, &ok, &err);
  CHECK(ok && err.empty());
  ThreeMF::Model model;
  CHECK(readBack(bytes, model));
  CHECK(model.objects.size() == 2 && model.objects[1].mesh.i == shoulder.i);

  // A stream that cannot take the bytes is a failed export, not a silent one.
  parts[1].mesh = &shoulder;
  std::ostringstream broken;
  broken.setstate(std::ios::badbit);
  CHECK(!ThreeMF::write(broken, parts, &err));
  CHECK(!err.empty());

  // No place for the message is allowed.
  std::ostringstream out(std::ios::out | std::ios::binary);
  CHECK(ThreeMF::write(out, parts, nullptr));
  parts.clear();
  CHECK(!ThreeMF::write(out, parts, nullptr));
}

void testReadDamage()
{
  MeshOps::Mesh helm, shoulder;
  makeSet(helm, shoulder);
  std::vector<ThreeMF::Part> parts;
  parts.push_back(ThreeMF::Part{"Helm", &helm});
  parts.push_back(ThreeMF::Part{"Schulter links", &shoulder});
  const std::string bytes = written(parts);

  ThreeMF::Model model;
  std::string err;
  CHECK(readBack(bytes, model, &err) && model.objects.size() == 2);

  // Cut off: at the end, in the middle, to nothing.
  CHECK(!readBack(bytes.substr(0, bytes.size() - 10), model, &err));
  CHECK(!err.empty() && model.objects.empty());
  CHECK(!readBack(bytes.substr(0, bytes.size() / 2), model, &err));
  CHECK(!readBack(std::string(), model, &err));
  CHECK(!readBack(std::string(100, 'x'), model, &err));

  // One changed digit in the model: the same size, a valid ZIP, a different part. Only the
  // checksum can tell.
  std::string changed = bytes;
  const size_t digit = changed.find("<vertex x=\"-50\"");
  CHECK(digit != std::string::npos);
  if (digit != std::string::npos)
  {
    changed[digit + 12] = '9';
    CHECK(!readBack(changed, model, &err));
    CHECK(has(err, "CRC"));
  }
}

} // namespace

int main(int argc, char** argv)
{
  testWeldBox();
  testWeldTolerance();
  testWeldTinyTolerance();
  testWeldSeams();
  testComponents();
  testOpenEdges();
  testWatertight();
  testVolume();
  testBadIndices();
  testContainer(argc > 1 ? argv[1] : nullptr);
  testSetKeepsRatioAndOffset();
  testNumbers();
  testLocale();
  testNames();
  testRefusals();
  testReadDamage();

  if (failures == 0)
    std::printf("meshtest: all checks passed\n");
  else
    std::printf("meshtest: %d check(s) FAILED\n", failures);
  return failures;
}
