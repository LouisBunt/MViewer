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
 * ThreeMF.cpp -- see ThreeMF.h for what lives here and why the ZIP is written by hand.
 *
 * Messages are German like the rest of the print report, and kept to ASCII on purpose: this
 * file is also compiled by the tests, without the plugin's /utf-8 switch.
 */

#include "ThreeMF.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <istream>
#include <iterator>
#include <ostream>
#include <unordered_map>
#include <unordered_set>

namespace ThreeMF
{

namespace
{
  const char CONTENT_TYPES_PATH[] = "[Content_Types].xml";
  const char CONTENT_TYPES[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">\n"
    "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>\n"
    "<Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/>\n"
    "</Types>\n";

  const char RELS_PATH[] = "_rels/.rels";
  const char RELS[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">\n"
    "<Relationship Target=\"/3D/3dmodel.model\" Id=\"rel0\" "
    "Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/>\n"
    "</Relationships>\n";

  const char MODEL_PATH[] = "3D/3dmodel.model";

  // Beyond this a coordinate is a mistake, not a print (1e9 mm = 1000 km), and the number
  // writer below can promise its digits.
  const double COORDINATE_LIMIT = 1.0e9;
  // Finer than any printer and any float coordinate of a part on a plate: 1e-12 mm.
  const int DECIMALS_MAX = 12;
  // Formwerk cuts names at 180 UTF-16 units before it compares them. Stay below that, with
  // room for the " (12)" that makes a name unique -- or two names that differ only at their
  // far end would arrive as the same one and all names would be discarded.
  const size_t NAME_UNITS_MAX = 150;
  // Without the ZIP64 extension every size and offset is 32 bits wide.
  const uint64_t MODEL_BYTES_MAX = 0xFFF00000ull;
  // 3MF indexes vertices with a signed 32-bit number.
  const size_t VERTICES_MAX = 0x7FFFFFFFu;

  const uint32_t ZIP_LOCAL = 0x04034b50u;
  const uint32_t ZIP_CENTRAL = 0x02014b50u;
  const uint32_t ZIP_END = 0x06054b50u;

  // 10^0 .. 10^22: every one of them is exact in a double.
  const double* powersOfTen()
  {
    struct Table
    {
      double p[23];
      Table()
      {
        p[0] = 1.0;
        for (int k = 1; k < 23; k++)
          p[k] = p[k - 1] * 10.0;
      }
    };
    static const Table table;
    return table.p;
  }

  // CRC-32 as ZIP wants it (reflected, polynomial 0xEDB88320). Feed 0 for the first block and
  // the previous result for the next.
  uint32_t crc32(uint32_t crc, const char* data, size_t length)
  {
    struct Table
    {
      uint32_t t[256];
      Table()
      {
        for (uint32_t n = 0; n < 256; n++)
        {
          uint32_t c = n;
          for (int k = 0; k < 8; k++)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
          t[n] = c;
        }
      }
    };
    static const Table table;
    crc = ~crc;
    for (size_t k = 0; k < length; k++)
      crc = table.t[(crc ^ (unsigned char)data[k]) & 0xFFu] ^ (crc >> 8);
    return ~crc;
  }

  // ---- text --------------------------------------------------------------------------------

  // Decodes one UTF-8 character at pos and steps over it. A byte that does not start a valid,
  // shortest-form sequence gives false and is stepped over alone.
  bool nextCodePoint(const std::string& s, size_t& pos, uint32_t& cp)
  {
    const unsigned char lead = (unsigned char)s[pos];
    int extra = 0;
    uint32_t smallest = 0;
    if (lead < 0x80) { cp = lead; pos++; return true; }
    else if (lead >= 0xC2 && lead <= 0xDF) { extra = 1; cp = lead & 0x1Fu; smallest = 0x80; }
    else if (lead >= 0xE0 && lead <= 0xEF) { extra = 2; cp = lead & 0x0Fu; smallest = 0x800; }
    else if (lead >= 0xF0 && lead <= 0xF4) { extra = 3; cp = lead & 0x07u; smallest = 0x10000; }
    else { pos++; return false; }

    if (pos + (size_t)extra >= s.size())
    {
      pos++;
      return false;                                 // cut off in the middle
    }
    for (int k = 1; k <= extra; k++)
    {
      const unsigned char c = (unsigned char)s[pos + (size_t)k];
      if ((c & 0xC0u) != 0x80u) { pos++; return false; }
      cp = (cp << 6) | (c & 0x3Fu);
    }
    const bool surrogate = cp >= 0xD800 && cp <= 0xDFFF;
    if (cp < smallest || cp > 0x10FFFF || surrogate) { pos++; return false; }
    pos += (size_t)extra + 1;
    return true;
  }

  void appendUtf8(std::string& out, uint32_t cp)
  {
    if (cp < 0x80)
      out += (char)cp;
    else if (cp < 0x800)
    {
      out += (char)(0xC0u | (cp >> 6));
      out += (char)(0x80u | (cp & 0x3Fu));
    }
    else if (cp < 0x10000)
    {
      out += (char)(0xE0u | (cp >> 12));
      out += (char)(0x80u | ((cp >> 6) & 0x3Fu));
      out += (char)(0x80u | (cp & 0x3Fu));
    }
    else
    {
      out += (char)(0xF0u | (cp >> 18));
      out += (char)(0x80u | ((cp >> 12) & 0x3Fu));
      out += (char)(0x80u | ((cp >> 6) & 0x3Fu));
      out += (char)(0x80u | (cp & 0x3Fu));
    }
  }

  // What JavaScript's trim() takes off the ends of a string, beyond the control characters
  // cleanName() replaces anyway. Formwerk compares names after trim(): a name that differs
  // from another only by such a character, or consists of nothing else, would be unique or
  // non-empty here and not there -- and one such name costs the file all of its names.
  bool isScriptSpace(uint32_t cp)
  {
    return cp == 0x00A0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 ||
           cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000 || cp == 0xFEFF;
  }

  // A name every XML parser accepts and Formwerk keeps: see objectNames() in the header.
  std::string cleanName(const std::string& raw)
  {
    std::string out;
    size_t units = 0;
    for (size_t pos = 0; pos < raw.size();)
    {
      uint32_t cp = 0;
      if (!nextCodePoint(raw, pos, cp))
        cp = '?';
      // Control characters are not allowed in XML 1.0 at all (or, for tab and line breaks,
      // turn into spaces inside an attribute anyway); U+FFFE/U+FFFF are not characters.
      if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0) || isScriptSpace(cp))
        cp = ' ';
      else if (cp == 0xFFFE || cp == 0xFFFF)
        cp = '?';
      if (cp == ' ' && out.empty())
        continue;
      const size_t width = cp >= 0x10000 ? 2 : 1;
      if (units + width > NAME_UNITS_MAX)
        break;
      units += width;
      appendUtf8(out, cp);
    }
    while (!out.empty() && out[out.size() - 1] == ' ')
      out.erase(out.size() - 1);
    if (out.empty())
      out = "Teil";
    return out;
  }

  std::string foldAscii(std::string s)
  {
    for (size_t k = 0; k < s.size(); k++)
      if (s[k] >= 'A' && s[k] <= 'Z')
        s[k] = (char)(s[k] - 'A' + 'a');
    return s;
  }

  void appendEscaped(std::string& out, const std::string& s)
  {
    for (size_t k = 0; k < s.size(); k++)
      switch (s[k])
      {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        // Not required inside an attribute, but readers that scan for the end of a tag
        // instead of parsing (Formwerk's does, for speed) stop at the first '>'.
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out += s[k];
      }
  }

  void appendIndex(std::string& out, uint64_t value)
  {
    char digits[24];
    int count = 0;
    do
    {
      digits[count++] = (char)('0' + (int)(value % 10));
      value /= 10;
    } while (value != 0);
    while (count > 0)
      out += digits[--count];
  }

  // A coordinate as plain decimal text: the shortest of 6 to 10 significant digits that reads
  // back as the same float, never an exponent, never a locale. printf would be shorter to
  // write and wrong on the user's machine: a German locale prints 1,5, and that is not a
  // number in XML. At most 12 decimals: exact down to a ten-thousandth of a millimetre,
  // rounded below that, and 0 below 1e-12.
  void appendNumber(std::string& out, float value)
  {
    const double magnitude = std::fabs((double)value);
    if (!(magnitude > 0.0))
    {
      out += '0';                                   // also -0: "-0" is legal but pointless
      return;
    }
    const double* p10 = powersOfTen();
    const int exponent = (int)std::floor(std::log10(magnitude));
    uint64_t scaled = 0;
    int decimals = 0;
    for (int digits = 6; digits <= 10; digits++)
    {
      decimals = digits - 1 - exponent;
      if (decimals < 0) decimals = 0;
      if (decimals > DECIMALS_MAX) decimals = DECIMALS_MAX;
      scaled = (uint64_t)std::llround(magnitude * p10[decimals]);
      if ((float)((double)scaled / p10[decimals]) == (float)magnitude || decimals == DECIMALS_MAX)
        break;
    }
    if (scaled == 0)
    {
      out += '0';
      return;
    }

    char digit[24];                                 // least significant first
    int count = 0;
    while (scaled != 0)
    {
      digit[count++] = (char)('0' + (int)(scaled % 10));
      scaled /= 10;
    }
    if (value < 0.0f)
      out += '-';
    if (count <= decimals)
      out += '0';
    else
      for (int k = count - 1; k >= decimals; k--)
        out += digit[k];

    int lowest = 0;                                 // trailing zeros of the fraction go
    while (lowest < decimals && (lowest >= count || digit[lowest] == '0'))
      lowest++;
    if (lowest < decimals)
    {
      out += '.';
      for (int k = decimals - 1; k >= lowest; k--)
        out += (k < count) ? digit[k] : '0';
    }
  }

  // ---- writing -----------------------------------------------------------------------------

  // Where the model text goes. A local file header carries the size and the CRC of the data
  // that follows it, so both must be known before the first byte of data: the text is
  // produced twice, once into a counter and once into the file. Building it in memory first
  // would be simpler and cost a few hundred megabytes for a refined set.
  class Sink
  {
  public:
    explicit Sink(std::ostream* out) : out_(out), crc_(0), size_(0) { text.reserve(CHUNK + 512); }

    std::string text;                               // append here, then call settle()

    void settle()
    {
      if (text.size() >= CHUNK)
        flush();
    }
    void flush()
    {
      crc_ = crc32(crc_, text.data(), text.size());
      size_ += text.size();
      if (out_)
        out_->write(text.data(), (std::streamsize)text.size());
      text.clear();
    }
    uint32_t crc() const { return crc_; }
    uint64_t size() const { return size_; }

  private:
    static const size_t CHUNK = 1u << 16;
    std::ostream* out_;
    uint32_t crc_;
    uint64_t size_;
  };

  bool sameVertexTwice(uint32_t a, uint32_t b, uint32_t c)
  {
    return a == b || b == c || a == c;
  }

  void emitModel(Sink& sink, const std::vector<Part>& parts, const std::vector<std::string>& names)
  {
    std::string& t = sink.text;
    t += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
         "<model unit=\"millimeter\" xml:lang=\"de-DE\" "
         "xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\">\n"
         "<metadata name=\"Application\">MViewer</metadata>\n"
         "<resources>\n";
    for (size_t p = 0; p < parts.size(); p++)
    {
      const MeshOps::Mesh& mesh = *parts[p].mesh;
      t += "<object id=\"";
      appendIndex(t, p + 1);
      t += "\" type=\"model\" name=\"";
      appendEscaped(t, names[p]);
      t += "\">\n<mesh>\n<vertices>\n";
      for (size_t k = 0; k < mesh.v.size(); k++)
      {
        t += "<vertex x=\"";
        appendNumber(t, mesh.v[k].x);
        t += "\" y=\"";
        appendNumber(t, mesh.v[k].y);
        t += "\" z=\"";
        appendNumber(t, mesh.v[k].z);
        t += "\"/>\n";
        sink.settle();
      }
      t += "</vertices>\n<triangles>\n";
      for (size_t k = 0; k + 2 < mesh.i.size(); k += 3)
      {
        if (sameVertexTwice(mesh.i[k], mesh.i[k + 1], mesh.i[k + 2]))
          continue;
        t += "<triangle v1=\"";
        appendIndex(t, mesh.i[k]);
        t += "\" v2=\"";
        appendIndex(t, mesh.i[k + 1]);
        t += "\" v3=\"";
        appendIndex(t, mesh.i[k + 2]);
        t += "\"/>\n";
        sink.settle();
      }
      t += "</triangles>\n</mesh>\n</object>\n";
    }
    t += "</resources>\n<build>\n";
    for (size_t p = 0; p < parts.size(); p++)
    {
      t += "<item objectid=\"";
      appendIndex(t, p + 1);
      t += "\"/>\n";
    }
    t += "</build>\n</model>\n";
    sink.flush();
  }

  void put16(std::string& out, uint32_t v)
  {
    out += (char)(v & 0xFFu);
    out += (char)((v >> 8) & 0xFFu);
  }
  void put32(std::string& out, uint32_t v)
  {
    put16(out, v & 0xFFFFu);
    put16(out, (v >> 16) & 0xFFFFu);
  }

  struct Entry
  {
    std::string path;
    uint32_t crc;
    uint32_t size;
    uint32_t offset;
  };

  // The fields a local header and a directory record share, from "version needed" to the
  // length of the extra field.
  void putCommon(std::string& out, const Entry& e)
  {
    put16(out, 20);                                 // version needed: 2.0
    put16(out, 0);                                  // flags: sizes are in the header, names ASCII
    put16(out, 0);                                  // method: stored
    put16(out, 0);                                  // time 00:00:00
    put16(out, 0x0021);                             // date 1980-01-01, the format's zero
    put32(out, e.crc);
    put32(out, e.size);                             // compressed
    put32(out, e.size);                             // uncompressed
    put16(out, (uint32_t)e.path.size());
    put16(out, 0);                                  // no extra field
  }

  std::string localHeader(const Entry& e)
  {
    std::string h;
    put32(h, ZIP_LOCAL);
    putCommon(h, e);
    h += e.path;
    return h;
  }

  bool fail(std::string* err, const std::string& why)
  {
    if (err)
      *err = why;
    return false;
  }

  // ---- reading -----------------------------------------------------------------------------

  uint32_t get16(const std::string& d, size_t at)
  {
    return (uint32_t)(unsigned char)d[at] | ((uint32_t)(unsigned char)d[at + 1] << 8);
  }
  uint32_t get32(const std::string& d, size_t at)
  {
    return get16(d, at) | (get16(d, at + 2) << 16);
  }

  bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

  // The value of attribute `name` in the inside of a tag, entities resolved. False if absent.
  bool attribute(const char* b, const char* e, const char* name, std::string& value)
  {
    const size_t nameLength = std::strlen(name);
    while (b < e)
    {
      while (b < e && (isSpace(*b) || *b == '/'))
        b++;
      const char* keyStart = b;
      while (b < e && *b != '=' && !isSpace(*b) && *b != '/')
        b++;
      const char* keyEnd = b;
      while (b < e && isSpace(*b))
        b++;
      if (b >= e || *b != '=')
        continue;                                   // a bare word: the element name
      b++;
      while (b < e && isSpace(*b))
        b++;
      if (b >= e || (*b != '"' && *b != '\''))
        return false;
      const char quote = *b++;
      const char* valueStart = b;
      while (b < e && *b != quote)
        b++;
      if (b >= e)
        return false;
      const char* valueEnd = b++;
      if ((size_t)(keyEnd - keyStart) != nameLength || std::memcmp(keyStart, name, nameLength) != 0)
        continue;

      value.clear();
      for (const char* c = valueStart; c < valueEnd; c++)
      {
        if (*c != '&')
        {
          value += *c;
          continue;
        }
        const char* semi = c;
        while (semi < valueEnd && *semi != ';')
          semi++;
        const std::string ref(c + 1, semi);
        if (ref == "amp") value += '&';
        else if (ref == "lt") value += '<';
        else if (ref == "gt") value += '>';
        else if (ref == "quot") value += '"';
        else if (ref == "apos") value += '\'';
        else value += '?';
        c = semi;
      }
      return true;
    }
    return false;
  }

  // Plain decimal text as appendNumber writes it; anything else is refused, not guessed.
  bool parseNumber(const std::string& s, float& out)
  {
    const double* p10 = powersOfTen();
    size_t k = 0;
    bool negative = false;
    if (k < s.size() && (s[k] == '-' || s[k] == '+'))
      negative = s[k++] == '-';
    uint64_t mantissa = 0;
    int significant = 0, decimals = 0;
    bool point = false, any = false;
    for (; k < s.size(); k++)
    {
      if (s[k] == '.')
      {
        if (point)
          return false;
        point = true;
        continue;
      }
      if (s[k] < '0' || s[k] > '9')
        return false;
      any = true;
      if (significant >= 18)
      {
        if (!point)
          return false;                             // more integer digits than a print has
        continue;                                   // digits no float can hold
      }
      mantissa = mantissa * 10 + (uint64_t)(s[k] - '0');
      if (mantissa != 0)
        significant++;
      if (point)
        decimals++;
    }
    if (!any || decimals > 22)
      return false;
    const double value = (double)mantissa / p10[decimals];
    out = (float)(negative ? -value : value);
    return true;
  }

  bool parseIndex(const std::string& s, uint32_t& out)
  {
    if (s.empty() || s.size() > 10)
      return false;
    uint64_t value = 0;
    for (size_t k = 0; k < s.size(); k++)
    {
      if (s[k] < '0' || s[k] > '9')
        return false;
      value = value * 10 + (uint64_t)(s[k] - '0');
    }
    if (value > 0xFFFFFFFFull)
      return false;
    out = (uint32_t)value;
    return true;
  }

  bool tagIs(const char* b, const char* e, const char* name)
  {
    const size_t n = std::strlen(name);
    if ((size_t)(e - b) < n || std::memcmp(b, name, n) != 0)
      return false;
    return (size_t)(e - b) == n || isSpace(b[n]) || b[n] == '/';
  }

  bool parseModel(const char* p, const char* end, Model& model, std::string* err)
  {
    model.unit = "millimeter";                      // the specification's default
    Object* current = nullptr;
    std::string a, b, c;
    while (p < end)
    {
      const char* lt = (const char*)std::memchr(p, '<', (size_t)(end - p));
      if (!lt)
        break;
      const char* gt = (const char*)std::memchr(lt, '>', (size_t)(end - lt));
      if (!gt)
        return fail(err, "3MF: Modell bricht mitten in einem Element ab");
      const char* in = lt + 1;
      p = gt + 1;

      if (tagIs(in, gt, "vertex"))
      {
        glm::vec3 v;
        if (!current)
          return fail(err, "3MF: Eckpunkt ohne Objekt");
        if (!attribute(in, gt, "x", a) || !attribute(in, gt, "y", b) || !attribute(in, gt, "z", c) ||
            !parseNumber(a, v.x) || !parseNumber(b, v.y) || !parseNumber(c, v.z))
          return fail(err, "3MF: Eckpunkt ohne lesbare Koordinaten");
        current->mesh.v.push_back(v);
      }
      else if (tagIs(in, gt, "triangle"))
      {
        uint32_t i1 = 0, i2 = 0, i3 = 0;
        if (!current)
          return fail(err, "3MF: Dreieck ohne Objekt");
        if (!attribute(in, gt, "v1", a) || !attribute(in, gt, "v2", b) || !attribute(in, gt, "v3", c) ||
            !parseIndex(a, i1) || !parseIndex(b, i2) || !parseIndex(c, i3))
          return fail(err, "3MF: Dreieck ohne lesbare Eckpunktnummern");
        current->mesh.i.push_back(i1);
        current->mesh.i.push_back(i2);
        current->mesh.i.push_back(i3);
      }
      else if (tagIs(in, gt, "object"))
      {
        model.objects.push_back(Object());
        current = &model.objects.back();
        attribute(in, gt, "name", current->name);
      }
      else if (tagIs(in, gt, "/object"))
        current = nullptr;
      else if (tagIs(in, gt, "model"))
        attribute(in, gt, "unit", model.unit);
    }

    for (const Object& o : model.objects)
      for (size_t k = 0; k < o.mesh.i.size(); k++)
        if (o.mesh.i[k] >= o.mesh.v.size())
          return fail(err, "3MF: Dreieck nennt einen Eckpunkt, den es nicht gibt");
    return true;
  }
}

std::vector<std::string> objectNames(const std::vector<Part>& parts)
{
  std::vector<std::string> names;
  std::unordered_set<std::string> taken;
  // Where the numbering of a name left off, so a thousand parts of one name are numbered in
  // one pass instead of each trying every number before it.
  std::unordered_map<std::string, uint64_t> lastNumber;
  names.reserve(parts.size());
  for (const Part& part : parts)
  {
    const std::string base = cleanName(part.name);
    std::string name = base;
    uint64_t& number = lastNumber.emplace(foldAscii(base), 1).first->second;
    while (!taken.insert(foldAscii(name)).second)
    {
      name = base + " (";
      appendIndex(name, ++number);
      name += ")";
    }
    names.push_back(name);
  }
  return names;
}

bool write(std::ostream& out, const std::vector<Part>& parts, std::string* err)
{
  if (err)
    err->clear();
  if (parts.empty())
    return fail(err, "3MF: kein Teil zum Schreiben");

  const std::vector<std::string> names = objectNames(parts);
  for (size_t p = 0; p < parts.size(); p++)
  {
    const std::string who = "3MF: Teil \"" + names[p] + "\" ";
    const MeshOps::Mesh* mesh = parts[p].mesh;
    if (!mesh || mesh->i.empty())
      return fail(err, who + "hat keine Dreiecke");
    if (mesh->i.size() % 3 != 0)
      return fail(err, who + "hat eine Indexliste, die nicht in Dreiecke aufgeht");
    if (mesh->v.size() > VERTICES_MAX)
      return fail(err, who + "hat zu viele Eckpunkte");
    size_t written = 0;
    for (size_t k = 0; k < mesh->i.size(); k += 3)
    {
      const uint32_t a = mesh->i[k], b = mesh->i[k + 1], c = mesh->i[k + 2];
      if (a >= mesh->v.size() || b >= mesh->v.size() || c >= mesh->v.size())
        return fail(err, who + "nennt einen Eckpunkt, den es nicht gibt");
      if (!sameVertexTwice(a, b, c))
        written++;
    }
    if (written == 0)
      return fail(err, who + "hat keine Dreiecke");
    for (size_t k = 0; k < mesh->v.size(); k++)
      for (int axis = 0; axis < 3; axis++)
      {
        const double value = (double)mesh->v[k][axis];
        if (!std::isfinite(value) || std::fabs(value) > COORDINATE_LIMIT)
          return fail(err, who + "hat eine Koordinate, die keine brauchbare Zahl ist");
      }
  }

  Sink counter(nullptr);
  emitModel(counter, parts, names);
  if (counter.size() > MODEL_BYTES_MAX)
    return fail(err, "3MF: mehr als 4 GB, so viel fasst eine Datei dieser Art nicht");

  Entry entries[3];
  entries[0].path = CONTENT_TYPES_PATH;
  entries[0].size = (uint32_t)(sizeof(CONTENT_TYPES) - 1);
  entries[0].crc = crc32(0, CONTENT_TYPES, sizeof(CONTENT_TYPES) - 1);
  entries[1].path = RELS_PATH;
  entries[1].size = (uint32_t)(sizeof(RELS) - 1);
  entries[1].crc = crc32(0, RELS, sizeof(RELS) - 1);
  entries[2].path = MODEL_PATH;
  entries[2].size = (uint32_t)counter.size();
  entries[2].crc = counter.crc();

  // Offsets are counted here, not asked of the stream: tellp() is -1 on a stream that
  // cannot seek, and the archive starts where this function starts writing.
  uint64_t offset = 0;
  for (int k = 0; k < 3; k++)
  {
    Entry& e = entries[k];
    e.offset = (uint32_t)offset;
    const std::string header = localHeader(e);
    out.write(header.data(), (std::streamsize)header.size());
    offset += header.size();
    if (k == 0)
      out.write(CONTENT_TYPES, (std::streamsize)e.size);
    else if (k == 1)
      out.write(RELS, (std::streamsize)e.size);
    else
    {
      Sink file(&out);
      emitModel(file, parts, names);
      // The second pass must be the first one byte for byte, or the header written above
      // describes a different file.
      if (file.size() != counter.size() || file.crc() != counter.crc())
        return fail(err, "3MF: Schreiben fehlgeschlagen");
    }
    offset += e.size;
  }

  std::string directory;
  for (int k = 0; k < 3; k++)
  {
    const Entry& e = entries[k];
    put32(directory, ZIP_CENTRAL);
    put16(directory, 20);                           // written by: 2.0, FAT attributes
    putCommon(directory, e);
    put16(directory, 0);                            // no comment
    put16(directory, 0);                            // disk 0
    put16(directory, 0);                            // internal attributes
    put32(directory, 0);                            // external attributes
    put32(directory, e.offset);
    directory += e.path;
  }
  const uint32_t directorySize = (uint32_t)directory.size();
  put32(directory, ZIP_END);
  put16(directory, 0);                              // this disk
  put16(directory, 0);                              // disk with the directory
  put16(directory, 3);                              // entries on this disk
  put16(directory, 3);                              // entries in all
  put32(directory, directorySize);
  put32(directory, (uint32_t)offset);
  put16(directory, 0);                              // no archive comment
  out.write(directory.data(), (std::streamsize)directory.size());

  if (!out.good())
    return fail(err, "3MF: Schreiben fehlgeschlagen");
  return true;
}

bool read(std::istream& in, Model& model, std::string* err)
{
  if (err)
    err->clear();
  model = Model();

  const std::string d((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (d.size() < 22)
    return fail(err, "3MF: kein lesbares ZIP");

  // The end record is the last thing in the file unless an archive comment follows it.
  size_t end = d.size() - 22;
  const size_t stop = end > 0xFFFFu ? end - 0xFFFFu : 0;
  while (get32(d, end) != ZIP_END)
  {
    if (end == stop)
      return fail(err, "3MF: kein lesbares ZIP");
    end--;
  }
  const size_t count = get16(d, end + 10);
  const size_t directory = get32(d, end + 16);
  if (directory > end)
    return fail(err, "3MF: Inhaltsverzeichnis kaputt");

  bool found = false;
  size_t modelAt = 0, modelSize = 0;
  size_t at = directory;
  for (size_t k = 0; k < count; k++)
  {
    if (at + 46 > end || get32(d, at) != ZIP_CENTRAL)
      return fail(err, "3MF: Inhaltsverzeichnis kaputt");
    const uint32_t flags = get16(d, at + 8);
    const uint32_t method = get16(d, at + 10);
    const uint32_t crc = get32(d, at + 16);
    const size_t packed = get32(d, at + 20);
    const size_t size = get32(d, at + 24);
    const size_t nameLength = get16(d, at + 28);
    const size_t extraLength = get16(d, at + 30);
    const size_t commentLength = get16(d, at + 32);
    const size_t local = get32(d, at + 42);
    if (at + 46 + nameLength + extraLength + commentLength > end)
      return fail(err, "3MF: Inhaltsverzeichnis kaputt");
    const std::string path = d.substr(at + 46, nameLength);
    at += 46 + nameLength + extraLength + commentLength;

    const std::string who = "3MF: Eintrag \"" + path + "\" ";
    if (method != 0 || packed != size || (flags & 1u))
      return fail(err, who + "ist gepackt, das liest diese Kontrolle nicht");
    if (local > directory || directory - local < 30 || get32(d, local) != ZIP_LOCAL)
      return fail(err, who + "ist kaputt");
    const size_t data = local + 30 + get16(d, local + 26) + get16(d, local + 28);
    if (data > directory || size > directory - data)
      return fail(err, who + "ist abgeschnitten");
    if (crc32(0, d.data() + data, size) != crc)
      return fail(err, who + "hat eine falsche CRC");
    if (path == MODEL_PATH)
    {
      found = true;
      modelAt = data;
      modelSize = size;
    }
  }
  if (!found)
    return fail(err, "3MF: 3D/3dmodel.model fehlt");

  if (!parseModel(d.data() + modelAt, d.data() + modelAt + modelSize, model, err))
  {
    model = Model();
    return false;
  }
  return true;
}

} // namespace ThreeMF
