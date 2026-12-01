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
 * PrintRecipe.h
 *
 * What a print export was asked to do, read from the plugin's string parameters
 * (ExporterPlugin::setParameter) into one checked value. Plain C++ like PrintMesh, with no Qt
 * and no engine header, so tests/pipelinetest proves the reading, the refusals and the scale
 * arithmetic without game data.
 *
 * Why it is its own unit: the parameters are strings typed by three callers (the print page,
 * the command line, the old export tab), and the plugin keeps the last value of every key it
 * was ever given. So each key is checked here, once, with a German sentence for the user when
 * it is wrong -- a 20 mm helmet written where 200 was meant looks like success in the dialog.
 *
 * The keys (fixed; the print page sends all thirteen every time):
 *   fit.mode         hoehe | koerper | faktor       how the size is chosen (default hoehe)
 *   print.height_mm  10..2000, default 200          hoehe: the printed height
 *   fit.body_mm      300..3000, default 1750        koerper: the wearer's body height
 *   fit.fine_pct     80..125, default 100           koerper, faktor: fine adjustment
 *   fit.mm_per_unit  1..10000, default 914.4        faktor: millimetres per model unit
 *   parts.mode       eins | teile                   one piece, or one per equipment piece
 *   parts.slots      "0,1,9"                        teile: CharSlots numbers, "koerper" for the
 *                                                  body; empty = every piece
 *   prep.wall_mm     0 or 0.4..20, default 0        wall for surfaces without thickness
 *   prep.refine      0..2, default 0                levels of smoothing
 *   prep.split       0 | 1                          cut to the build volume
 *   prep.bed_mm      "256x256x256"                  the build volume
 *   prep.margin_mm   0..50, default 5               air kept to each of its walls
 *   out.dry_run      0 | 1                          measure and report, write no geometry
 *
 * A key that is missing or empty has its default; print.height_mm alone keeps the rule it
 * had before 2.0 (it must be a number), because the export without any new key has to behave
 * exactly as it did.
 */

#ifndef _PRINTRECIPE_H_
#define _PRINTRECIPE_H_

#include <map>
#include <string>
#include <vector>

namespace PrintRecipe
{
  typedef std::map<std::wstring, std::wstring> Parameters;

  enum FitMode
  {
    FitHeight = 0,   // "hoehe": the figure (or the long side of a lone part) gets heightMm
    FitBody = 1,     // "koerper": every piece at the scale at which it fits a wearer of bodyMm
    FitFactor = 2    // "faktor": mmPerUnit as given
  };

  enum PartsMode
  {
    PartsOne = 0,    // "eins": what the viewport shows, in one piece
    PartsEach = 1    // "teile": one object per equipment piece
  };

  // The printed height is fitted to this by default; the two bounds are those of 1.x.
  const double DEFAULT_HEIGHT_MM = 200.0;
  const double MIN_HEIGHT_MM = 10.0;
  const double MAX_HEIGHT_MM = 2000.0;
  const double DEFAULT_BODY_MM = 1750.0;
  // One model unit is a yard (PrintMesh::MM_PER_MODEL_UNIT).
  const double DEFAULT_MM_PER_UNIT = 914.4;
  const double DEFAULT_BED_MM = 256.0;
  const double DEFAULT_MARGIN_MM = 5.0;
  // What a body height may make of a model unit. A human is about 2.1 units tall, a gnome
  // only 1.16 (measured on gnomemale_hd in the running program), the largest tauren about 3.5.
  // The panel offers wearers of 80 to 230 cm, and every such wearer has to be usable on every
  // playable race: 800 / 3.5 = 229 up to 2300 / 1.16 = 1983. Outside 200..2500 the measured
  // height is not that of a character standing upright, and a set printed from it would be
  // scrap. (Centimetres typed for millimetres are already refused by fit.body_mm's own range.)
  const double MIN_BODY_MM_PER_UNIT = 200.0;
  const double MAX_BODY_MM_PER_UNIT = 2500.0;
  // The engine's CharSlots end here (wow_enums.h: NUM_CHAR_SLOTS).
  const int SLOT_COUNT = 14;

  struct Recipe
  {
    FitMode fit = FitHeight;
    double heightMm = DEFAULT_HEIGHT_MM;
    double bodyMm = DEFAULT_BODY_MM;
    double finePct = 100.0;
    double mmPerUnit = DEFAULT_MM_PER_UNIT;

    PartsMode parts = PartsOne;
    // parts.slots: sorted, each slot once. Empty, and withBody false: every equipment piece
    // that has geometry of its own. (Not called "slots": Qt defines that word away wherever
    // its headers are in.)
    std::vector<int> slotNumbers;
    // parts.slots also named "koerper": the body is written as a part of its own.
    bool withBody = false;

    double wallMm = 0.0;
    int refine = 0;
    bool split = false;
    double bedMm[3] = { DEFAULT_BED_MM, DEFAULT_BED_MM, DEFAULT_BED_MM };
    double marginMm = DEFAULT_MARGIN_MM;

    bool dryRun = false;
  };

  bool operator==(const Recipe& a, const Recipe& b);
  inline bool operator!=(const Recipe& a, const Recipe& b) { return !(a == b); }

  // The thirteen keys, sorted.
  const std::vector<std::wstring>& keys();

  // Reads the parameters. Keys this unit does not know are ignored (the map is shared with
  // other exporters' settings). Returns false with one German sentence in *err (UTF-8, may be
  // null) for the first value that is not what its key allows; `out` is then untouched.
  bool parse(const Parameters& parameters, Recipe& out, std::string* err);

  // The recipe as parameters: all thirteen keys, numbers with a point whatever the system's
  // locale says. parse(toParameters(r)) gives r again.
  Parameters toParameters(const Recipe& recipe);

  // True when nothing 2.0 added is asked for: fitted to a height, in one piece, no wall, no
  // smoothing, no cutting, not a dry run. Such an export takes the path of 1.x and writes
  // the same bytes. The fine adjustment and the slot list do not count: they mean nothing
  // for a figure of a given height and are ignored there.
  bool isLegacy(const Recipe& recipe);

  // Millimetres per model unit for this recipe.
  //   hoehe:   heightMm / extentUnits, where extentUnits is the size of what is exported
  //            along the axis the height applies to. The fine adjustment is not applied: a
  //            figure asked for at 200 mm is 200 mm.
  //   koerper: bodyMm / bodyHeightUnits, the height of the character's body in model units,
  //            refused outside MIN/MAX_BODY_MM_PER_UNIT; then the fine adjustment. The range
  //            is checked BEFORE the fine adjustment on purpose: it guards the body
  //            measurement against a model that is no upright character, while fine_pct
  //            (itself held to 80..125) is the wearer's deliberate correction, so 2490 at
  //            125 % gives 3112.5 and is used as asked.
  //   faktor:  mmPerUnit, then the fine adjustment.
  // Returns false with a German sentence in *err when the measure the mode needs is missing
  // (not a positive finite number) or the result is out of range.
  bool mmPerUnit(const Recipe& recipe, double extentUnits, double bodyHeightUnits,
                 double& factor, std::string* err);

  // UTF-8 of a wide string, whichever width wchar_t has here; unpaired surrogates and values
  // that are no character become U+FFFD. For the messages, and for whoever needs the same.
  std::string toUtf8(const std::wstring& text);
}

#endif /* _PRINTRECIPE_H_ */
