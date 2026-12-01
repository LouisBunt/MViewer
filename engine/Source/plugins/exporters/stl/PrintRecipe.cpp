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
 * PrintRecipe.cpp -- see PrintRecipe.h for the keys and why they are checked in one place.
 *
 * The messages are German with real umlauts, spelled as UTF-8 byte escapes in plain (narrow)
 * string literals, and wide literals spell theirs as \u escapes: the file stays ASCII and
 * means the same to every compiler, with or without /utf-8 -- tests/ compiles it without.
 */

#include "PrintRecipe.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <locale>
#include <sstream>

namespace PrintRecipe
{

namespace
{
  bool fail(std::string* err, const std::string& why)
  {
    if (err)
      *err = why;
    return false;
  }

  bool isSpace(wchar_t c)
  {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == L'\f' || c == L'\v';
  }

  std::wstring trimmed(const std::wstring& s)
  {
    size_t a = 0, b = s.size();
    while (a < b && isSpace(s[a]))
      a++;
    while (b > a && isSpace(s[b - 1]))
      b--;
    return s.substr(a, b - a);
  }

  std::wstring lowered(const std::wstring& s)
  {
    std::wstring out = s;
    for (size_t k = 0; k < out.size(); k++)
      if (out[k] >= L'A' && out[k] <= L'Z')
        out[k] = (wchar_t)(out[k] - L'A' + L'a');
    return out;
  }

  bool isDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }

  // Reads a decimal number from the start of `text` (after white space) and says where it
  // ended. Written by hand because the C library's wcstod follows the process locale: under
  // a German one it stops at the point of "2.5" and reads 2. Here a point and a comma both
  // separate the decimals, whatever the locale, so "2.5" from a script and "2,5" typed by a
  // German hand mean the same. No thousands separators, no hex, no "inf".
  bool readNumber(const std::wstring& text, size_t& pos, double& value)
  {
    size_t p = pos;
    while (p < text.size() && isSpace(text[p]))
      p++;
    std::string token;
    if (p < text.size() && (text[p] == L'+' || text[p] == L'-'))
    {
      if (text[p] == L'-')
        token += '-';
      p++;
    }
    size_t digits = 0;
    while (p < text.size() && isDigit(text[p]))
    {
      token += (char)('0' + (text[p] - L'0'));
      p++;
      digits++;
    }
    if (p < text.size() && (text[p] == L'.' || text[p] == L','))
    {
      // A separator only counts with a digit on one side of it at least: "5." and ".5" are
      // numbers, a lone point or the comma after "5" in "5, 6" with nothing behind is not
      // taken (the digits before it stand on their own).
      size_t q = p + 1;
      std::string fraction;
      while (q < text.size() && isDigit(text[q]))
      {
        fraction += (char)('0' + (text[q] - L'0'));
        q++;
      }
      if (!fraction.empty() || (digits > 0 && text[p] == L'.'))
      {
        token += '.';
        token += fraction;
        digits += fraction.size();
        p = q;
      }
    }
    if (digits == 0)
      return false;
    if (p < text.size() && (text[p] == L'e' || text[p] == L'E'))
    {
      size_t q = p + 1;
      std::string exponent = "e";
      if (q < text.size() && (text[q] == L'+' || text[q] == L'-'))
      {
        exponent += (char)(text[q] == L'-' ? '-' : '+');
        q++;
      }
      size_t expDigits = 0;
      while (q < text.size() && isDigit(text[q]))
      {
        exponent += (char)('0' + (text[q] - L'0'));
        q++;
        expDigits++;
      }
      if (expDigits > 0)
      {
        token += exponent;
        p = q;
      }
    }

    // The token is plain ASCII with a point by now; the classic locale reads exactly that.
    std::istringstream in(token);
    in.imbue(std::locale::classic());
    double v = 0.0;
    in >> v;
    if (in.fail() || !std::isfinite(v))
      return false;
    value = v;
    pos = p;
    return true;
  }

  // A value that has to be a number and nothing else.
  bool wholeNumber(const std::wstring& text, double& value)
  {
    size_t pos = 0;
    if (!readNumber(text, pos, value))
      return false;
    while (pos < text.size() && isSpace(text[pos]))
      pos++;
    return pos == text.size();
  }

  std::string plain(double v)
  {
    // The shortest text that reads back as the same double.
    for (int precision = 15; precision <= 17; precision++)
    {
      std::ostringstream out;
      out.imbue(std::locale::classic());
      out.precision(precision);
      out << v;
      std::istringstream in(out.str());
      in.imbue(std::locale::classic());
      double back = 0.0;
      in >> back;
      if (!in.fail() && back == v)
        return out.str();
    }
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(17);
    out << v;
    return out.str();
  }

  // A number in a German sentence: decimal comma, at most `decimals` places with trailing
  // zeros dropped, thousands grouped with a point from five digits on (as Duden writes
  // them: "1500", "10.000"). Only for messages; toParameters() keeps plain(), which a
  // machine reads back.
  std::string shown(double v, int decimals)
  {
    if (!std::isfinite(v))
      return "?";
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.setf(std::ios::fixed, std::ios::floatfield);
    out.precision(decimals);
    out << std::fabs(v);
    std::string digits = out.str();
    std::string whole = digits, fraction;
    const size_t point = digits.find('.');
    if (point != std::string::npos)
    {
      whole = digits.substr(0, point);
      fraction = digits.substr(point + 1);
    }
    while (!fraction.empty() && fraction[fraction.size() - 1] == '0')
      fraction.erase(fraction.size() - 1);
    std::string grouped;
    for (size_t k = 0; k < whole.size(); k++)
    {
      if (whole.size() > 4 && k > 0 && (whole.size() - k) % 3 == 0)
        grouped += '.';
      grouped += whole[k];
    }
    std::string text = grouped + (fraction.empty() ? std::string() : "," + fraction);
    // "-0" for a value that rounds to nothing would be a number nobody means.
    if (v < 0.0 && text.find_first_not_of("0,.") != std::string::npos)
      text = "-" + text;
    return text;
  }

  std::wstring wide(const std::string& ascii)
  {
    return std::wstring(ascii.begin(), ascii.end());
  }

  std::string quoted(const std::wstring& raw)
  {
    // What was typed, cut where it would no longer fit a dialog line.
    std::wstring shown = raw;
    if (shown.size() > 40)
      shown = shown.substr(0, 40) + L"\u2026";
    return "\xE2\x80\x9E" + toUtf8(shown) + "\xE2\x80\x9C";
  }

  // The value of a key, trimmed; empty when the key is not set.
  std::wstring valueOf(const Parameters& p, const wchar_t* key)
  {
    const Parameters::const_iterator it = p.find(key);
    return it == p.end() ? std::wstring() : trimmed(it->second);
  }

  // A number within [lo, hi]; an empty value leaves `out` at its default.
  bool numberIn(const Parameters& p, const wchar_t* key, const char* what, double lo, double hi,
                const char* unit, double& out, std::string* err)
  {
    const std::wstring raw = valueOf(p, key);
    if (raw.empty())
      return true;
    double v = 0.0;
    if (!wholeNumber(raw, v) || !(v >= lo && v <= hi))
      return fail(err, std::string(what) + " " + quoted(raw) + " ist keine Zahl zwischen "
                         + shown(lo, 3) + " und " + shown(hi, 3) + unit + ".");
    out = v;
    return true;
  }

  bool flag(const Parameters& p, const wchar_t* key, const char* what, bool& out,
            std::string* err)
  {
    const std::wstring raw = lowered(valueOf(p, key));
    if (raw.empty())
      return true;
    if (raw == L"1" || raw == L"true" || raw == L"ja" || raw == L"an")
      out = true;
    else if (raw == L"0" || raw == L"false" || raw == L"nein" || raw == L"aus")
      out = false;
    else
      return fail(err, std::string(what) + " " + quoted(raw) + " ist weder 0 noch 1.");
    return true;
  }
}

std::string toUtf8(const std::wstring& text)
{
  std::string out;
  out.reserve(text.size());
  for (size_t k = 0; k < text.size(); k++)
  {
    // wchar_t is 16 bits wide on Windows (UTF-16, pairs to be joined) and 32 elsewhere.
    const uint32_t mask = sizeof(wchar_t) == 2 ? 0xFFFFu : 0xFFFFFFFFu;
    uint32_t c = (uint32_t)text[k] & mask;
    if (c >= 0xD800 && c <= 0xDBFF && k + 1 < text.size())
    {
      const uint32_t low = (uint32_t)text[k + 1] & mask;
      if (low >= 0xDC00 && low <= 0xDFFF)
      {
        c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
        k++;
      }
    }
    if ((c >= 0xD800 && c <= 0xDFFF) || c > 0x10FFFF)
      c = 0xFFFD;
    if (c < 0x80)
      out += (char)c;
    else if (c < 0x800)
    {
      out += (char)(0xC0 | (c >> 6));
      out += (char)(0x80 | (c & 0x3F));
    }
    else if (c < 0x10000)
    {
      out += (char)(0xE0 | (c >> 12));
      out += (char)(0x80 | ((c >> 6) & 0x3F));
      out += (char)(0x80 | (c & 0x3F));
    }
    else
    {
      out += (char)(0xF0 | (c >> 18));
      out += (char)(0x80 | ((c >> 12) & 0x3F));
      out += (char)(0x80 | ((c >> 6) & 0x3F));
      out += (char)(0x80 | (c & 0x3F));
    }
  }
  return out;
}

bool operator==(const Recipe& a, const Recipe& b)
{
  return a.fit == b.fit && a.heightMm == b.heightMm && a.bodyMm == b.bodyMm
         && a.finePct == b.finePct && a.mmPerUnit == b.mmPerUnit && a.parts == b.parts
         && a.slotNumbers == b.slotNumbers && a.withBody == b.withBody && a.wallMm == b.wallMm
         && a.refine == b.refine && a.split == b.split && a.bedMm[0] == b.bedMm[0]
         && a.bedMm[1] == b.bedMm[1] && a.bedMm[2] == b.bedMm[2] && a.marginMm == b.marginMm
         && a.dryRun == b.dryRun;
}

const std::vector<std::wstring>& keys()
{
  static const wchar_t* const names[] = {
    L"fit.body_mm", L"fit.fine_pct", L"fit.mm_per_unit", L"fit.mode", L"out.dry_run",
    L"parts.mode", L"parts.slots", L"prep.bed_mm", L"prep.margin_mm", L"prep.refine",
    L"prep.split", L"prep.wall_mm", L"print.height_mm"
  };
  static const std::vector<std::wstring> all(names, names + sizeof(names) / sizeof(names[0]));
  return all;
}

bool parse(const Parameters& p, Recipe& out, std::string* err)
{
  if (err)
    err->clear();
  Recipe r;

  // The height first and by the rule of 1.x: the leading number counts ("200.000000", as
  // std::to_wstring writes it, but also "200 mm"), and a value that is no number or out of
  // range is refused even when the mode does not use it. Missing altogether is the default.
  {
    const Parameters::const_iterator it = p.find(L"print.height_mm");
    if (it != p.end())
    {
      size_t pos = 0;
      double v = 0.0;
      if (!readNumber(it->second, pos, v) || !(v >= MIN_HEIGHT_MM && v <= MAX_HEIGHT_MM))
        return fail(err, "Druckh\xC3\xB6" "he " + quoted(it->second) + " ist keine Zahl zwischen "
                           + shown(MIN_HEIGHT_MM, 3) + " und " + shown(MAX_HEIGHT_MM, 3) + " mm.");
      r.heightMm = v;
    }
  }

  {
    const std::wstring raw = lowered(valueOf(p, L"fit.mode"));
    if (raw.empty() || raw == L"hoehe" || raw == L"h\u00F6he")
      r.fit = FitHeight;
    else if (raw == L"koerper" || raw == L"k\u00F6rper")
      r.fit = FitBody;
    else if (raw == L"faktor")
      r.fit = FitFactor;
    else
      return fail(err, "Ma\xC3\x9F" "art " + quoted(raw)
                         + " gibt es nicht. M\xC3\xB6" "glich sind hoehe, koerper und faktor.");
  }

  if (!numberIn(p, L"fit.body_mm", "K\xC3\xB6" "rpergr\xC3\xB6\xC3\x9F" "e", 300.0, 3000.0, " mm",
                r.bodyMm, err))
    return false;
  if (!numberIn(p, L"fit.fine_pct", "Feinanpassung", 80.0, 125.0, " %", r.finePct, err))
    return false;
  if (!numberIn(p, L"fit.mm_per_unit", "Ma\xC3\x9F" "stab", 1.0, 10000.0,
                " mm je Modelleinheit", r.mmPerUnit, err))
    return false;

  {
    const std::wstring raw = lowered(valueOf(p, L"parts.mode"));
    if (raw.empty() || raw == L"eins")
      r.parts = PartsOne;
    else if (raw == L"teile")
      r.parts = PartsEach;
    else
      return fail(err, "Aufteilung " + quoted(raw)
                         + " gibt es nicht. M\xC3\xB6" "glich sind eins und teile.");
  }

  {
    // Numbers of the engine's equipment slots, separated by commas, semicolons or blanks.
    const std::wstring raw = lowered(valueOf(p, L"parts.slots"));
    size_t pos = 0;
    while (pos < raw.size())
    {
      if (isSpace(raw[pos]) || raw[pos] == L',' || raw[pos] == L';')
      {
        pos++;
        continue;
      }
      size_t end = pos;
      while (end < raw.size() && !isSpace(raw[end]) && raw[end] != L',' && raw[end] != L';')
        end++;
      const std::wstring word = raw.substr(pos, end - pos);
      pos = end;
      if (word == L"koerper" || word == L"k\u00F6rper")
      {
        r.withBody = true;
        continue;
      }
      bool digitsOnly = !word.empty() && word.size() <= 3;
      int slot = 0;
      for (size_t k = 0; digitsOnly && k < word.size(); k++)
      {
        digitsOnly = isDigit(word[k]);
        slot = slot * 10 + (int)(word[k] - L'0');
      }
      if (!digitsOnly || slot >= SLOT_COUNT)
        return fail(err, "Teileliste: " + quoted(word) + " ist kein Ausr\xC3\xBC" "stungsplatz "
                           "(0 bis " + shown(SLOT_COUNT - 1, 0) + " oder koerper).");
      r.slotNumbers.push_back(slot);
    }
    std::sort(r.slotNumbers.begin(), r.slotNumbers.end());
    r.slotNumbers.erase(std::unique(r.slotNumbers.begin(), r.slotNumbers.end()), r.slotNumbers.end());
  }

  {
    const std::wstring raw = valueOf(p, L"prep.wall_mm");
    double v = 0.0;
    if (!raw.empty())
    {
      // 0 switches the wall off; below 0.4 mm no nozzle lays a wall at all.
      if (!wholeNumber(raw, v) || !(v == 0.0 || (v >= 0.4 && v <= 20.0)))
        return fail(err, "Wandst\xC3\xA4" "rke " + quoted(raw)
                           + " ist weder 0 (aus) noch eine Zahl zwischen 0,4 und 20 mm.");
      r.wallMm = v;
    }
  }

  {
    const std::wstring raw = valueOf(p, L"prep.refine");
    double v = 0.0;
    if (!raw.empty())
    {
      if (!wholeNumber(raw, v) || !(v == 0.0 || v == 1.0 || v == 2.0))
        return fail(err, "Gl\xC3\xA4" "ttung " + quoted(raw) + " ist keine der Stufen 0, 1 oder 2.");
      r.refine = (int)v;
    }
  }

  if (!flag(p, L"prep.split", "Zerteilen", r.split, err))
    return false;

  {
    // "256x256x256": X, Y and Z of the build volume.
    const std::wstring raw = lowered(valueOf(p, L"prep.bed_mm"));
    if (!raw.empty())
    {
      double bed[3] = { 0.0, 0.0, 0.0 };
      size_t pos = 0;
      bool ok = true;
      for (int axis = 0; axis < 3 && ok; axis++)
      {
        ok = readNumber(raw, pos, bed[axis]) && bed[axis] >= 20.0 && bed[axis] <= 10000.0;
        while (ok && pos < raw.size() && isSpace(raw[pos]))
          pos++;
        if (ok && axis < 2)
        {
          ok = pos < raw.size() && (raw[pos] == L'x' || raw[pos] == L'*' || raw[pos] == L'\u00D7');
          pos++;
        }
      }
      if (!ok || pos != raw.size())
        return fail(err, "Druckraum " + quoted(raw) + " ist nicht von der Form 256x256x256 "
                           "(drei Ma\xC3\x9F" "e zwischen 20 und 10000 mm).");
      for (int axis = 0; axis < 3; axis++)
        r.bedMm[axis] = bed[axis];
    }
  }

  if (!numberIn(p, L"prep.margin_mm", "Rand zum Druckraum", 0.0, 50.0, " mm", r.marginMm, err))
    return false;
  if (!flag(p, L"out.dry_run", "Probelauf", r.dryRun, err))
    return false;

  // A margin that eats the whole bed only matters when the bed is used.
  if (r.split)
  {
    const double least = (std::min)((std::min)(r.bedMm[0], r.bedMm[1]), r.bedMm[2]);
    if (!(least - 2.0 * r.marginMm >= 10.0))
      return fail(err, "Der Druckraum ist mit " + shown(r.marginMm, 2) + " mm Rand auf jeder "
                         "Seite zu klein zum Zerteilen (" + shown(r.bedMm[0], 2) + " \xC3\x97" " "
                         + shown(r.bedMm[1], 2) + " \xC3\x97" " " + shown(r.bedMm[2], 2) + " mm).");
  }

  out = r;
  return true;
}

Parameters toParameters(const Recipe& r)
{
  Parameters p;
  p[L"fit.mode"] = r.fit == FitBody ? L"koerper" : r.fit == FitFactor ? L"faktor" : L"hoehe";
  p[L"print.height_mm"] = wide(plain(r.heightMm));
  p[L"fit.body_mm"] = wide(plain(r.bodyMm));
  p[L"fit.fine_pct"] = wide(plain(r.finePct));
  p[L"fit.mm_per_unit"] = wide(plain(r.mmPerUnit));
  p[L"parts.mode"] = r.parts == PartsEach ? L"teile" : L"eins";
  std::wstring list;
  for (size_t k = 0; k < r.slotNumbers.size(); k++)
  {
    if (!list.empty())
      list += L",";
    list += wide(plain((double)r.slotNumbers[k]));
  }
  if (r.withBody)
    list += list.empty() ? L"koerper" : L",koerper";
  p[L"parts.slots"] = list;
  p[L"prep.wall_mm"] = wide(plain(r.wallMm));
  p[L"prep.refine"] = wide(plain((double)r.refine));
  p[L"prep.split"] = r.split ? L"1" : L"0";
  p[L"prep.bed_mm"] = wide(plain(r.bedMm[0]) + "x" + plain(r.bedMm[1]) + "x" + plain(r.bedMm[2]));
  p[L"prep.margin_mm"] = wide(plain(r.marginMm));
  p[L"out.dry_run"] = r.dryRun ? L"1" : L"0";
  return p;
}

bool isLegacy(const Recipe& r)
{
  return r.fit == FitHeight && r.parts == PartsOne && r.wallMm == 0.0 && r.refine == 0
         && !r.split && !r.dryRun;
}

bool mmPerUnit(const Recipe& r, double extentUnits, double bodyHeightUnits, double& factor,
               std::string* err)
{
  if (err)
    err->clear();
  double f = 0.0;
  if (r.fit == FitHeight)
  {
    if (!(extentUnits > 1e-9) || !std::isfinite(extentUnits))
      return fail(err, "Das Modell hat keine Ausdehnung -- nichts zu skalieren.");
    f = r.heightMm / extentUnits;
  }
  else if (r.fit == FitBody)
  {
    if (!(bodyHeightUnits > 1e-9) || !std::isfinite(bodyHeightUnits))
      return fail(err, "Die K\xC3\xB6" "rpergr\xC3\xB6\xC3\x9F" "e l\xC3\xA4" "sst sich nur an einem "
                       "Charakter messen, und an diesem Modell ist kein K\xC3\xB6" "rper zu finden. "
                       "Einen Charakter laden oder \xE2\x80\x9E" "Figur\xE2\x80\x9C" " w\xC3\xA4" "hlen.");
    f = r.bodyMm / bodyHeightUnits;
    if (!(f >= MIN_BODY_MM_PER_UNIT && f <= MAX_BODY_MM_PER_UNIT))
    {
      return fail(err, "Aus " + shown(r.bodyMm, 1) + " mm K\xC3\xB6" "rpergr\xC3\xB6\xC3\x9F" "e und "
                       "einem Modell von " + shown(bodyHeightUnits, 2) + " Einheiten H\xC3\xB6" "he "
                       "ergibt sich ein Ma\xC3\x9F" "stab von " + shown(f, 0) + " mm je Einheit. "
                       "Brauchbar sind " + shown(MIN_BODY_MM_PER_UNIT, 0) + " bis "
                       + shown(MAX_BODY_MM_PER_UNIT, 0) + ": Das Modell ist kein aufrecht stehender "
                       "Charakter, oder die K\xC3\xB6" "rpergr\xC3\xB6\xC3\x9F" "e stimmt nicht. "
                       "Nichts geschrieben.");
    }
    f *= r.finePct / 100.0;
  }
  else
  {
    f = r.mmPerUnit * r.finePct / 100.0;
  }
  if (!(f > 0.0) || !std::isfinite(f))
    return fail(err, "Der Ma\xC3\x9F" "stab ist keine brauchbare Zahl -- nichts zu skalieren.");
  factor = f;
  return true;
}

}
