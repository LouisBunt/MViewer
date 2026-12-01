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
 * PrintShell.h
 *
 * Gives a surface without thickness a wall. Plain C++ and glm like PrintMesh, with no Qt, GL
 * or WoWModel, so tests/prepmeshtest proves it without game data. It works on the two raw
 * arrays of an indexed mesh (the layout of MeshOps::Mesh).
 *
 * Why it exists: a game helmet is a skin, open at the neck, and a cloak is a single sheet. A
 * slicer prints nothing for a surface that encloses no volume. Here every such surface gets a
 * second one at the distance of the wall, and the two are joined along the open rim, so the
 * piece becomes a closed body of that thickness.
 *
 * What it is not: a repair tool. It moves each vertex along its own normal and does not look
 * at the rest of the piece, so where a wall is thicker than the gap it grows into (two sheets
 * closer together than the wall, the inside of a thin horn) the two walls run through each
 * other. Slicers unite such overlaps on their own; Blender's Solidify followed by a remesh
 * remains the route for a piece that has to be clean.
 */

#ifndef _PRINTSHELL_H_
#define _PRINTSHELL_H_

#include <cstdint>
#include <string>
#include <vector>

#include "glm/glm.hpp"

namespace PrintShell
{
  // Turns every open part of the mesh into a closed body with a wall of wallMm. v: positions,
  // in millimetres. i: three indices per triangle, wound counter-clockwise seen from outside.
  // The input must be welded (MeshOps::weld), otherwise every triangle is its own open part.
  //
  // inward == true: the modelled surface stays the outside and the wall grows behind it. The
  //   piece looks and measures as before, the room inside it gets tighter by the wall.
  // inward == false: the modelled surface becomes the inside and the wall grows in front of
  //   it. The room inside stays, the piece gets larger by the wall.
  //
  // A part is everything connected through shared edges; a vertex alone joins nothing. Where
  // an edge has three or more faces (a fin on a sheet, a gem set into a hole of a helmet on
  // the ring of edges around it), the faces are joined in the pairs that enclose something
  // between them, and a face left without a partner there is open along that edge. Parts
  // that are already closed get no wall: one inside a solid gem would only hollow it out;
  // an open one gets a wall that is closed along all of its open edges. The original vertices keep
  // their indices and positions; the second surface is appended, then the strip along the
  // rim. A mesh with nothing open comes back with true and, unless one of the rules below
  // dropped or turned a triangle, unchanged.
  //
  // A sheet that the model gives both of its sides -- two triangles back to back on the same
  // three vertices, as on many helmets whose inside can be seen -- counts as open: to an edge
  // count it looks closed, but it encloses nothing and a slicer prints nothing for it. Of
  // triangles on the same three vertices only the first is kept (that also removes a face
  // repeated for a second material), and the sheet that is left is turned so that it runs on
  // from its neighbours and then thickened like any other. So do not preselect "the open
  // parts" by counting open edges: hand over every part, the solids come back untouched.
  //
  // A closed part that has both of its sides throughout (a lantern whose inside can be seen)
  // becomes a solid: one side is dropped and the other turned to face outward, whichever
  // came first in the file. A closed part modelled with one side keeps its facing -- inward,
  // it is the cavity of a hollow body.
  //
  // The wall is measured at right angles to the faces, not along the vertex normal: at a fold
  // the second surface is pushed further (up to twice wallMm) so that both flanks keep their
  // thickness. Where the piece bends more tightly than the wall is thick, the second surface
  // would turn inside out; there the wall is made thinner, step by step, until it does not,
  // and *warn says how often that happened.
  //
  // Returns false and leaves v and i exactly as they were when wallMm is not a positive
  // finite number, i is no multiple of three long or names a vertex v does not have, or a
  // vertex that is used has a coordinate that is not a finite number. A triangle that names
  // the same vertex twice has no area and is dropped.
  //
  // *warn (may be null) is cleared, then receives German sentences for the report when the
  // result is not what was asked for: a wall thinner than requested, vertices without a
  // direction to grow in, edges shared by more than two faces or by faces wound against each
  // other (the body is not cleanly closed there), closed parts that enclose next to nothing
  // (the two sides of a sheet cut into triangles differently: no edge is open, so no wall
  // is built, yet there is nothing to print; a part counts as that when it is thinner than
  // 0.1 mm on average and holds less than a thousandth of what its area could). The first
  // four are put in one plain sentence ("Kleine Fehler im Spielmodell (...). Der Slicer
  // repariert so etwas meist selbst."), the last in one of its own. Empty means the wall is
  // as requested.
  bool offsetShell(std::vector<glm::vec3>& v, std::vector<uint32_t>& i, float wallMm,
                   bool inward, std::string* warn);
}

#endif /* _PRINTSHELL_H_ */
