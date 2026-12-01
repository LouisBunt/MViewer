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
 * PartsReport.h
 *
 * The parts report, <base>.teile.json: what a print export wrote, part by part, for programs
 * to read. The print page takes its sizes from it, the hand-over to Formwerk passes it on
 * (FORMWERK-BRUECKE.md describes the fields for whoever reads them there), and a dry run
 * writes nothing else. Plain C++ like PrintMesh, tested by tests/pipelinetest.
 *
 * The file is written by hand rather than through Qt's JSON classes so that this unit, like
 * the rest of the print path, compiles into a test without the plugin; what it has to get
 * right for that -- escaping, numbers that do not follow the system's locale, text that is
 * valid UTF-8 whatever a model is called -- is exactly what the test checks, with Qt's
 * parser as the judge.
 *
 * Shape (format "mviewer-teile", version 1; a reader skips fields it does not know):
 *   { "format", "version", "einheit": "mm", "achsen": { "oben": "+Z", "vorne": "+X" },
 *     "mmProEinheit", "probelauf",
 *     "passung": { "art", "hoeheMm" | "koerperMm" + "feinProzent" | "feinProzent" },
 *     "modell": { "name", "charakter", "rasseId", "geschlecht", "koerperhoeheEinheiten" },
 *     "teile": [ { "datei", "objekt", "slot", "slotNr", "seite", "itemId",
 *                  "huelleMm": { "min": [x, y, z], "max": [x, y, z] },
 *                  "dreiecke", "geschlossen", "schnittVon",
 *                  "aufbereitung": { "verschweisst", "wandMm", "verfeinert" } } ],
 *     "hinweise": [ "..." ] }
 */

#ifndef _PARTSREPORT_H_
#define _PARTSREPORT_H_

#include <cstdint>
#include <string>
#include <vector>

namespace PartsReport
{
  extern const char* const FORMAT;   // "mviewer-teile"
  const int VERSION = 1;

  // Which side of the body a piece belongs to.
  enum Side { Middle = 0, Left = 1, Right = 2 };

  // An enclosing box in millimetres.
  struct Box
  {
    double lo[3];
    double hi[3];
    Box() { lo[0] = lo[1] = lo[2] = hi[0] = hi[1] = hi[2] = 0.0; }
  };

  struct Entry
  {
    std::string datei;        // file name next to the report, never a path
    std::string objekt;       // the object's name inside the file, UTF-8
    int slot = -1;            // CharSlots number; -1 for what has no slot
    std::string slotWord;     // what "slot" says then: "koerper", "figur", "modell"
    Side seite = Middle;
    int itemId = 0;           // 0: not an item
    Box huelleMm;
    uint64_t dreiecke = 0;
    bool geschlossen = false; // watertight (MeshOps::watertight), not merely "no open edge"
    std::string schnittVon;   // the part this piece was cut from; empty: not cut (null)
    bool verschweisst = true;
    double wandMm = 0.0;      // the wall that was built; 0: none
    int verfeinert = 0;       // levels of smoothing applied
  };

  struct Report
  {
    double mmProEinheit = 0.0;
    bool probelauf = false;

    std::string passung;      // "hoehe", "koerper" or "faktor"
    double hoeheMm = 0.0;
    double koerperMm = 0.0;
    double feinProzent = 100.0;

    std::string modellName;
    bool charakter = false;
    int rasseId = -1;         // -1: not known
    int geschlecht = -1;      // 0 male, 1 female, -1 not known
    double koerperhoeheEinheiten = 0.0;   // 0: not measured

    std::vector<Entry> teile;
    std::vector<std::string> hinweise;
  };

  // The report as a JSON text: UTF-8 without a byte order mark, the same bytes for the same
  // report on every machine and under every locale. Text that is not valid UTF-8 has its
  // broken bytes replaced by U+FFFD, a number that is not finite is written as 0 -- the file
  // is always one a JSON reader accepts.
  std::string toJson(const Report& report);

  // A JSON string literal with its quotes, as toJson writes them.
  std::string quote(const std::string& utf8);

  // "kopf", "schulter", "fuesse" ... for a CharSlots number: lower case and ASCII, because
  // it is also part of a file name. Empty for a number that is no slot.
  std::string slotWord(int slot);

  // "Kopf", "Schulter", "Brust" ... as the print page labels its rows (UTF-8).
  std::string slotLabel(int slot);

  // "links", "rechts", "mitte".
  const char* sideWord(Side side);

  // What a part is called: "Schulter links - Item 90001", "Kopf - Item 16955" (with an en
  // dash, UTF-8), "Waffe" for a piece without an item number. The two hand slots say their
  // side by their own name.
  std::string partName(int slot, Side side, int itemId);
}

#endif /* _PARTSREPORT_H_ */
