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
 * PrintCut.h
 *
 * Cuts a piece that is larger than the printer into pieces that are not. Plain C++ and glm
 * like PrintMesh, with no Qt, GL or WoWModel, so tests/prepmeshtest proves it without game
 * data. It works on the two raw arrays of an indexed mesh (the layout of MeshOps::Mesh).
 *
 * Two halves: planSplit() decides where to cut from nothing but the size of the piece and of
 * the build volume, and cutPlane() makes one cut and closes both halves with a flat face, so
 * that a solid stays a solid and the two faces can be glued onto each other.
 *
 * What is left out on purpose: pins, dovetails and seams that follow the shape. Slicers and
 * Formwerk's Zerleger have them; a straight cut with two flat faces is what they start from.
 */

#ifndef _PRINTCUT_H_
#define _PRINTCUT_H_

#include <cstddef>
#include <cstdint>
#include <vector>

#include "glm/glm.hpp"

namespace PrintCut
{
  // One half of a cut: positions, and three indices per triangle. The same layout as
  // MeshOps::Mesh, declared here so that this file needs nothing else from the plugin.
  struct MeshOut
  {
    std::vector<glm::vec3> v;
    std::vector<uint32_t> i;
  };

  // More pieces than this are not a plan but a mistake in the numbers (a piece in metres on a
  // bed in millimetres); planSplit() then proposes nothing.
  const size_t MAX_SPLIT_PARTS = 512;

  // Cuts the mesh along a plane. plane = (nx, ny, nz, d) names the points p with
  // nx*p.x + ny*p.y + nz*p.z = d; the normal need not have length 1 (d is in units of its
  // length: (0, 0, 2, 10) is the plane z = 5). `above` receives what lies on the side the
  // normal points to, `below` the rest. v, i: a welded mesh, three indices per triangle,
  // wound counter-clockwise seen from outside.
  //
  // Each half holds the triangles of its side in their original order (the ones the plane
  // runs through are clipped), followed by the faces that close the cut. Those are built
  // wherever the cut edge runs round in a closed loop: loops inside loops become rings, so a
  // hollow or thickened piece keeps its cavity. The cap of `below` faces along the normal,
  // the one of `above` against it. Both halves get the same points along the cut, so they
  // fit onto each other exactly.
  //
  // *capped (may be null) says whether everything the plane ran through is watertight again.
  // It is false when
  //  - some stretch of the cut edge did not close into a loop, or
  //  - the plane ran through a part that has an open edge anywhere -- a part being everything
  //    connected through shared vertices. A sheet has no inside to close, and a body with a
  //    hole in its skin stays open at the hole.
  // The caller then has to say that the halves are not watertight. *capped is true in every
  // other case, also when the plane misses the mesh and one half is simply empty, or when
  // only parts the plane does not touch are open.
  //
  // Loops that did close are capped whatever *capped says. Stretches that did not -- where
  // edges have three or more faces, as on bodies with geosets laid over each other and on
  // flaps standing on a surface -- are closed where that can be done without laying a lid
  // over an opening, so that a few edges stay open instead of the whole cross-section:
  //  - Stretches that end close to where they began, or to where another begins, are put end
  //    to end and closed with straight lines when the gaps add up to no more than a quarter
  //    of their length (the wall of a fin whose foot stands on another wall).
  //  - What is left is led back to its beginning along cut edge that did close, or along
  //    other stretches, by the shortest way (a skirt over a body: the ring is the skirt's
  //    bulge). The ring is taken when it runs round the right way; its cap may lie over that
  //    of the loop, as the geosets lie over each other.
  // Neither ever starts or ends a closing line on the mesh's own open rim: that is the cut
  // through a sheet with a slit in it, and a lid over it would be worse than none.
  //
  // Good to know:
  //  - A vertex closer to the plane than a millionth of the mesh's size counts as lying on it
  //    and is not cut again: a box cut along one of its own faces gives the whole box and an
  //    empty half, not the box and a film without thickness. A triangle lying in the plane
  //    goes to the half it is the lid of.
  //  - A closed loop is capped even when its part is open elsewhere; *capped is then false.
  //    A bowl that is open at the top and cut level halfway becomes a closed dish and a ring
  //    with a lid. That is right for a figure whose skin has a few small holes and wrong for
  //    a surface without thickness (a helmet open at the neck would come out as a filled
  //    dome), and the cut cannot tell the two apart. So give a sheet its wall first
  //    (PrintShell) and cut only then; a sheet without a wall should not be cut at all.
  //  - Where two bodies in the mesh run through each other (thickened shells that overlap),
  //    each gets its own cap; the caps overlap as the bodies do.
  //  - An open rim that happens to lie in the plane is not a cut and gets no cap.
  //  - Where the surface touches the plane along one of its own edges from one side only (the
  //    crest of a dent), the two parts of the cap meet in that edge: four faces on one edge.
  //    The half has no open edge, but it is two lobes that touch, and a strict manifold test
  //    will say so.
  //
  // Returns false, with both halves empty and *capped false, when the normal has no length or
  // is not finite, i is no multiple of three long or names a vertex v does not have, or a
  // vertex that is used has a coordinate that is not a finite number. The input is not
  // changed -- unless it is itself handed in as `below` or `above`, which is allowed: it is
  // then replaced by that half. A triangle that names the same vertex twice has no area and
  // is dropped.
  bool cutPlane(const std::vector<glm::vec3>& v, const std::vector<uint32_t>& i, glm::vec4 plane,
                MeshOut& below, MeshOut& above, bool* capped);

  // Where to cut a piece with the bounds minMm..maxMm so that every part fits a build volume
  // of bedMm with marginMm of air on each of its six sides (the room is bedMm - 2 * marginMm
  // along every axis; a negative margin counts as none). Returns planes for cutPlane(),
  // each with one of the three axes as its normal: first those across X, then Y, then Z, in
  // rising order. Empty when the piece fits as it is.
  //
  // The plan is the smallest number of parts, all of the same size along each axis: a piece
  // that is a little too long becomes two halves, not one full bed and a sliver. A part may be
  // turned on the bed (a tall part laid down), so each of the six ways of matching the axes of
  // the piece to those of the bed is tried and the one with the fewest parts wins; on a tie
  // the one with the fewest cuts, then the one that needs no turning.
  //
  // To apply a plan, cut with the first plane, then cut every half that is not empty with the
  // next one, and so on: nx * ny * nz parts at most.
  //
  // Also empty when there is no plan: a number is not finite, max is below min, the margin
  // leaves no room on the bed, or more than MAX_SPLIT_PARTS parts would be needed. fitsBed()
  // tells the two meanings of "empty" apart.
  std::vector<glm::vec4> planSplit(glm::vec3 minMm, glm::vec3 maxMm, glm::vec3 bedMm,
                                   float marginMm);

  // True when a box of sizeMm fits the build volume bedMm with marginMm of air on each side,
  // turned whichever way suits it. The rule planSplit() plans by, for the report: a piece
  // that does not fit and gets no plan cannot be cut to this bed.
  bool fitsBed(glm::vec3 sizeMm, glm::vec3 bedMm, float marginMm);
}

#endif /* _PRINTCUT_H_ */
