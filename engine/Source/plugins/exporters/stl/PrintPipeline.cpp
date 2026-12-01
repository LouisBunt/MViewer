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
 * PrintPipeline.cpp -- see PrintPipeline.h for what happens here and why not in the exporter.
 *
 * The sentences for the user are German with real umlauts, spelled as UTF-8 byte escapes
 * (a literal is closed after each escape so that no following letter is read as part of it):
 * the file stays ASCII and means the same to every compiler, with or without /utf-8 --
 * tests/ compiles it without.
 */

#include "PrintPipeline.h"

#include <algorithm>
#include <cmath>
#include <istream>
#include <limits>
#include <locale>
#include <map>
#include <ostream>
#include <sstream>
#include <tuple>
#include <utility>

#include "MeshOps.h"
#include "PrintCut.h"
#include "PrintRefine.h"
#include "PrintShell.h"
#include "ThreeMF.h"

namespace PrintPipeline
{

namespace
{
  typedef MeshOps::Mesh Mesh;

  // Above this share of open edges a welded part is a sheet (PrintMesh::OPEN_SHEET_RATIO, the
  // rule the 1.x report names sheets by). Measured again here, after welding: the exporter
  // judges a geoset while its vertices are still repeated along every texture seam, which
  // makes closed parts look open.
  const float SHEET_SHARE = PrintMesh::OPEN_SHEET_RATIO;

  // How many parts the lines for a person list one by one before they count the rest.
  const size_t LISTED_PARTS = 8;

  struct Box
  {
    glm::vec3 lo, hi;
    bool valid;
    Box() : lo(0.0f), hi(0.0f), valid(false) {}
    glm::vec3 size() const { return valid ? (hi - lo) : glm::vec3(0.0f); }
    void take(const glm::vec3& p)
    {
      if (!valid)
      {
        lo = hi = p;
        valid = true;
        return;
      }
      lo = (glm::min)(lo, p);
      hi = (glm::max)(hi, p);
    }
    void take(const Box& b)
    {
      if (b.valid)
      {
        take(b.lo);
        take(b.hi);
      }
    }
  };

  // The box of what the triangles use; a vertex nothing names does not count, because no
  // file will hold it.
  Box boxOf(const Mesh& m)
  {
    Box b;
    for (size_t k = 0; k < m.i.size(); k++)
      if (m.i[k] < m.v.size())
        b.take(m.v[m.i[k]]);
    return b;
  }

  Box boxOf(const PrintMesh::Triangles& tris)
  {
    Box b;
    const PrintMesh::Bounds pb = PrintMesh::bounds(tris);
    if (pb.valid)
    {
      b.take(pb.min);
      b.take(pb.max);
    }
    return b;
  }

  int longestAxis(const glm::vec3& size)
  {
    int axis = 0;
    if (size.y > size[axis]) axis = 1;
    if (size.z > size[axis]) axis = 2;
    return axis;
  }

  size_t triangleCount(const Mesh& m) { return m.i.size() / 3; }

  // Removes what no writer writes -- a triangle that names a vertex twice or one that does
  // not exist -- so that the number in the report is the number in the file.
  void scrub(Mesh& m)
  {
    const size_t n = m.v.size();
    size_t kept = 0;
    for (size_t t = 0; t + 2 < m.i.size(); t += 3)
    {
      const uint32_t a = m.i[t], b = m.i[t + 1], c = m.i[t + 2];
      if (a >= n || b >= n || c >= n || a == b || b == c || a == c)
        continue;
      m.i[kept] = a;
      m.i[kept + 1] = b;
      m.i[kept + 2] = c;
      kept += 3;
    }
    m.i.resize(kept);
  }

  void append(Mesh& to, const Mesh& from)
  {
    const uint32_t base = (uint32_t)to.v.size();
    to.v.insert(to.v.end(), from.v.begin(), from.v.end());
    to.i.reserve(to.i.size() + from.i.size());
    for (size_t k = 0; k < from.i.size(); k++)
      to.i.push_back(from.i[k] + base);
  }

  std::string text(double v, int precision)
  {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(precision);
    out << v;
    return out.str();
  }

  std::string count(uint64_t v)
  {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << v;
    return out.str();
  }

  std::string boxText(const glm::vec3& size)
  {
    return german(size.x, 0) + " \xC3\x97" " " + german(size.y, 0) + " \xC3\x97" " " + german(size.z, 0) + " mm";
  }

  bool isEquipment(Kind kind) { return kind == Merged || kind == Attached; }

  // A piece someone wears or holds: given a wall where it is open, and never cut while it is a
  // bare surface. The body and a creature are neither.
  bool isPiece(Kind kind) { return isEquipment(kind) || kind == ItemModel; }

  bool isLoneModel(Kind kind) { return kind == Model || kind == ItemModel; }

  // --- a pair in one mesh ----------------------------------------------------------------------
  // A merged piece often carries both sides in one mesh: both gloves, both boots, both
  // greaves. As one part its box spans the body (a pair of an orc's gloves came out
  // "44 x 154 x 46 cm"), the page judged it too large and the cutter sliced the empty space
  // between the hands. When the piece falls apart into pieces that each lie wholly on one
  // side of the body's middle (Y = 0; the character faces +X, its left is +Y, as the
  // pauldrons' sides are) and none crosses it, it is written as two parts, left and right.
  // (With the viewport mirrored the two are named by where they lie, not by the item.)
  // A piece with anything across the middle (a belt, a chest) stays one. Pieces are found
  // through shared corners, positions compared exactly: the seams of a game mesh repeat
  // the same vertex, and the same vertex is posed to the same place.
  bool splitPair(const Part& whole, Part& left, Part& right)
  {
    const PrintMesh::Triangles& t = whole.tris;
    if (t.size() < 2)
      return false;
    // A coordinate that is no number has no side, and would upset the ordered map below.
    for (size_t k = 0; k < t.size(); k++)
      for (int c = 0; c < 3; c++)
        if (!std::isfinite(t[k].v[c].x) || !std::isfinite(t[k].v[c].y) || !std::isfinite(t[k].v[c].z))
          return false;
    std::map<std::tuple<float, float, float>, uint32_t> corner;
    std::vector<uint32_t> up;
    std::vector<uint32_t> ofTri(t.size() * 3);
    for (size_t k = 0; k < t.size(); k++)
      for (int c = 0; c < 3; c++)
      {
        const glm::vec3& v = t[k].v[c];
        const auto key = std::make_tuple(v.x, v.y, v.z);
        auto it = corner.find(key);
        if (it == corner.end())
        {
          it = corner.insert(std::make_pair(key, (uint32_t)up.size())).first;
          up.push_back((uint32_t)up.size());
        }
        ofTri[k * 3 + (size_t)c] = it->second;
      }
    auto root = [&up](uint32_t a) {
      while (up[a] != a)
      {
        up[a] = up[up[a]];
        a = up[a];
      }
      return a;
    };
    for (size_t k = 0; k < t.size(); k++)
      for (int c = 1; c < 3; c++)
      {
        const uint32_t a = root(ofTri[k * 3]), b = root(ofTri[k * 3 + (size_t)c]);
        if (a != b)
          up[a] = b;
      }

    // Per piece the lowest and highest Y. A piece that reaches across the middle, or so close
    // to it that "left" would be a guess, keeps the whole piece together.
    float lowY = 0.0f, highY = 0.0f;
    for (size_t k = 0; k < t.size(); k++)
      for (int c = 0; c < 3; c++)
      {
        lowY = (k || c) ? (std::min)(lowY, t[k].v[c].y) : t[k].v[c].y;
        highY = (k || c) ? (std::max)(highY, t[k].v[c].y) : t[k].v[c].y;
      }
    const float margin = 0.01f * (highY - lowY);
    std::map<uint32_t, std::pair<float, float> > span;
    for (size_t k = 0; k < t.size(); k++)
    {
      const uint32_t r = root(ofTri[k * 3]);
      for (int c = 0; c < 3; c++)
      {
        const float y = t[k].v[c].y;
        auto it = span.find(r);
        if (it == span.end())
          span.insert(std::make_pair(r, std::make_pair(y, y)));
        else
        {
          it->second.first = (std::min)(it->second.first, y);
          it->second.second = (std::max)(it->second.second, y);
        }
      }
    }
    bool anyLeft = false, anyRight = false;
    for (const auto& kv : span)
    {
      if (kv.second.first > margin)
        anyLeft = true;
      else if (kv.second.second < -margin)
        anyRight = true;
      else
        return false;
    }
    if (!anyLeft || !anyRight)
      return false;

    left.kind = right.kind = whole.kind;
    left.label = right.label = whole.label;
    left.slot = right.slot = whole.slot;
    left.itemId = right.itemId = whole.itemId;
    left.side = PartsReport::Left;
    right.side = PartsReport::Right;
    left.tris.clear();
    right.tris.clear();
    for (size_t k = 0; k < t.size(); k++)
      (span[root(ofTri[k * 3])].first > margin ? left : right).tris.push_back(t[k]);
    return true;
  }

  // The input with every merged pair split into its two sides (splitPair). Only for a
  // recipe in pieces: in one piece it makes no difference. The order of collection is not
  // carried over; only the export of 1.x needs it, and that one never comes here.
  Input pairsApart(const Input& given)
  {
    Input out = given;
    out.parts.clear();
    out.order.clear();
    for (const Part& p : given.parts)
    {
      Part left, right;
      if (p.kind == Merged && p.side == PartsReport::Middle && splitPair(p, left, right))
      {
        out.parts.push_back(left);
        out.parts.push_back(right);
      }
      else
        out.parts.push_back(p);
    }
    return out;
  }

  // The order in which parts are numbered and written: the body first, then the equipment by
  // slot (head before shoulders), left before right, then lone models. The parts come in
  // the order the exporter met them, and the character's items are kept in an unordered set
  // whose order follows heap addresses; without this the same outfit came out as
  // "_01_kopf" in one run and "_03_kopf" in the next, and two exports could not be compared.
  // The key is the one partFor() tells parts apart by, so no two parts compare equal.
  int orderGroup(Kind kind)
  {
    if (kind == Body || kind == BodySheet)
      return 0;
    return isEquipment(kind) ? 1 : 2;
  }

  bool writtenBefore(const Part& a, const Part& b)
  {
    const int ga = orderGroup(a.kind), gb = orderGroup(b.kind);
    if (ga != gb)
      return ga < gb;
    if (a.slot != b.slot)
      return a.slot < b.slot;
    if (a.side != b.side)
      return (int)a.side < (int)b.side;
    if (a.itemId != b.itemId)
      return a.itemId < b.itemId;
    if (a.kind != b.kind)
      return (int)a.kind < (int)b.kind;
    return a.label < b.label;
  }

  // An object on its way into a file.
  struct Piece
  {
    std::string name;
    int slot;
    std::string slotWord;
    PartsReport::Side side;
    int itemId;
    Mesh mesh;
    bool equipmentOnly;     // made of equipment pieces alone: a sheet of it is not cut
    bool hasBareSheet;      // holds a sheet that got no wall
    double wallMm;
    int refined;
    std::string cutFrom;
    Box meant;              // the scaled box before anything was done to the mesh
    Piece() : slot(-1), side(PartsReport::Middle), itemId(0), equipmentOnly(true),
              hasBareSheet(false), wallMm(0.0), refined(0) {}
  };

  std::string partTitle(const Input& in, const Part& p)
  {
    if (isEquipment(p.kind))
      return PartsReport::partName(p.slot, p.side, p.itemId);
    if (p.kind == Body)
      return "K\xC3\xB6" "rper";
    if (!p.label.empty())
      return p.label;
    return in.modelName.empty() ? std::string("Modell") : in.modelName;
  }

  // Smooths one part. Returns the levels that were applied: fewer than asked when the result
  // would have been too large for the level asked.
  int smooth(Mesh& m, int levels, const std::string& title, std::vector<std::string>& hints)
  {
    if (levels <= 0)
      return 0;
    const Box before = boxOf(m);
    int done = levels;
    while (done > 0 && !PrintRefine::loopSubdivide(m.v, m.i, done))
      done--;
    if (done < levels)
      hints.push_back(title + ": Gl\xC3\xA4" "tten nur in " + count((uint64_t)done) + " statt "
                      + count((uint64_t)levels) + " Stufen, sonst w\xC3\xA4" "ren es zu viele Dreiecke.");
    if (done == 0)
      return 0;

    // Smoothing pulls a coarse round part towards its own middle, by up to a twelfth of its
    // width (PrintRefine.h). A helmet that has to fit a head must not get smaller for being
    // smoother, so the part is brought back to its size along its longest side, about its
    // middle. Where it lost more in another direction than that restores, the report says so.
    const Box after = boxOf(m);
    if (!before.valid || !after.valid)
      return done;
    const glm::vec3 was = before.size(), is = after.size();
    const int axis = longestAxis(was);
    if (!(is[axis] > 1e-6f) || !(was[axis] > 1e-6f))
      return done;
    const float back = was[axis] / is[axis];
    if (!(back > 1.0f) || back > 1.25f)
      return done;
    const glm::vec3 from = 0.5f * (after.lo + after.hi), to = 0.5f * (before.lo + before.hi);
    for (size_t k = 0; k < m.v.size(); k++)
      m.v[k] = (m.v[k] - from) * back + to;

    static const char* const AXIS_NAMES[] = { "X", "Y", "Z" };
    for (int a = 0; a < 3; a++)
    {
      const float now = is[a] * back;
      if (a != axis && was[a] - now > 1.0f && was[a] - now > 0.02f * was[a])
        hints.push_back(title + ": durch das Gl\xC3\xA4" "tten in " + AXIS_NAMES[a] + " um "
                        + german(100.0 * (was[a] - now) / was[a], 0) + " % schmaler ("
                        + german(now, 0) + " statt " + german(was[a], 0) + " mm).");
    }
    return done;
  }

  // Gives the open parts of a mesh a wall. True when one was built.
  bool thicken(Mesh& m, double wallMm, const std::string& title, std::vector<std::string>& hints)
  {
    const size_t before = m.v.size();
    std::string warn;
    if (!PrintShell::offsetShell(m.v, m.i, (float)wallMm, true, &warn))
    {
      hints.push_back(title + ": Die Wandst\xC3\xA4" "rke lie\xC3\x9F" " sich nicht aufbauen, das Teil ist "
                      "unver\xC3\xA4" "ndert.");
      return false;
    }
    if (!warn.empty())
      hints.push_back(title + ": " + warn);
    // The second surface is appended to the vertices; none appended means nothing was open.
    return m.v.size() > before;
  }

  // Cuts a piece that does not fit the build volume. Appends what is to be written.
  void divide(const Piece& whole, const PrintRecipe::Recipe& recipe, std::vector<Piece>& out,
              std::vector<std::string>& hints)
  {
    const Box box = boxOf(whole.mesh);
    const glm::vec3 bed((float)recipe.bedMm[0], (float)recipe.bedMm[1], (float)recipe.bedMm[2]);
    const float margin = (float)recipe.marginMm;
    if (!box.valid || PrintCut::fitsBed(box.size(), bed, margin))
    {
      out.push_back(whole);
      return;
    }
    // A surface without thickness has no inside to close: cut level, a helmet would come
    // out as a filled dome and a ring with a lid (PrintCut.h). It is written whole.
    if (whole.equipmentOnly && whole.wallMm <= 0.0 && !MeshOps::watertight(whole.mesh))
    {
      hints.push_back(whole.name + ": zu gro\xC3\x9F" " f\xC3\xBC" "r den Druckraum (" + boxText(box.size())
                      + "), aber nicht zerteilt. Zerteilen braucht eine Wandst\xC3\xA4" "rke: Ohne sie "
                      "ist das Teil eine Fl\xC3\xA4" "che ohne Inneres.");
      out.push_back(whole);
      return;
    }
    const std::vector<glm::vec4> planes = PrintCut::planSplit(box.lo, box.hi, bed, margin);
    if (planes.empty())
    {
      hints.push_back(whole.name + ": zu gro\xC3\x9F" " f\xC3\xBC" "r den Druckraum (" + boxText(box.size())
                      + ") und nicht in h\xC3\xB6" "chstens " + count((uint64_t)PrintCut::MAX_SPLIT_PARTS)
                      + " St\xC3\xBC" "cke zu zerteilen. Unzerteilt geschrieben.");
      out.push_back(whole);
      return;
    }

    std::vector<Mesh> pieces(1, whole.mesh);
    size_t cuts = 0, openCuts = 0;
    for (size_t p = 0; p < planes.size(); p++)
    {
      std::vector<Mesh> next;
      for (size_t k = 0; k < pieces.size(); k++)
      {
        PrintCut::MeshOut below, above;
        bool capped = false;
        if (!PrintCut::cutPlane(pieces[k].v, pieces[k].i, planes[p], below, above, &capped))
        {
          // Not cut at all: the piece stays as it is rather than vanish.
          next.push_back(pieces[k]);
          openCuts++;
          cuts++;
          continue;
        }
        if (!below.i.empty() && !above.i.empty())
        {
          cuts++;
          if (!capped)
            openCuts++;
        }
        if (!below.i.empty())
        {
          Mesh half;
          half.v.swap(below.v);
          half.i.swap(below.i);
          next.push_back(half);
        }
        if (!above.i.empty())
        {
          Mesh half;
          half.v.swap(above.v);
          half.i.swap(above.i);
          next.push_back(half);
        }
      }
      pieces.swap(next);
    }

    for (size_t k = 0; k < pieces.size(); k++)
      scrub(pieces[k]);
    size_t made = 0;
    for (size_t k = 0; k < pieces.size(); k++)
      if (!pieces[k].i.empty())
        made++;
    if (made == 0)
    {
      // Nothing usable came out of the cuts; the part is written whole rather than lost.
      hints.push_back(whole.name + ": lie\xC3\x9F" " sich nicht zerteilen. Unzerteilt geschrieben.");
      out.push_back(whole);
      return;
    }
    size_t number = 0;
    for (size_t k = 0; k < pieces.size(); k++)
    {
      if (pieces[k].i.empty())
        continue;
      number++;
      Piece piece = whole;
      piece.mesh.v.swap(pieces[k].v);
      piece.mesh.i.swap(pieces[k].i);
      piece.name = whole.name + " (St\xC3\xBC" "ck " + count((uint64_t)number) + " von "
                   + count((uint64_t)made) + ")";
      piece.cutFrom = whole.name;
      piece.meant = Box();
      out.push_back(piece);
    }
    if (openCuts > 0)
      hints.push_back(whole.name + ": " + count((uint64_t)openCuts) + " von "
                      + count((uint64_t)cuts) + " Schnitten gingen durch eine Stelle, an der "
                      "das Teil nicht geschlossen ist. Die St\xC3\xBC" "cke sind dort offen.");
    if (whole.hasBareSheet)
      hints.push_back(whole.name + ": enth\xC3\xA4" "lt Fl\xC3\xA4" "chen ohne Wandst\xC3\xA4" "rke. Wo ein Schnitt sie "
                      "ringsum trifft, hat er sie mit einem Deckel verschlossen. Mit "
                      "Wandst\xC3\xA4" "rke exportieren.");
  }

  bool fail(Outcome& outcome, const std::string& why)
  {
    outcome.error = why;
    return false;
  }

  bool sameBox(const Box& a, const Box& b)
  {
    if (!a.valid || !b.valid)
      return false;
    // A file holds the floats that were written; what may differ is the last digit of a
    // number written as decimal text (3MF).
    const float span = (std::max)((std::max)(b.size().x, b.size().y), b.size().z);
    const float tol = 1e-3f + 1e-5f * span;
    for (int a3 = 0; a3 < 3; a3++)
      if (std::fabs(a.lo[a3] - b.lo[a3]) > tol || std::fabs(a.hi[a3] - b.hi[a3]) > tol)
        return false;
    return true;
  }

  PartsReport::Box reportBox(const Box& b)
  {
    PartsReport::Box out;
    for (int a = 0; a < 3; a++)
    {
      out.lo[a] = b.lo[a];
      out.hi[a] = b.hi[a];
    }
    return out;
  }

  void describeFit(const PrintRecipe::Recipe& recipe, PartsReport::Report& report)
  {
    report.passung = recipe.fit == PrintRecipe::FitBody ? "koerper"
                     : recipe.fit == PrintRecipe::FitFactor ? "faktor" : "hoehe";
    report.hoeheMm = recipe.heightMm;
    report.koerperMm = recipe.bodyMm;
    report.feinProzent = recipe.finePct;
  }

  void describeModel(const Input& in, PartsReport::Report& report)
  {
    report.modellName = in.modelName;
    report.charakter = in.character;
    report.rasseId = in.raceId;
    report.geschlecht = in.sex;
    report.koerperhoeheEinheiten = in.bodyHeightUnits;
  }

  std::string numbered(const Target& target, size_t number, size_t total, const std::string& word)
  {
    std::string digits = count((uint64_t)number);
    const size_t width = total > 99 ? 3 : 2;
    while (digits.size() < width)
      digits = "0" + digits;
    return target.base + "_" + digits + "_" + word + ".stl";
  }
}

std::string german(double value, int decimals)
{
  if (!std::isfinite(value))
    return "?";
  if (decimals < 0)
    decimals = 0;
  if (decimals > 6)
    decimals = 6;
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out.setf(std::ios::fixed, std::ios::floatfield);
  out.precision(decimals);
  out << std::fabs(value);
  std::string digits = out.str();
  std::string whole = digits, fraction;
  const size_t point = digits.find('.');
  if (point != std::string::npos)
  {
    whole = digits.substr(0, point);
    fraction = digits.substr(point + 1);
  }
  std::string grouped;
  for (size_t k = 0; k < whole.size(); k++)
  {
    if (k > 0 && (whole.size() - k) % 3 == 0)
      grouped += '.';
    grouped += whole[k];
  }
  // "-0" for a value that rounds to nothing would be a number nobody means.
  bool nothing = true;
  for (size_t k = 0; k < digits.size(); k++)
    if (digits[k] >= '1' && digits[k] <= '9')
      nothing = false;
  std::string result = (value < 0.0 && !nothing) ? "-" : "";
  result += grouped;
  if (!fraction.empty())
    result += "," + fraction;
  return result;
}

size_t partFor(Input& in, Kind kind, int slot, PartsReport::Side side, int itemId,
               const std::string& label)
{
  for (size_t k = 0; k < in.parts.size(); k++)
  {
    const Part& p = in.parts[k];
    if (p.kind == kind && p.slot == slot && p.side == side && p.itemId == itemId
        && p.label == label)
      return k;
  }
  Part p;
  p.kind = kind;
  p.slot = slot;
  p.side = side;
  p.itemId = itemId;
  p.label = label;
  in.parts.push_back(p);
  return in.parts.size() - 1;
}

void appended(Input& in, size_t part, size_t n)
{
  if (n == 0 || part >= in.parts.size())
    return;
  if (!in.order.empty() && in.order.back().part == part)
  {
    in.order.back().count += n;
    return;
  }
  Run run;
  run.part = part;
  run.count = n;
  in.order.push_back(run);
}

PrintMesh::Triangles flatten(const Input& in)
{
  PrintMesh::Triangles all;
  size_t total = 0;
  for (size_t k = 0; k < in.parts.size(); k++)
    total += in.parts[k].tris.size();
  all.reserve(total);
  // Where the next stretch of each part begins.
  std::vector<size_t> at(in.parts.size(), 0);
  for (size_t r = 0; r < in.order.size(); r++)
  {
    const Run& run = in.order[r];
    if (run.part >= in.parts.size())
      continue;
    const PrintMesh::Triangles& src = in.parts[run.part].tris;
    const size_t first = at[run.part];
    const size_t last = (std::min)(first + run.count, src.size());
    all.insert(all.end(), src.begin() + (std::ptrdiff_t)first, src.begin() + (std::ptrdiff_t)last);
    at[run.part] = last;
  }
  // Triangles nobody recorded a stretch for are not lost: they follow, part by part.
  for (size_t k = 0; k < in.parts.size(); k++)
    all.insert(all.end(), in.parts[k].tris.begin() + (std::ptrdiff_t)at[k], in.parts[k].tris.end());
  return all;
}

LegacyResult legacyFit(PrintMesh::Triangles& tris, bool figure, double heightMm, LegacyFit& fit)
{
  // Which extent the number applies to: a character stands, so it is the height. A part on
  // its own does not stand -- a sword lies along X, a shield spreads across X/Y -- and there
  // the number means the long side. These are the statements of the 1.x exporter, in its
  // order and with its types; the test holds them against a copy of the original.
  const int axis = figure ? 2 : PrintMesh::longestAxis(PrintMesh::bounds(tris));
  const double realSizeMm = PrintMesh::bounds(tris).size()[axis] * PrintMesh::MM_PER_MODEL_UNIT;
  fit.axis = axis;
  fit.realSizeMm = realSizeMm;
  fit.extentUnits = PrintMesh::bounds(tris).size()[axis];
  if (PrintMesh::fitExtent(tris, axis, (float)heightMm) <= 0.0f)
    return LegacyNoExtent;
  // Slivers only produce slicer warnings. Dropped after scaling so the threshold is in mm^2;
  // if the extreme point of the figure sat on a sliver, the size moved and is fitted again.
  const size_t degenerate = PrintMesh::dropDegenerate(tris, PrintMesh::MIN_TRIANGLE_AREA_MM2);
  if (degenerate > 0 && PrintMesh::fitExtent(tris, axis, (float)heightMm) <= 0.0f)
    return LegacyNothingLeft;
  return LegacyOk;
}

std::string reportName(const Target& target)
{
  return target.base + ".teile.json";
}

bool writeReport(Files& files, const Target& target, const PartsReport::Report& report,
                 std::string* err)
{
  const std::string name = reportName(target);
  const std::string json = PartsReport::toJson(report);
  bool ok = false;
  {
    std::unique_ptr<std::ostream> out = files.create(name);
    if (out)
    {
      out->write(json.data(), (std::streamsize)json.size());
      out->flush();
      ok = !out->fail();
    }
  }
  if (!ok && err)
    *err = "Der Teilebericht kann nicht geschrieben werden: " + name;
  return ok;
}

PartsReport::Report legacyReport(const Input& in, const PrintRecipe::Recipe& recipe,
                                 const Target& target, const LegacyFit& fit,
                                 uint64_t triangles, const PrintMesh::Bounds& bounds,
                                 const std::vector<std::string>& hints)
{
  PartsReport::Report report;
  report.hinweise = hints;
  describeFit(recipe, report);
  describeModel(in, report);
  report.mmProEinheit = fit.extentUnits > 0.0 ? recipe.heightMm / fit.extentUnits : 0.0;
  report.probelauf = false;

  PartsReport::Entry e;
  e.datei = target.fileName;
  const bool figure = in.character && in.bodyShown;
  e.objekt = figure ? "Figur" : in.character ? "Ausr\xC3\xBC" "stung"
             : in.modelName.empty() ? std::string("Modell") : in.modelName;
  e.slot = -1;
  e.slotWord = in.character ? "figur" : "modell";
  e.seite = PartsReport::Middle;
  e.itemId = 0;
  if (bounds.valid)
    for (int a = 0; a < 3; a++)
    {
      e.huelleMm.lo[a] = bounds.min[a];
      e.huelleMm.hi[a] = bounds.max[a];
    }
  e.dreiecke = triangles;
  // The file of 1.x is the model's triangles as they are: not welded, seams open.
  e.geschlossen = false;
  e.verschweisst = false;
  e.wandMm = 0.0;
  e.verfeinert = 0;
  report.teile.push_back(e);
  return report;
}

bool run(const Input& given, const PrintRecipe::Recipe& recipe, const Target& target,
         Files& files, Outcome& outcome)
{
  outcome = Outcome();
  std::vector<std::string>& hints = outcome.report.hinweise;
  const bool each = recipe.parts == PrintRecipe::PartsEach;
  Input apart;
  if (each)
    apart = pairsApart(given);
  const Input& in = each ? apart : given;
  const bool figure = in.character && in.bodyShown;

  // --- which parts ------------------------------------------------------------------------
  // An empty list means every piece; "koerper" alone means the body alone.
  const bool everyPiece = recipe.slotNumbers.empty() && !recipe.withBody;
  std::vector<size_t> chosen;
  bool any = false;
  for (size_t k = 0; k < in.parts.size(); k++)
  {
    const Part& p = in.parts[k];
    if (p.tris.empty())
      continue;
    any = true;
    bool take = true;
    if (each)
    {
      if (isEquipment(p.kind))
        take = everyPiece
               || std::find(recipe.slotNumbers.begin(), recipe.slotNumbers.end(), p.slot)
                    != recipe.slotNumbers.end();
      else if (isLoneModel(p.kind))
        take = everyPiece;
      else
        take = recipe.withBody;
    }
    if (take)
      chosen.push_back(k);
  }
  std::stable_sort(chosen.begin(), chosen.end(), [&in](size_t a, size_t b) {
    return writtenBefore(in.parts[a], in.parts[b]);
  });
  if (!any)
    return fail(outcome, "Nichts zu exportieren: kein sichtbares Teil mit druckbarer "
                         "Geometrie. Modell oder Teil einblenden.");
  if (chosen.empty())
    return fail(outcome, everyPiece
                           ? "Nichts zu exportieren: Der Charakter tr\xC3\xA4" "gt kein Teil mit eigener "
                             "Geometrie. Kleidung, die nur auf den K\xC3\xB6" "rper gemalt ist, ist kein "
                             "Druckteil."
                           : "Nichts zu exportieren: Keines der gew\xC3\xA4" "hlten Teile hat eigene "
                             "Geometrie.");

  // --- the one scale ----------------------------------------------------------------------
  // For a height the measure is the whole of what is shown, also when only some of it is
  // written: a figure of 200 mm in parts is the 200 mm figure, taken apart.
  Box shown;
  for (size_t k = 0; k < in.parts.size(); k++)
    shown.take(boxOf(in.parts[k].tris));
  const int axis = figure ? 2 : longestAxis(shown.size());
  double factor = 0.0;
  std::string why;
  if (!PrintRecipe::mmPerUnit(recipe, shown.size()[axis], in.bodyHeightUnits, factor, &why))
    return fail(outcome, why);

  // --- per part: scale, weld, smooth, wall ------------------------------------------------
  struct Ready
  {
    size_t part;
    Mesh mesh;
    Box meant;
    bool walled;
    bool bareSheet;
    int refined;
  };
  std::vector<Ready> ready;
  std::vector<std::string> bare;        // equipment that is open and got no wall
  std::vector<std::string> bareSheets;  // sheets of the body that got none
  std::vector<std::string> twoSided;    // no open edge, yet nothing enclosed
  Box scaled;                           // everything chosen at the scale, before any change
  for (size_t c = 0; c < chosen.size(); c++)
  {
    const Part& p = in.parts[chosen[c]];
    const std::string title = partTitle(in, p);
    Ready r;
    r.part = chosen[c];
    r.walled = false;
    r.bareSheet = false;
    r.refined = 0;
    {
      PrintMesh::Triangles tris = p.tris;
      PrintMesh::scaleUniform(tris, factor);
      r.meant = boxOf(tris);
      scaled.take(r.meant);
      r.mesh = MeshOps::weld(tris, WELD_EPS_MM);
    }
    if (r.mesh.i.empty())
    {
      hints.push_back(title + ": Nach dem Verschwei\xC3\x9F" "en bleibt keine Fl\xC3\xA4" "che \xC3\xBC" "brig, "
                      "weggelassen.");
      continue;
    }
    r.refined = smooth(r.mesh, recipe.refine, title, hints);

    const bool sheet = p.kind == BodySheet
                       && PrintMesh::openEdgeRatio(r.mesh.i.data(), r.mesh.i.size()) > SHEET_SHARE;
    if (recipe.wallMm > 0.0 && (isPiece(p.kind) || sheet))
      r.walled = thicken(r.mesh, recipe.wallMm, title, hints);
    scrub(r.mesh);
    if (r.mesh.i.empty())
    {
      hints.push_back(title + ": Nach der Aufbereitung bleibt keine Fl\xC3\xA4" "che \xC3\xBC" "brig, "
                      "weggelassen.");
      continue;
    }

    if (!r.walled && (isPiece(p.kind) || sheet) && !MeshOps::watertight(r.mesh))
    {
      if (MeshOps::openEdges(r.mesh) == 0)
        twoSided.push_back(title);
      else if (sheet)
        bareSheets.push_back(title);
      else
        bare.push_back(title);
      r.bareSheet = true;
    }
    ready.push_back(std::move(r));
  }
  if (ready.empty())
    return fail(outcome, "Nach dem Verschwei\xC3\x9F" "en bleibt keine Geometrie \xC3\xBC" "brig -- nichts "
                         "geschrieben.");

  // --- objects ----------------------------------------------------------------------------
  // "eins": one object. "teile": one per equipment piece and per model; the body with its
  // sheets is one.
  std::vector<Piece> objects;
  int bodyObject = -1;
  for (size_t k = 0; k < ready.size(); k++)
  {
    const Part& p = in.parts[ready[k].part];
    const bool own = each && (isEquipment(p.kind) || isLoneModel(p.kind));
    int at = -1;
    if (own)
    {
      Piece piece;
      piece.name = partTitle(in, p);
      piece.slot = isEquipment(p.kind) ? p.slot : -1;
      piece.slotWord = isEquipment(p.kind) ? PartsReport::slotWord(p.slot) : "modell";
      if (piece.slotWord.empty())
        piece.slotWord = "teil";
      piece.side = p.side;
      piece.itemId = p.itemId;
      objects.push_back(piece);
      at = (int)objects.size() - 1;
    }
    else
    {
      if (bodyObject < 0)
      {
        Piece piece;
        if (each)
        {
          piece.name = "K\xC3\xB6" "rper";
          piece.slotWord = "koerper";
        }
        else
        {
          piece.name = figure ? "Figur" : in.character ? "Ausr\xC3\xBC" "stung"
                       : in.modelName.empty() ? std::string("Modell") : in.modelName;
          piece.slotWord = in.character ? "figur" : "modell";
        }
        objects.push_back(piece);
        bodyObject = (int)objects.size() - 1;
      }
      at = bodyObject;
    }
    Piece& o = objects[(size_t)at];
    append(o.mesh, ready[k].mesh);
    o.meant.take(ready[k].meant);
    o.equipmentOnly = o.equipmentOnly && isPiece(p.kind);
    o.hasBareSheet = o.hasBareSheet || ready[k].bareSheet;
    if (ready[k].walled)
      o.wallMm = recipe.wallMm;
    o.refined = (std::max)(o.refined, ready[k].refined);
    // Free the part's copy as soon as it is in its object.
    std::vector<glm::vec3>().swap(ready[k].mesh.v);
    std::vector<uint32_t>().swap(ready[k].mesh.i);
  }

  // --- onto the plate: one shift for the whole set ----------------------------------------
  // The pieces keep their places relative to each other -- a helmet stays above the
  // shoulders it was modelled with -- and the set as a whole rests on z = 0, centred.
  Box all;
  for (size_t k = 0; k < objects.size(); k++)
    all.take(boxOf(objects[k].mesh));
  const glm::vec3 shift(-0.5f * (all.lo.x + all.hi.x), -0.5f * (all.lo.y + all.hi.y), -all.lo.z);
  for (size_t k = 0; k < objects.size(); k++)
  {
    Mesh& m = objects[k].mesh;
    for (size_t v = 0; v < m.v.size(); v++)
      m.v[v] += shift;
    if (objects[k].meant.valid)
    {
      objects[k].meant.lo += shift;
      objects[k].meant.hi += shift;
    }
  }

  // The number a unit mistake would corrupt, checked where 1.x checked it: a figure in one
  // piece, asked for at a height, has to measure that height before anything was done to it.
  if (recipe.fit == PrintRecipe::FitHeight && !each)
  {
    const double measured = scaled.size()[axis];
    if (std::fabs(measured - recipe.heightMm) > (std::max)(0.5, 0.01 * recipe.heightMm))
      return fail(outcome, "Das Modell misst nach dem Skalieren " + german(measured, 1)
                           + " mm statt " + german(recipe.heightMm, 0) + " mm. Nicht drucken, "
                           "nichts geschrieben.");
  }

  // What smoothing and the wall made of a size. More than the wall can explain is worth a
  // look before twenty hours of printing, but not a reason to refuse the export.
  for (size_t k = 0; k < objects.size(); k++)
  {
    const Piece& o = objects[k];
    const Box now = boxOf(o.mesh);
    if (!now.valid || !o.meant.valid)
      continue;
    const glm::vec3 was = o.meant.size(), is = now.size();
    const float widest = (std::max)((std::max)(was.x, was.y), was.z);
    const float tol = 4.0f * (float)o.wallMm + (std::max)(0.5f, 0.01f * widest)
                      + (o.refined > 0 ? 0.15f * widest : 0.0f);
    for (int a = 0; a < 3; a++)
      if (std::fabs(is[a] - was[a]) > tol)
      {
        hints.push_back(o.name + ": misst nach der Aufbereitung " + boxText(is) + " statt "
                        + boxText(was) + ". Vor dem Druck im Slicer ansehen.");
        break;
      }
  }

  // --- cut --------------------------------------------------------------------------------
  std::vector<Piece> pieces;
  if (recipe.split)
  {
    for (size_t k = 0; k < objects.size(); k++)
      divide(objects[k], recipe, pieces, hints);
  }
  else
    pieces.swap(objects);
  objects.clear();
  if (pieces.empty())
    return fail(outcome, "Nach der Aufbereitung bleibt keine Geometrie \xC3\xBC" "brig -- nichts "
                         "geschrieben.");

  // --- names and files --------------------------------------------------------------------
  // The names go through the 3MF writer's own cleaning whatever the format: Formwerk keeps
  // the names of a file only if every one is non-empty and unique.
  std::vector<ThreeMF::Part> parts3mf(pieces.size());
  for (size_t k = 0; k < pieces.size(); k++)
  {
    parts3mf[k].name = pieces[k].name;
    parts3mf[k].mesh = &pieces[k].mesh;
  }
  const std::vector<std::string> names = ThreeMF::objectNames(parts3mf);

  const bool single = !each && pieces.size() == 1;
  PartsReport::Report& report = outcome.report;
  describeFit(recipe, report);
  describeModel(in, report);
  report.mmProEinheit = factor;
  report.probelauf = recipe.dryRun;

  std::vector<Box> boxes(pieces.size());
  uint64_t allTriangles = 0;
  size_t open = 0;
  for (size_t k = 0; k < pieces.size(); k++)
  {
    const Piece& piece = pieces[k];
    boxes[k] = boxOf(piece.mesh);
    PartsReport::Entry e;
    e.datei = target.threeMf ? target.fileName
              : single ? target.fileName
              : numbered(target, k + 1, pieces.size(), piece.slotWord);
    e.objekt = k < names.size() ? names[k] : piece.name;
    e.slot = piece.slot;
    e.slotWord = piece.slotWord;
    e.seite = piece.side;
    e.itemId = piece.itemId;
    e.huelleMm = reportBox(boxes[k]);
    e.dreiecke = triangleCount(piece.mesh);
    e.geschlossen = MeshOps::watertight(piece.mesh);
    e.schnittVon = piece.cutFrom;
    e.verschweisst = true;
    e.wandMm = piece.wallMm;
    e.verfeinert = piece.refined;
    report.teile.push_back(e);
    allTriangles += e.dreiecke;
    if (!e.geschlossen)
      open++;
  }

  if (!recipe.dryRun)
  {
    if (target.threeMf)
    {
      std::string err;
      bool ok = false;
      {
        std::unique_ptr<std::ostream> out = files.create(target.fileName);
        if (!out)
          return fail(outcome, "Datei kann nicht geschrieben werden: " + target.fileName);
        ok = ThreeMF::write(*out, parts3mf, &err);
        out->flush();
        ok = ok && !out->fail();
      }
      if (!ok)
        return fail(outcome, "Fehler beim Schreiben von " + target.fileName
                             + (err.empty() ? std::string() : " (" + err + ")"));
      outcome.files.push_back(target.fileName);

      // Read back: the acceptance is the file, not the buffer that was handed to the writer.
      ThreeMF::Model model;
      {
        std::unique_ptr<std::istream> back = files.open(target.fileName);
        if (!back || !ThreeMF::read(*back, model, &err))
          return fail(outcome, "Geschrieben, aber nicht als 3MF lesbar: " + target.fileName
                               + (err.empty() ? std::string() : " (" + err + ")"));
      }
      bool same = model.unit == "millimeter" && model.objects.size() == pieces.size();
      for (size_t k = 0; same && k < pieces.size(); k++)
        same = model.objects[k].name == names[k]
               && triangleCount(model.objects[k].mesh) == triangleCount(pieces[k].mesh)
               && sameBox(boxOf(model.objects[k].mesh), boxes[k]);
      if (!same)
        return fail(outcome, "Geschrieben, aber die Datei enth\xC3\xA4" "lt nicht die Teile, die "
                             "gemeint waren (" + target.fileName + "). Nicht drucken.");
    }
    else
    {
      const std::string header = target.producer + " STL mm " + text(factor, 6) + " mm/unit";
      for (size_t k = 0; k < pieces.size(); k++)
      {
        const std::string& name = report.teile[k].datei;
        bool ok = false;
        {
          std::unique_ptr<std::ostream> out = files.create(name);
          if (!out)
            return fail(outcome, "Datei kann nicht geschrieben werden: " + name);
          ok = PrintMesh::writeBinarySTL(*out, MeshOps::soup(pieces[k].mesh), header.c_str());
          out->flush();
          ok = ok && !out->fail();
        }
        if (!ok)
          return fail(outcome, "Fehler beim Schreiben von " + name);
        outcome.files.push_back(name);

        PrintMesh::STLInfo info;
        Box held;
        {
          std::unique_ptr<std::istream> back = files.open(name);
          if (!back || !PrintMesh::readBinarySTL(*back, info, PrintMesh::CONTACT_SLAB_MM))
            return fail(outcome, "Geschrieben, aber nicht als bin\xC3\xA4" "re STL lesbar: " + name);
        }
        if (info.bounds.valid)
        {
          held.take(info.bounds.min);
          held.take(info.bounds.max);
        }
        if (info.triangles != triangleCount(pieces[k].mesh) || !sameBox(held, boxes[k]))
          return fail(outcome, "Geschrieben, aber die Datei " + name + " misst "
                               + boxText(held.size()) + " statt " + boxText(boxes[k].size())
                               + " (" + count(info.triangles) + " von "
                               + count(triangleCount(pieces[k].mesh)) + " Dreiecken). Nicht "
                               "drucken.");
      }
    }
  }

  // --- what the user has to know ----------------------------------------------------------
  struct Listing
  {
    static std::string of(const std::vector<std::string>& names)
    {
      std::string out;
      for (size_t k = 0; k < names.size(); k++)
      {
        if (k == 4)
          return out + " und " + count((uint64_t)(names.size() - k)) + " weitere";
        out += (k == 0 ? "" : ", ") + names[k];
      }
      return out;
    }
  };
  // With a wall asked for, a part that still has none has already said why.
  const std::string advice = recipe.wallMm > 0.0 ? "" : " Mit Wandst\xC3\xA4" "rke exportieren.";
  if (!bare.empty() && recipe.wallMm <= 0.0)
    hints.push_back("Ohne Wandst\xC3\xA4" "rke: " + Listing::of(bare) + ". Solche Teile sind Fl\xC3\xA4" "chen "
                    "ohne Dicke, der Slicer druckt davon nichts." + advice);
  if (!bareSheets.empty() && recipe.wallMm <= 0.0)
    hints.push_back("Ohne Dicke: " + Listing::of(bareSheets) + ". Solche Fl\xC3\xA4" "chen druckt der "
                    "Slicer nicht." + advice);
  if (!twoSided.empty())
    hints.push_back("Doppelte Haut ohne Inneres: " + Listing::of(twoSided) + ". Vorder- und "
                    "R\xC3\xBC" "ckseite liegen aufeinander, der Slicer druckt davon nichts." + advice);
  if (in.effectPasses > 0)
    hints.push_back(count((uint64_t)in.effectPasses) + " Effektfl\xC3\xA4" "chen (Gl\xC3\xBC" "hen, "
                    "Partikel-Ebenen) weggelassen.");

  // --- the report, last -------------------------------------------------------------------
  std::string err;
  if (!writeReport(files, target, report, &err))
    return fail(outcome, err);
  outcome.files.push_back(reportName(target));

  // --- the same for a person --------------------------------------------------------------
  std::vector<std::string>& lines = outcome.lines;
  std::string head;
  if (pieces.size() == 1)
    head = report.teile[0].objekt + " \xC2\xB7" " " + german((double)allTriangles, 0) + " Dreiecke \xC2\xB7" " Box "
           + boxText(boxes[0].size()) + " (X \xC3\x97" " Y \xC3\x97" " Z)";
  else
    head = german((double)pieces.size(), 0) + " Teile \xC2\xB7" " " + german((double)allTriangles, 0)
           + " Dreiecke \xC2\xB7" " zusammen " + boxText(all.size()) + " (X \xC3\x97" " Y \xC3\x97" " Z)";
  lines.push_back(head);

  if (recipe.fit == PrintRecipe::FitBody)
    lines.push_back("Ma\xC3\x9F" "stab f\xC3\xBC" "r " + german(recipe.bodyMm / 10.0, 0) + " cm K\xC3\xB6" "rpergr\xC3\xB6\xC3\x9F" "e: "
                    + german(factor, 1) + " mm je Modelleinheit"
                    + (recipe.finePct != 100.0
                         ? " (Feinanpassung " + german(recipe.finePct, 0) + " %)." : "."));
  else if (recipe.fit == PrintRecipe::FitFactor)
    lines.push_back("Ma\xC3\x9F" "stab " + german(factor, 1) + " mm je Modelleinheit.");
  else
    lines.push_back((axis == 2 ? "H\xC3\xB6" "he " : "L\xC3\xA4" "ngste Seite ") + german(recipe.heightMm, 0)
                    + " mm, das sind " + german(factor, 1) + " mm je Modelleinheit.");

  if (pieces.size() > 1)
    for (size_t k = 0; k < pieces.size(); k++)
    {
      if (k == LISTED_PARTS && pieces.size() > LISTED_PARTS + 1)
      {
        lines.push_back("\xE2\x80\xA6" " und " + german((double)(pieces.size() - k), 0) + " weitere Teile.");
        break;
      }
      lines.push_back(report.teile[k].objekt + ": " + boxText(boxes[k].size())
                      + (report.teile[k].geschlossen ? ", geschlossen" : ", offen"));
    }
  if (open > 0)
    lines.push_back(pieces.size() == 1
                      ? "Das Netz ist nicht geschlossen. Der Slicer oder Formwerk "
                        "(\xE2\x80\x9E" "Netz reparieren\xE2\x80\x9C" ") muss es vor dem Druck schlie\xC3\x9F" "en."
                      : german((double)open, 0) + " von " + german((double)pieces.size(), 0)
                        + " Teilen sind nicht geschlossen. Der Slicer oder Formwerk "
                          "(\xE2\x80\x9E" "Netz reparieren\xE2\x80\x9C" ") muss sie vor dem Druck schlie\xC3\x9F" "en.");

  if (recipe.dryRun)
    lines.push_back("Probelauf: Nur " + reportName(target) + " wurde geschrieben.");
  else if (target.threeMf || single)
    lines.push_back("Geschrieben: " + target.fileName + " und " + reportName(target) + ".");
  else
    lines.push_back("Geschrieben: " + report.teile.front().datei
                    + (pieces.size() > 1 ? " bis " + report.teile.back().datei : std::string())
                    + " und " + reportName(target) + ".");
  for (size_t k = 0; k < hints.size(); k++)
    lines.push_back("\xE2\x9A\xA0" " " + hints[k]);
  return true;
}

}
