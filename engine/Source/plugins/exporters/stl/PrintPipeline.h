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
 * PrintPipeline.h
 *
 * Everything a print export does once the geometry has left the model: choose the parts,
 * bring them to one scale, weld, smooth, give sheets a wall, cut to the build volume, write
 * the files, read every one of them back and say what was written. Plain C++ and glm like
 * PrintMesh, with no Qt and no engine header.
 *
 * Why it is not in STLExporter.cpp: that file needs the engine and can only be run with a
 * game installation on Windows. Whatever stays there is untested until somebody exports a
 * character; whatever is here is run by tests/pipelinetest on every machine, files included
 * (they go through the Files interface, which the test keeps in memory). So the exporter only
 * walks the model and hands over triangles with a few facts about each part.
 *
 * Two paths:
 *  - The export of 1.x -- one STL fitted to a height -- keeps its exact arithmetic
 *    (legacyFit) and writes the same bytes as before; flatten() gives it the triangles in
 *    the order 1.x collected them.
 *  - Everything 2.0 added goes through run().
 */

#ifndef _PRINTPIPELINE_H_
#define _PRINTPIPELINE_H_

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <memory>
#include <string>
#include <vector>

#include "glm/glm.hpp"

#include "PartsReport.h"
#include "PrintMesh.h"
#include "PrintRecipe.h"

namespace PrintPipeline
{
  // Vertices closer together than this are one vertex. A game model repeats a vertex along
  // every texture seam at the identical position, so the tolerance only has to absorb the
  // rounding of the skinning; a hundredth of a millimetre is far below what a printer or a
  // slicer resolves and what the real pieces were tried with.
  const float WELD_EPS_MM = 0.01f;

  // What a part is, which decides what may be done to it.
  enum Kind
  {
    Body = 0,        // the character's own skin: never given a wall (it would become a
                     // hollow skin of that wall), never an equipment piece
    BodySheet = 1,   // a geoset of the body that is a sheet without thickness: a cloak, a
                     // skirt, hair cards. Part of the figure, thickened when it really is one
    Merged = 2,      // an equipment piece whose geometry is merged into the character mesh
    Attached = 3,    // an equipment piece that is a model of its own on an attachment point
    Model = 4,       // a model that is not a character: a creature, an object, in one part
    ItemModel = 5    // a model from the game's item folders shown on its own: a helmet or a
                     // weapon without a wearer. One part, treated like an equipment piece
                     // (a wall where it is open, not cut without one)
  };

  struct Part
  {
    Kind kind = Body;
    std::string label;                              // BodySheet, Model: what a hint calls it
    int slot = -1;                                  // Merged, Attached: CharSlots number
    PartsReport::Side side = PartsReport::Middle;
    int itemId = 0;
    PrintMesh::Triangles tris;                      // model units, placed as the viewport shows
  };

  // One stretch of triangles in the order they were collected: `count` triangles that went
  // to parts[part].
  struct Run
  {
    size_t part;
    size_t count;
  };

  struct Input
  {
    std::string modelName;          // UTF-8, for the report
    bool character = false;
    bool bodyShown = true;          // false: the item view hid the body
    int raceId = -1;
    int sex = -1;                   // 0 male, 1 female
    // Height of the character's body in model units, without hair and without equipment;
    // 0 when the model has no body to measure. What "koerper" scales by.
    double bodyHeightUnits = 0.0;
    size_t effectPasses = 0;        // passes left out because they are light, not matter
    std::vector<Part> parts;
    std::vector<Run> order;
  };

  // The index of the part with these facts, added at the end if there is none yet. Two
  // geosets of the same cloak, or the two halves of a model on one attachment point, are one
  // part.
  size_t partFor(Input& in, Kind kind, int slot, PartsReport::Side side, int itemId,
                 const std::string& label);

  // Records that the last `count` triangles of parts[part].tris have just been appended.
  // Call after every stretch, so that flatten() can give the order back.
  void appended(Input& in, size_t part, size_t count);

  // Every triangle in the order it was collected, whichever part it went to: the triangle
  // list of 1.x, on which its export is defined to the byte.
  PrintMesh::Triangles flatten(const Input& in);

  // The scaling of 1.x, statement for statement: the height applies to Z for a standing
  // figure and to the longest side for anything else; the part is fitted, rests on z = 0
  // and is centred; slivers are dropped and, if any went, it is fitted again.
  enum LegacyResult { LegacyOk = 0, LegacyNoExtent = 1, LegacyNothingLeft = 2 };
  struct LegacyFit
  {
    int axis = 2;               // the axis the height was applied to
    double realSizeMm = 0.0;    // the model's own size along it, in millimetres at 914.4/unit
    double extentUnits = 0.0;   // the same in model units
  };
  LegacyResult legacyFit(PrintMesh::Triangles& tris, bool figure, double heightMm, LegacyFit& fit);

  // Where files go. A name is a file name next to the export target, UTF-8, never a path.
  class Files
  {
    public:
      virtual ~Files() {}
      // A binary stream at its beginning that replaces any file of that name; null when it
      // cannot be written. Destroying the stream closes the file.
      virtual std::unique_ptr<std::ostream> create(const std::string& name) = 0;
      // A binary stream to read the file back; null when it cannot be opened.
      virtual std::unique_ptr<std::istream> open(const std::string& name) = 0;
  };

  struct Target
  {
    std::string fileName;    // the chosen file, "Set.3mf"
    std::string base;        // without its last extension, "Set": other names derive from it
    bool threeMf = false;    // the extension is .3mf; everything else is written as STL
    std::string producer;    // "MViewer 2.0.0", for the STL header
  };

  // The name of the parts report for a target: "<base>.teile.json".
  std::string reportName(const Target& target);

  struct Outcome
  {
    std::string error;                // German, UTF-8; set when run() returns false
    PartsReport::Report report;       // what was written (or would be, in a dry run)
    std::vector<std::string> lines;   // the same for a person: German, UTF-8, one per line
    std::vector<std::string> files;   // every file written, the report last
  };

  // The export of 2.0. In order: choose the parts the recipe names, find the one scale,
  // then per part scale, weld, smooth and give equipment and real sheets a wall; join what
  // belongs into one object, put the whole set on the plate with ONE shift, cut objects
  // that are too large, write, read every file back, write the parts report.
  //  - Scale comes before weld (the plan's list has them the other way round): the weld
  //    tolerance WELD_EPS_MM is a distance on the print; a fixed tolerance in model units
  //    would be a different distance at every scale.
  //
  //  - parts "eins": everything in `in` as one object. "teile": one object per equipment
  //    piece (all of them, or those in recipe.slotNumbers), the body only when asked for by
  //    name ("koerper" alone: the body alone).
  //    A model that is not a character is one object either way.
  //  - A target of .3mf gets all objects in that one file. Any other target is STL: "eins"
  //    writes the target itself unless the figure was cut; the pieces of a cut and every
  //    object of "teile" go to "<base>_<nn>_<slot>.stl".
  //  - The parts report is written every time and last; in a dry run it is the only file.
  //  - Read back means: the file is opened again and has to hold the triangles and the
  //    bounds that were meant. A unit mistake makes a perfectly valid file of the wrong size.
  //
  // Returns false with outcome.error set, and no parts report, when there is nothing to
  // export, the scale cannot be found or is refused, or a file cannot be written or does
  // not read back. What could not be done to a part but leaves it usable (no wall where the
  // piece bends too tightly, a cut that left an edge open) is a sentence in
  // outcome.report.hinweise, not an error.
  bool run(const Input& in, const PrintRecipe::Recipe& recipe, const Target& target,
           Files& files, Outcome& outcome);

  // The parts report for an export that took the path of 1.x: one part, the file that was
  // read back. `fit` is what legacyFit() returned, `triangles` and `bounds` what the file
  // holds, `hints` the warnings the exporter raised (UTF-8), in its order: the print page and
  // the hand-over read them from the report, not from the dialog text.
  PartsReport::Report legacyReport(const Input& in, const PrintRecipe::Recipe& recipe,
                                   const Target& target, const LegacyFit& fit,
                                   uint64_t triangles, const PrintMesh::Bounds& bounds,
                                   const std::vector<std::string>& hints);

  // Writes a parts report under reportName(target). False with a German sentence in *err
  // (may be null) when the file cannot be written.
  bool writeReport(Files& files, const Target& target, const PartsReport::Report& report,
                   std::string* err);

  // "1.234,5": a number as a German reader expects it, for the lines of an Outcome.
  std::string german(double value, int decimals);
}

#endif /* _PRINTPIPELINE_H_ */
