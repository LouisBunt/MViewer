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
 * PrintRefine.h
 *
 * Smoothing for the print path: Loop subdivision of a welded triangle mesh. Plain C++ and glm
 * like PrintMesh, with no Qt, GL or WoWModel, so tests/prepmeshtest proves it without game
 * data. It works on the two raw arrays of an indexed mesh (the layout of MeshOps::Mesh) and
 * needs nothing else from the plugin.
 *
 * Why it exists: an old helmet has a few hundred triangles, and at wearable size every one of
 * them is a flat facet several centimetres wide. Subdividing rounds those facets. It invents
 * nothing: the detail of a game model is painted into its texture, and no rule turns paint
 * into shape. A refined piece is the same piece with softer bends -- which is what the
 * interface has to say about it.
 */

#ifndef _PRINTREFINE_H_
#define _PRINTREFINE_H_

#include <cstddef>
#include <cstdint>
#include <vector>

#include "glm/glm.hpp"

namespace PrintRefine
{
  // Replaces every triangle by four, `levels` times, and moves the vertices by Loop's rules so
  // that the surface rounds off. v: positions. i: three indices per triangle. The winding is
  // kept, a closed mesh stays closed, and the original vertices keep their indices (new ones
  // are appended).
  //
  // The input must be welded (MeshOps::weld): the rules look at neighbours, and a model that
  // still repeats its vertices along every UV seam has none -- it would come back with the
  // same facets, only cut into smaller ones.
  //
  // What is deliberately NOT rounded, because an armour piece lives from it:
  //  - an edge whose two faces meet at more than creaseDeg stays a sharp crease,
  //  - the rim of an open sheet keeps its outline (it is smoothed along its own line only),
  //  - a point where a crease or rim bends by more than creaseDeg, or where three or more
  //    creases meet, stays exactly where it is,
  //  - an edge with more than two faces (a fin standing on the surface) counts as a crease:
  //    nothing sensible can be averaged across it.
  // Without the crease rule a cube shrinks to a pebble of less than half its volume; with it
  // the cube stays a cube. creaseDeg <= 0 keeps every facet (the mesh only gets finer),
  // creaseDeg >= 180 rounds everything, and a rim into a curve without corners.
  //
  // Triangles that lie on top of each other on the same three vertices -- a sheet the model
  // gives both of its sides, as on many old helmets -- count as one for these rules and are
  // refined alike, so such a sheet is smoothed like a single one and stays two-sided. Two
  // neighbours wound against each other are compared as if one of them were turned over:
  // which side of a sheet comes first in the file says nothing about its shape.
  //
  // Smooth regions shrink towards their own middle -- that is what this scheme does to a
  // coarse mesh, and the coarser the mesh the more. Measured at the default crease angle: a
  // ball of 528 triangles loses 1.7 % of its width at the first level and 2.1 % after two, one
  // of 224 triangles 3.7 % and 4.7 %, one of 120 triangles 6.5 % and 8.1 %. Nor is the loss
  // the same in every direction: where the crease angle keeps some edges and rounds others,
  // the piece is squashed and not scaled (a ball of 48 triangles keeps its equator and its
  // width, and loses 11 % and 14 % of its height). So whoever needs a size -- a helmet that
  // has to fit a head -- measures the piece again after refining and corrects or reports the
  // difference; this function does not scale anything back.
  //
  // Returns false and leaves v and i exactly as they were when
  //  - the result would have more than maxTris triangles (each level multiplies by four),
  //  - levels is negative or creaseDeg is not a number,
  //  - i is no multiple of three long, names a vertex v does not have, or a vertex that is
  //    used has a coordinate that is not a finite number.
  // levels == 0 on a valid mesh changes nothing and returns true. A triangle that names the
  // same vertex twice has no area and is dropped; a mesh with no other triangle comes back
  // empty at once, whatever `levels` is.
  bool loopSubdivide(std::vector<glm::vec3>& v, std::vector<uint32_t>& i, int levels,
                     float creaseDeg = 35, size_t maxTris = 2000000);
}

#endif /* _PRINTREFINE_H_ */
