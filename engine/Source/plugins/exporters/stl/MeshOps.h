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
 * MeshOps.h
 *
 * The indexed mesh the print path works on once a piece has left the model, and the handful of
 * questions asked about it. Like PrintMesh this is plain C++ and glm, with no Qt, GL or
 * WoWModel, so tests/meshtest proves it without game data.
 *
 * Why a second representation next to PrintMesh::Triangles: a game model repeats a vertex for
 * every UV seam and every geoset border, so as a triangle list no two faces of it are
 * neighbours. Whether a part is closed, how many loose pieces it has, where a cut has to be
 * capped and what a thickened wall attaches to are all questions about neighbours. weld()
 * makes them answerable; soup() goes back for the STL writer.
 */

#ifndef _MESHOPS_H_
#define _MESHOPS_H_

#include <cstddef>
#include <cstdint>
#include <vector>

#include "glm/glm.hpp"

#include "PrintMesh.h"

namespace MeshOps
{
  // v: positions. i: three indices into v per triangle, wound like the triangles they came
  // from (counter-clockwise seen from outside). A triangle that names a vertex v does not have
  // is skipped by every function below rather than read out of bounds.
  struct Mesh
  {
    std::vector<glm::vec3> v;
    std::vector<uint32_t> i;
  };

  // Merges vertices that lie within eps of each other (straight-line distance, in the unit of
  // the input) and indexes the triangles. A merged vertex keeps the position that was seen
  // first, so welding moves nothing and repeating it changes nothing. The order of vertices and
  // triangles follows the input: the same input gives the same mesh on every run.
  // eps <= 0 merges only identical positions, and so does an eps below the resolution of the
  // coordinates (at no extra cost: there is no "smallest tolerance" that makes it slow).
  // Left out: triangles that fall onto a line or a point by the merge (two corners become one
  // vertex) and triangles with a coordinate that is not a finite number. Every vertex of the
  // result is used by at least one triangle.
  Mesh weld(const PrintMesh::Triangles&, float eps);

  // Back to independent triangles, in order.
  PrintMesh::Triangles soup(const Mesh&);

  // Number of pieces that share no vertex with each other. Vertices no triangle uses do not
  // count. More than one means loose parts: a gem floating above a pauldron, or a seam that
  // weld() could not close with the eps it was given.
  int components(const Mesh&);

  // Number of edges with a triangle on one side only: the edges of a hole or the rim of a
  // sheet. Same counting as PrintMesh::openEdgeRatio. More than 0 means open, but 0 does NOT
  // mean closed: a sheet modelled with a front and a back (every face twice, as capes and
  // tabards can be) has no such edge and no inside either. For "is this a body" ask
  // watertight().
  size_t openEdges(const Mesh&);

  // True when the mesh bounds a body a slicer can fill: it has triangles, every edge is shared
  // by exactly two of them, and they enclose a volume (of either sign -- volume() says whether
  // it is inside out). This, not openEdges() == 0, is what "closed" means in the parts report
  // and what decides whether a part needs a wall thickness: a two-sided sheet is not
  // watertight. Triangles that name a vertex twice have no area and are ignored.
  // Not seen: a single face doubled front and back next to a real body in the same mesh; it
  // has no edge with more than two triangles, and the body's volume hides its lack of one.
  bool watertight(const Mesh&);

  // Enclosed volume, in cubed input units. Positive when the faces point outward, negative for
  // a mesh that is inside out. Only meaningful when watertight() holds: for an open mesh the
  // result depends on where the origin is, for a two-sided sheet it is rounding noise around 0.
  double volume(const Mesh&);
}

#endif /* _MESHOPS_H_ */
