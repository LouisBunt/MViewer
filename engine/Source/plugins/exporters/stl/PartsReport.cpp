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
 * PartsReport.cpp -- see PartsReport.h for the file this writes and who reads it.
 *
 * The German words are UTF-8, spelled as byte escapes in plain (narrow) string literals: the
 * file stays ASCII and means the same to every compiler, with or without /utf-8 -- tests/
 * compiles it without.
 */

#include "PartsReport.h"

#include <cmath>
#include <cstddef>
#include <locale>
#include <sstream>

namespace PartsReport
{

const char* const FORMAT = "mviewer-teile";

namespace
{
  // In the order of the engine's CharSlots (wow_enums.h). The words are the ones the print
  // page reads a slot from (PrintPanel.cpp, slotFromJson) and labels its rows with.
  const char* const SLOT_WORDS[] = {
    "kopf", "schulter", "fuesse", "guertel", "hemd", "beine", "brust", "armschienen",
    "haende", "waffe", "schildhand", "umhang", "wappenrock", "koecher"
  };
  const char* const SLOT_LABELS[] = {
    "Kopf", "Schulter", "F\xC3\xBC\xC3\x9F" "e", "G\xC3\xBC" "rtel", "Hemd", "Beine", "Brust",
    "Armschienen", "H\xC3\xA4" "nde", "Waffe", "Schildhand", "Umhang", "Wappenrock",
    "K\xC3\xB6" "cher"
  };
  const int SLOTS = (int)(sizeof(SLOT_WORDS) / sizeof(SLOT_WORDS[0]));
  // CharSlots: CS_HAND_RIGHT, CS_HAND_LEFT.
  const int SLOT_HAND_RIGHT = 9;
  const int SLOT_HAND_LEFT = 10;

  // How many bytes the UTF-8 sequence starting at s[at] has when it is a valid one: no
  // truncation, no overlong form, no surrogate, nothing above U+10FFFF. 0 otherwise.
  size_t sequenceLength(const std::string& s, size_t at)
  {
    const unsigned char b0 = (unsigned char)s[at];
    size_t n = 0;
    uint32_t c = 0, least = 0;
    if (b0 < 0x80)
      return 1;
    if (b0 >= 0xC2 && b0 <= 0xDF) { n = 2; c = b0 & 0x1Fu; least = 0x80; }
    else if (b0 >= 0xE0 && b0 <= 0xEF) { n = 3; c = b0 & 0x0Fu; least = 0x800; }
    else if (b0 >= 0xF0 && b0 <= 0xF4) { n = 4; c = b0 & 0x07u; least = 0x10000; }
    else
      return 0;
    if (at + n > s.size())
      return 0;
    for (size_t k = 1; k < n; k++)
    {
      const unsigned char b = (unsigned char)s[at + k];
      if ((b & 0xC0) != 0x80)
        return 0;
      c = (c << 6) | (b & 0x3Fu);
    }
    if (c < least || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF))
      return 0;
    return n;
  }

  // The shortest text that reads back as the same number, with a point whatever the locale.
  // A JSON reader takes neither "nan" nor "inf", so a number that is not finite becomes 0.
  std::string number(double v)
  {
    if (!std::isfinite(v))
      return "0";
    if (v == 0.0)
      return "0";   // also for -0, which a reader may or may not keep
    for (int precision = 6; precision <= 17; precision++)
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

  std::string integer(long long v)
  {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << v;
    return out.str();
  }

  std::string triple(const double v[3])
  {
    return "[" + number(v[0]) + ", " + number(v[1]) + ", " + number(v[2]) + "]";
  }

  const char* truth(bool b) { return b ? "true" : "false"; }
}

std::string quote(const std::string& s)
{
  static const char* const HEX = "0123456789abcdef";
  std::string out = "\"";
  size_t at = 0;
  while (at < s.size())
  {
    const unsigned char c = (unsigned char)s[at];
    if (c == '"') { out += "\\\""; at++; }
    else if (c == '\\') { out += "\\\\"; at++; }
    else if (c == '\n') { out += "\\n"; at++; }
    else if (c == '\r') { out += "\\r"; at++; }
    else if (c == '\t') { out += "\\t"; at++; }
    else if (c < 0x20 || c == 0x7F)
    {
      out += "\\u00";
      out += HEX[c >> 4];
      out += HEX[c & 0x0F];
      at++;
    }
    else
    {
      const size_t n = sequenceLength(s, at);
      if (n == 0)
      {
        out += "\xEF\xBF\xBD";   // U+FFFD in place of a byte that is no UTF-8
        at++;
      }
      else
      {
        out.append(s, at, n);
        at += n;
      }
    }
  }
  out += '"';
  return out;
}

std::string slotWord(int slot)
{
  return (slot >= 0 && slot < SLOTS) ? std::string(SLOT_WORDS[slot]) : std::string();
}

std::string slotLabel(int slot)
{
  return (slot >= 0 && slot < SLOTS) ? std::string(SLOT_LABELS[slot]) : std::string();
}

const char* sideWord(Side side)
{
  return side == Left ? "links" : side == Right ? "rechts" : "mitte";
}

std::string partName(int slot, Side side, int itemId)
{
  std::string name = slotLabel(slot);
  if (name.empty())
    name = "Teil";
  if (side != Middle && slot != SLOT_HAND_RIGHT && slot != SLOT_HAND_LEFT)
    name += std::string(" ") + sideWord(side);
  if (itemId > 0)
    name += " \xE2\x80\x93" " Item " + integer(itemId);
  return name;
}

std::string toJson(const Report& r)
{
  std::string j;
  j += "{\n";
  j += "    \"format\": " + quote(FORMAT) + ",\n";
  j += "    \"version\": " + integer(VERSION) + ",\n";
  j += "    \"einheit\": \"mm\",\n";
  // A WoW model stands along Z and faces +X, and the exporter turns nothing.
  j += "    \"achsen\": { \"oben\": \"+Z\", \"vorne\": \"+X\" },\n";
  j += "    \"mmProEinheit\": " + number(r.mmProEinheit) + ",\n";
  j += std::string("    \"probelauf\": ") + truth(r.probelauf) + ",\n";

  j += "    \"passung\": { \"art\": " + quote(r.passung);
  if (r.passung == "koerper")
    j += ", \"koerperMm\": " + number(r.koerperMm) + ", \"feinProzent\": " + number(r.feinProzent);
  else if (r.passung == "faktor")
    j += ", \"feinProzent\": " + number(r.feinProzent);
  else
    j += ", \"hoeheMm\": " + number(r.hoeheMm);
  j += " },\n";

  j += "    \"modell\": { \"name\": " + quote(r.modellName);
  j += std::string(", \"charakter\": ") + truth(r.charakter);
  if (r.rasseId >= 0)
    j += ", \"rasseId\": " + integer(r.rasseId);
  if (r.geschlecht == 0 || r.geschlecht == 1)
    j += std::string(", \"geschlecht\": ") + (r.geschlecht == 0 ? "\"m\"" : "\"w\"");
  if (r.koerperhoeheEinheiten > 0.0)
    j += ", \"koerperhoeheEinheiten\": " + number(r.koerperhoeheEinheiten);
  j += " },\n";

  j += "    \"teile\": [";
  for (size_t k = 0; k < r.teile.size(); k++)
  {
    const Entry& e = r.teile[k];
    const std::string word = (e.slot >= 0 && e.slot < SLOTS) ? slotWord(e.slot) : e.slotWord;
    j += k == 0 ? "\n" : ",\n";
    j += "        {\n";
    j += "            \"datei\": " + quote(e.datei) + ",\n";
    j += "            \"objekt\": " + quote(e.objekt) + ",\n";
    j += "            \"slot\": " + quote(word) + ",\n";
    const int slotNr = (e.slot >= 0 && e.slot < SLOTS) ? e.slot : -1;
    j += "            \"slotNr\": " + integer(slotNr) + ",\n";
    j += "            \"seite\": " + quote(sideWord(e.seite)) + ",\n";
    j += "            \"itemId\": " + integer(e.itemId > 0 ? e.itemId : 0) + ",\n";
    j += "            \"huelleMm\": { \"min\": " + triple(e.huelleMm.lo) + ", \"max\": "
         + triple(e.huelleMm.hi) + " },\n";
    j += "            \"dreiecke\": " + integer((long long)e.dreiecke) + ",\n";
    j += std::string("            \"geschlossen\": ") + truth(e.geschlossen) + ",\n";
    j += "            \"schnittVon\": " + (e.schnittVon.empty() ? std::string("null")
                                                                 : quote(e.schnittVon)) + ",\n";
    j += std::string("            \"aufbereitung\": { \"verschweisst\": ") + truth(e.verschweisst)
         + ", \"wandMm\": " + number(e.wandMm) + ", \"verfeinert\": " + integer(e.verfeinert)
         + " }\n";
    j += "        }";
  }
  j += r.teile.empty() ? "],\n" : "\n    ],\n";

  j += "    \"hinweise\": [";
  for (size_t k = 0; k < r.hinweise.size(); k++)
  {
    j += k == 0 ? "\n" : ",\n";
    j += "        " + quote(r.hinweise[k]);
  }
  j += r.hinweise.empty() ? "]\n" : "\n    ]\n";
  j += "}\n";
  return j;
}

}
