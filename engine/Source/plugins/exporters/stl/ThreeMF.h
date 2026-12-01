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
 * ThreeMF.h
 *
 * Writes the pieces of a set into one 3MF file: the format every current slicer and Formwerk
 * open, and the one that -- unlike STL -- says which unit its numbers are in and what each
 * piece is called. Plain C++ and glm like PrintMesh, tested by tests/meshtest.
 *
 * What is written is the core specification and nothing else: three entries in a ZIP
 * ([Content_Types].xml, _rels/.rels, 3D/3dmodel.model), one <object> with a <mesh> per part,
 * one <build><item> per object without a transform. Size and position are in the vertices,
 * because readers that ignore metadata (Formwerk does) still have to get them right.
 *
 * The ZIP is written by hand and uncompressed ("stored"): the project has no ZIP library and
 * must not gain a dependency for three entries. Stored entries with a CRC-32 are the oldest
 * and most widely read form of the format; the price is a file roughly as large as the text.
 */

#ifndef _THREEMF_H_
#define _THREEMF_H_

#include <iosfwd>
#include <string>
#include <vector>

#include "MeshOps.h"

namespace ThreeMF
{
  // name: UTF-8, shown by the receiving program. mesh: in millimetres, Z up; not owned and
  // only read during the call. Null until set, so that a part somebody forgot to give a mesh
  // is refused by write() like any other part without triangles instead of being read from
  // wherever the pointer happens to point.
  struct Part
  {
    std::string name;
    const MeshOps::Mesh* mesh = nullptr;
  };

  // Writes all parts into `out`, which must be a binary stream at its beginning. The same
  // parts give the same bytes on every run (no time stamp), so a file can be compared.
  //
  // Refuses, with a German sentence in *err and without writing a byte, when there is no part
  // or a part has no triangle, an index without a vertex, an index count that is no multiple
  // of three, or a coordinate that is not a finite number below 1e9 mm. A half-described piece
  // is worse than no file: the slicer would show the rest and nobody would miss it.
  // Left out silently: triangles that name the same vertex twice, which the specification
  // forbids and MeshOps::weld never produces.
  // err may be null.
  bool write(std::ostream& out, const std::vector<Part>& parts, std::string* err);

  // The object names write() uses for these parts, in order: control characters and every
  // kind of white space (no-break space, ideographic space, byte order mark ...) turned into
  // a plain space, broken UTF-8 into '?', the ends trimmed, cut to 150 characters (UTF-16
  // units, as Formwerk counts), an empty name called "Teil", and a name that is already taken
  // (ignoring ASCII case) numbered
  // "Name (2)", "Name (3)". Formwerk keeps the names of a multi-part file only if every one
  // is non-empty and unique; whoever lists the parts elsewhere (the parts report) must use
  // these names, not the ones passed in.
  std::vector<std::string> objectNames(const std::vector<Part>& parts);

  // Reads a file written by write() back from its bytes, checking every CRC on the way: like
  // PrintMesh::readBinarySTL the acceptance test for an export is the file, not the writer's
  // return value. This is not a general 3MF reader -- it knows stored entries, one model file
  // and plain meshes, which is all write() produces.
  struct Object
  {
    std::string name;
    MeshOps::Mesh mesh;
  };
  struct Model
  {
    std::string unit;
    std::vector<Object> objects;
  };
  bool read(std::istream& in, Model& model, std::string* err);
}

#endif /* _THREEMF_H_ */
