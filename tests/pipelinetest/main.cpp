// Tests for the print export of 2.0, compiled straight from the engine's plugin sources
// (engine/Source/plugins/exporters/stl: PrintRecipe, PartsReport, PrintPipeline and the mesh
// units they drive). Plain C++ and glm; Qt Core only as the judge of the JSON the exporter
// writes by hand. No game data, no window, no engine: STLExporter.cpp only walks the model and
// hands over the triangles this test builds itself.
//
// What is proven here:
//  - the parameters: every key of the fixed table read, checked and refused with a sentence,
//    a round trip through toParameters(), the print page's own strings accepted;
//  - the export of 1.x: flatten() gives back the order the parts were collected in, and the
//    path without new keys writes the same bytes as a copy of the 1.x statements;
//  - the 2.0 path on a synthetic character: one scale for a whole set, the pieces where they
//    were modelled relative to each other, walls only where a piece is open, cuts that fit the
//    build volume and keep the volume, names unique, the files and the parts report, the dry
//    run, the refusals, and a file that does not read back as written;
//  - the parts report: valid JSON whatever the names hold and whatever the locale.
//
//   pipelinetest [folder]   -- with a folder, the files of one set export are also written
//                              there for a look in a slicer
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <locale>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QString>

#include "MeshOps.h"
#include "PartsReport.h"
#include "PrintCut.h"
#include "PrintMesh.h"
#include "PrintPipeline.h"
#include "PrintRecipe.h"
#include "ThreeMF.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                \
      failures++;                                                                \
    }                                                                            \
  } while (0)

bool nearly(double a, double b, double eps) { return std::fabs(a - b) <= eps; }

bool contains(const std::string& text, const std::string& part)
{
  return text.find(part) != std::string::npos;
}

// --- geometry ------------------------------------------------------------------------------------

typedef PrintMesh::Triangles Tris;

void quad(Tris& t, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d)
{
  // a b c d counter-clockwise seen from outside: the normal points at the viewer.
  const glm::mat4 one(1.0f);
  PrintMesh::appendTriangle(t, one, a, b, c);
  PrintMesh::appendTriangle(t, one, a, c, d);
}

// A closed box with outward faces. `withTop`/`withBottom` false leave that face out: an open
// piece like a helmet shell or a pauldron, a surface without thickness.
Tris box(glm::vec3 lo, glm::vec3 hi, bool withTop = true, bool withBottom = true)
{
  const glm::vec3 p000(lo.x, lo.y, lo.z), p100(hi.x, lo.y, lo.z), p010(lo.x, hi.y, lo.z),
    p110(hi.x, hi.y, lo.z), p001(lo.x, lo.y, hi.z), p101(hi.x, lo.y, hi.z),
    p011(lo.x, hi.y, hi.z), p111(hi.x, hi.y, hi.z);
  Tris t;
  if (withBottom)
    quad(t, p000, p010, p110, p100);
  if (withTop)
    quad(t, p001, p101, p111, p011);
  quad(t, p000, p100, p101, p001);
  quad(t, p010, p011, p111, p110);
  quad(t, p000, p001, p011, p010);
  quad(t, p100, p110, p111, p101);
  return t;
}

// A flat sheet in the plane x = const, n x n quads: a cloak.
Tris sheet(float x, float y0, float y1, float z0, float z1, int n)
{
  Tris t;
  for (int i = 0; i < n; i++)
    for (int j = 0; j < n; j++)
    {
      const float ya = y0 + (y1 - y0) * (float)i / (float)n, yb = y0 + (y1 - y0) * (float)(i + 1) / (float)n;
      const float za = z0 + (z1 - z0) * (float)j / (float)n, zb = z0 + (z1 - z0) * (float)(j + 1) / (float)n;
      quad(t, glm::vec3(x, ya, za), glm::vec3(x, ya, zb), glm::vec3(x, yb, zb), glm::vec3(x, yb, za));
    }
  return t;
}

// Appends tris to the part as STLExporter::collect does, recording the stretch.
void add(PrintPipeline::Input& in, size_t part, const Tris& tris)
{
  Tris& to = in.parts[part].tris;
  to.insert(to.end(), tris.begin(), tris.end());
  PrintPipeline::appended(in, part, tris.size());
}

const int SLOT_HEAD = 0, SLOT_SHOULDER = 1, SLOT_HAND_RIGHT = 9;

// A synthetic character in model units, 2.0 tall with the helmet, its body 1.8. `collected`
// receives every triangle in the order 1.x collected them: the character's geosets by index
// (body, the merged helmet, more body, the cloak), then the attachments.
PrintPipeline::Input character(Tris* collected = nullptr)
{
  PrintPipeline::Input in;
  in.modelName = "humanmale_hd";
  in.character = true;
  in.bodyShown = true;
  in.raceId = 1;
  in.sex = 0;
  in.bodyHeightUnits = 1.8;
  in.effectPasses = 2;

  // As STLExporter does: the merged piece's part exists before the walk.
  const size_t helm = PrintPipeline::partFor(in, PrintPipeline::Merged, SLOT_HEAD,
                                             PartsReport::Middle, 16955, "");
  const Tris torso = box(glm::vec3(-0.2f, -0.15f, 0.0f), glm::vec3(0.2f, 0.15f, 1.2f));
  const Tris head = box(glm::vec3(-0.12f, -0.12f, 1.2f), glm::vec3(0.12f, 0.12f, 1.8f));
  const Tris helmet = box(glm::vec3(-0.15f, -0.15f, 1.7f), glm::vec3(0.15f, 0.15f, 2.0f));
  const Tris cloak = sheet(-0.25f, -0.2f, 0.2f, 0.4f, 1.5f, 2);
  // Pauldrons: cups open at the bottom, no thickness of their own.
  const Tris left = box(glm::vec3(-0.1f, 0.15f, 1.45f), glm::vec3(0.1f, 0.35f, 1.6f), true, false);
  const Tris right = box(glm::vec3(-0.1f, -0.35f, 1.45f), glm::vec3(0.1f, -0.15f, 1.6f), true, false);
  const Tris sword = box(glm::vec3(0.2f, -0.45f, 0.2f), glm::vec3(0.26f, -0.4f, 1.3f));

  const size_t body = PrintPipeline::partFor(in, PrintPipeline::Body, -1, PartsReport::Middle, 0, "");
  add(in, body, torso);
  add(in, helm, helmet);
  add(in, PrintPipeline::partFor(in, PrintPipeline::Body, -1, PartsReport::Middle, 0, ""), head);
  add(in, PrintPipeline::partFor(in, PrintPipeline::BodySheet, -1, PartsReport::Middle, 0, "Cloak"),
      cloak);
  add(in, PrintPipeline::partFor(in, PrintPipeline::Attached, SLOT_SHOULDER, PartsReport::Left,
                                 90001, ""), left);
  add(in, PrintPipeline::partFor(in, PrintPipeline::Attached, SLOT_SHOULDER, PartsReport::Right,
                                 90001, ""), right);
  add(in, PrintPipeline::partFor(in, PrintPipeline::Attached, SLOT_HAND_RIGHT, PartsReport::Right,
                                 0, ""), sword);
  if (collected)
  {
    collected->clear();
    const Tris* order[] = { &torso, &helmet, &head, &cloak, &left, &right, &sword };
    for (const Tris* t : order)
      collected->insert(collected->end(), t->begin(), t->end());
  }
  return in;
}

PrintPipeline::Input lone(const Tris& tris, const std::string& name)
{
  PrintPipeline::Input in;
  in.modelName = name;
  in.character = false;
  const size_t part = PrintPipeline::partFor(in, PrintPipeline::Model, -1, PartsReport::Middle, 0, name);
  add(in, part, tris);
  return in;
}

// --- files in memory -----------------------------------------------------------------------------

class MemFiles : public PrintPipeline::Files
{
  public:
    std::map<std::string, std::string> data;
    std::vector<std::string> created;          // in the order they were created
    std::set<std::string> refused;             // create() fails for these
    // Changes a file's bytes when its stream is closed: a disk that does not keep what it got.
    std::function<void(const std::string& name, std::string& bytes)> damage;

    class Out : public std::ostream
    {
      public:
        Out(MemFiles& owner, const std::string& name) : std::ostream(nullptr), m_owner(owner), m_name(name)
        {
          rdbuf(&m_buf);
        }
        ~Out()
        {
          std::string bytes = m_buf.str();
          if (m_owner.damage)
            m_owner.damage(m_name, bytes);
          m_owner.data[m_name] = bytes;
        }
      private:
        std::stringbuf m_buf;
        MemFiles& m_owner;
        std::string m_name;
    };

    std::unique_ptr<std::ostream> create(const std::string& name) override
    {
      if (refused.count(name))
        return std::unique_ptr<std::ostream>();
      created.push_back(name);
      return std::unique_ptr<std::ostream>(new Out(*this, name));
    }

    std::unique_ptr<std::istream> open(const std::string& name) override
    {
      const std::map<std::string, std::string>::const_iterator it = data.find(name);
      if (it == data.end())
        return std::unique_ptr<std::istream>();
      return std::unique_ptr<std::istream>(new std::istringstream(it->second));
    }
};

PrintPipeline::Target target(const std::string& file)
{
  PrintPipeline::Target t;
  t.fileName = file;
  const size_t dot = file.rfind('.');
  t.base = dot == std::string::npos ? file : file.substr(0, dot);
  t.threeMf = dot != std::string::npos && file.substr(dot) == ".3mf";
  t.producer = "MViewer 2.0.0";
  return t;
}

PrintRecipe::Recipe recipeOf(const std::map<std::wstring, std::wstring>& p)
{
  PrintRecipe::Recipe r;
  std::string err;
  const bool ok = PrintRecipe::parse(p, r, &err);
  if (!ok)
    std::printf("  (parse refused: %s)\n", err.c_str());
  CHECK(ok);
  return r;
}

QJsonObject json(const std::string& text)
{
  QJsonParseError error;
  const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(text.data(), (int)text.size()), &error);
  if (error.error != QJsonParseError::NoError)
    std::printf("  (JSON: %s at %d)\n", error.errorString().toUtf8().constData(), error.offset);
  CHECK(error.error == QJsonParseError::NoError && doc.isObject());
  return doc.object();
}

std::string str(const QJsonValue& v) { return v.toString().toUtf8().constData(); }

glm::vec3 sizeOf(const QJsonObject& part)
{
  const QJsonObject h = part.value("huelleMm").toObject();
  const QJsonArray lo = h.value("min").toArray(), hi = h.value("max").toArray();
  return glm::vec3((float)(hi.at(0).toDouble() - lo.at(0).toDouble()),
                   (float)(hi.at(1).toDouble() - lo.at(1).toDouble()),
                   (float)(hi.at(2).toDouble() - lo.at(2).toDouble()));
}

double minOf(const QJsonObject& part, int axis)
{
  return part.value("huelleMm").toObject().value("min").toArray().at(axis).toDouble();
}

// A locale that writes "1.234,5": what a stream would use if a program set the global locale
// to a German one and the code forgot to ask for the classic one.
struct GermanPunct : std::numpunct<char>
{
  char do_decimal_point() const override { return ','; }
  char do_thousands_sep() const override { return '.'; }
  std::string do_grouping() const override { return "\3"; }
};

// =================================================================================================
// the recipe
// =================================================================================================

typedef std::map<std::wstring, std::wstring> Params;

void testRecipeDefaults()
{
  PrintRecipe::Recipe r;
  std::string err = "unchanged";
  CHECK(PrintRecipe::parse(Params(), r, &err));
  CHECK(err.empty());
  CHECK(r == PrintRecipe::Recipe());
  CHECK(r.fit == PrintRecipe::FitHeight && r.heightMm == 200.0 && r.parts == PrintRecipe::PartsOne);
  CHECK(r.wallMm == 0.0 && r.refine == 0 && !r.split && !r.dryRun);
  CHECK(r.bedMm[0] == 256.0 && r.bedMm[1] == 256.0 && r.bedMm[2] == 256.0 && r.marginMm == 5.0);
  CHECK(PrintRecipe::isLegacy(r));

  // The fixed key table, all thirteen and nothing else.
  const std::vector<std::wstring>& keys = PrintRecipe::keys();
  const wchar_t* const table[] = {
    L"fit.body_mm", L"fit.fine_pct", L"fit.mm_per_unit", L"fit.mode", L"out.dry_run",
    L"parts.mode", L"parts.slots", L"prep.bed_mm", L"prep.margin_mm", L"prep.refine",
    L"prep.split", L"prep.wall_mm", L"print.height_mm"
  };
  CHECK(keys.size() == 13);
  for (size_t k = 0; k < 13 && k < keys.size(); k++)
    CHECK(keys[k] == table[k]);
  const Params all = PrintRecipe::toParameters(r);
  CHECK(all.size() == 13);
  for (size_t k = 0; k < keys.size(); k++)
    CHECK(all.count(keys[k]) == 1);

  // Unknown keys belong to other exporters and are ignored.
  Params other;
  other[L"fbx.something"] = L"whatever";
  CHECK(PrintRecipe::parse(other, r, nullptr));
}

void testRecipeLegacyHeight()
{
  // What the export tab of 1.x sends: std::to_wstring(200.0).
  Params p;
  p[L"print.height_mm"] = L"200.000000";
  PrintRecipe::Recipe r = recipeOf(p);
  CHECK(r.heightMm == 200.0 && PrintRecipe::isLegacy(r));
  // The leading number counts, as with wcstod in 1.x.
  p[L"print.height_mm"] = L"150 mm";
  CHECK(recipeOf(p).heightMm == 150.0);
  p[L"print.height_mm"] = L" 87.5";
  CHECK(recipeOf(p).heightMm == 87.5);

  const wchar_t* const bad[] = { L"", L"abc", L"5", L"9.99", L"2000.5", L"-200", L"nan", L"inf" };
  for (const wchar_t* b : bad)
  {
    Params q;
    q[L"print.height_mm"] = b;
    PrintRecipe::Recipe untouched;
    untouched.heightMm = 123.0;
    std::string err;
    CHECK(!PrintRecipe::parse(q, untouched, &err));
    CHECK(untouched.heightMm == 123.0);
    CHECK(contains(err, "Druckh\xC3\xB6" "he") && contains(err, "zwischen 10 und 2000 mm"));
  }
}

void testRecipeRoundTrip()
{
  PrintRecipe::Recipe r;
  r.fit = PrintRecipe::FitBody;
  r.heightMm = 333.25;
  r.bodyMm = 1812.5;
  r.finePct = 104.5;
  r.mmPerUnit = 777.125;
  r.parts = PrintRecipe::PartsEach;
  r.slotNumbers.push_back(0);
  r.slotNumbers.push_back(1);
  r.slotNumbers.push_back(13);
  r.withBody = true;
  r.wallMm = 2.4;
  r.refine = 2;
  r.split = true;
  r.bedMm[0] = 250;
  r.bedMm[1] = 210;
  r.bedMm[2] = 210.5;
  r.marginMm = 0.1;
  r.dryRun = true;
  CHECK(!PrintRecipe::isLegacy(r));

  PrintRecipe::Recipe back;
  CHECK(PrintRecipe::parse(PrintRecipe::toParameters(r), back, nullptr));
  CHECK(back == r);

  // Numbers with a point whatever the global locale says.
  const std::locale before = std::locale::global(std::locale(std::locale::classic(), new GermanPunct));
  const Params p = PrintRecipe::toParameters(r);
  CHECK(p.at(L"prep.wall_mm") == L"2.4");
  CHECK(p.at(L"prep.bed_mm") == L"250x210x210.5");
  CHECK(p.at(L"parts.slots") == L"0,1,13,koerper");
  PrintRecipe::Recipe again;
  CHECK(PrintRecipe::parse(p, again, nullptr) && again == r);
  std::locale::global(before);

  // Each switch on its own leaves the path of 1.x.
  PrintRecipe::Recipe one;
  one.fit = PrintRecipe::FitFactor;
  CHECK(!PrintRecipe::isLegacy(one));
  one = PrintRecipe::Recipe();
  one.parts = PrintRecipe::PartsEach;
  CHECK(!PrintRecipe::isLegacy(one));
  one = PrintRecipe::Recipe();
  one.wallMm = 2.0;
  CHECK(!PrintRecipe::isLegacy(one));
  one = PrintRecipe::Recipe();
  one.refine = 1;
  CHECK(!PrintRecipe::isLegacy(one));
  one = PrintRecipe::Recipe();
  one.split = true;
  CHECK(!PrintRecipe::isLegacy(one));
  one = PrintRecipe::Recipe();
  one.dryRun = true;
  CHECK(!PrintRecipe::isLegacy(one));
  // The fine adjustment and the slot list mean nothing for a figure of a given height.
  one = PrintRecipe::Recipe();
  one.finePct = 110;
  one.slotNumbers.push_back(3);
  CHECK(PrintRecipe::isLegacy(one));
}

// The strings the print page sends (PrintPanel::parameters: QString::number(v, 'g', 10)).
void testRecipeFromPrintPage()
{
  Params p;
  p[L"fit.mode"] = L"koerper";
  p[L"print.height_mm"] = L"200";
  p[L"fit.body_mm"] = L"1750";
  p[L"fit.fine_pct"] = L"103";
  p[L"fit.mm_per_unit"] = L"914.4";
  p[L"parts.mode"] = L"teile";
  p[L"parts.slots"] = L"0,1,9";
  p[L"prep.wall_mm"] = L"2";
  p[L"prep.refine"] = L"1";
  p[L"prep.split"] = L"0";
  p[L"prep.bed_mm"] = L"256x256x256";
  p[L"prep.margin_mm"] = L"5";
  p[L"out.dry_run"] = L"1";
  const PrintRecipe::Recipe r = recipeOf(p);
  CHECK(r.fit == PrintRecipe::FitBody && r.bodyMm == 1750.0 && r.finePct == 103.0);
  CHECK(r.parts == PrintRecipe::PartsEach && r.slotNumbers.size() == 3 && r.slotNumbers[2] == 9);
  CHECK(!r.withBody);
  CHECK(r.wallMm == 2.0 && r.refine == 1 && !r.split && r.dryRun);

  // A figure without wall, smoothing or cut is the export of 1.x.
  p[L"fit.mode"] = L"hoehe";
  p[L"parts.mode"] = L"eins";
  p[L"parts.slots"] = L"";
  p[L"prep.wall_mm"] = L"0";
  p[L"prep.refine"] = L"0";
  p[L"out.dry_run"] = L"0";
  CHECK(PrintRecipe::isLegacy(recipeOf(p)));

  // A German hand writes a comma; slots in any order and twice are one sorted list.
  Params q;
  q[L"prep.wall_mm"] = L"2,5";
  q[L"parts.slots"] = L" 9; 1 ,1 K\u00F6rper";
  q[L"fit.mode"] = L"K\u00F6rper";
  const PrintRecipe::Recipe s = recipeOf(q);
  CHECK(s.wallMm == 2.5 && s.fit == PrintRecipe::FitBody && s.withBody);
  CHECK(s.slotNumbers.size() == 2 && s.slotNumbers[0] == 1 && s.slotNumbers[1] == 9);
}

void testRecipeRefusals()
{
  struct Case { const wchar_t* key; const wchar_t* value; const char* says; };
  const Case cases[] = {
    { L"fit.mode", L"groesse", "hoehe, koerper und faktor" },
    { L"fit.body_mm", L"175", "zwischen 300 und 3000 mm" },
    { L"fit.body_mm", L"1,75 m", "zwischen 300 und 3000 mm" },
    { L"fit.fine_pct", L"79.9", "zwischen 80 und 125 %" },
    { L"fit.fine_pct", L"126", "zwischen 80 und 125 %" },
    { L"fit.mm_per_unit", L"0", "mm je Modelleinheit" },
    { L"fit.mm_per_unit", L"0", "zwischen 1 und 10.000" },
    { L"parts.mode", L"alle", "eins und teile" },
    { L"parts.slots", L"14", "0 bis 13 oder koerper" },
    { L"parts.slots", L"-1", "0 bis 13 oder koerper" },
    { L"parts.slots", L"kopf", "0 bis 13 oder koerper" },
    { L"prep.wall_mm", L"0.3", "0 (aus)" },
    { L"prep.wall_mm", L"0.3", "zwischen 0,4 und 20 mm" },
    { L"prep.wall_mm", L"21", "0 (aus)" },
    { L"prep.wall_mm", L"2mm", "0 (aus)" },
    { L"prep.refine", L"3", "0, 1 oder 2" },
    { L"prep.refine", L"1.5", "0, 1 oder 2" },
    { L"prep.split", L"2", "weder 0 noch 1" },
    { L"prep.bed_mm", L"256x256", "256x256x256" },
    { L"prep.bed_mm", L"256x256x10", "256x256x256" },
    { L"prep.bed_mm", L"256x256x256x256", "256x256x256" },
    { L"prep.margin_mm", L"51", "zwischen 0 und 50 mm" },
    { L"out.dry_run", L"vielleicht", "weder 0 noch 1" },
  };
  for (const Case& c : cases)
  {
    Params p;
    p[c.key] = c.value;
    PrintRecipe::Recipe r;
    r.heightMm = 42.0;
    std::string err;
    const bool ok = PrintRecipe::parse(p, r, &err);
    CHECK(!ok);
    CHECK(r.heightMm == 42.0);          // untouched
    if (!contains(err, c.says))
      std::printf("  (for %ls=%ls: %s)\n", c.key, c.value, err.c_str());
    CHECK(contains(err, c.says));
  }

  // A margin that eats the bed only matters when the bed is cut to.
  Params p;
  p[L"prep.bed_mm"] = L"40x40x40";
  p[L"prep.margin_mm"] = L"16";
  PrintRecipe::Recipe r;
  CHECK(PrintRecipe::parse(p, r, nullptr));
  p[L"prep.split"] = L"1";
  std::string err;
  CHECK(!PrintRecipe::parse(p, r, &err) && contains(err, "zu klein zum Zerteilen"));
  // Numbers in a German sentence carry a decimal comma; the parameters keep the point.
  p[L"prep.bed_mm"] = L"40.5x40x40";
  p[L"prep.margin_mm"] = L"16.5";
  CHECK(!PrintRecipe::parse(p, r, &err) && contains(err, "mit 16,5 mm Rand")
        && contains(err, "(40,5 \xC3\x97" " 40 \xC3\x97" " 40 mm)") && !contains(err, "16.5"));

  // What was typed is quoted, cut where a dialog line ends.
  Params longValue;
  longValue[L"fit.mode"] = std::wstring(300, L'x');
  CHECK(!PrintRecipe::parse(longValue, r, &err) && err.size() < 200);
}

void testScale()
{
  PrintRecipe::Recipe r;
  double f = 0.0;
  std::string err;
  // hoehe: the height over the extent, the fine adjustment ignored.
  r.heightMm = 200;
  r.finePct = 110;
  CHECK(PrintRecipe::mmPerUnit(r, 2.0, 1.8, f, &err) && nearly(f, 100.0, 1e-12));
  CHECK(!PrintRecipe::mmPerUnit(r, 0.0, 1.8, f, &err) && contains(err, "keine Ausdehnung"));

  // koerper: body height over the body, then the fine adjustment.
  r.fit = PrintRecipe::FitBody;
  r.bodyMm = 1750;
  r.finePct = 110;
  CHECK(PrintRecipe::mmPerUnit(r, 99.0, 1.75, f, &err) && nearly(f, 1100.0, 1e-9));
  r.finePct = 100;
  CHECK(PrintRecipe::mmPerUnit(r, 99.0, 2.1, f, &err) && nearly(f, 1750.0 / 2.1, 1e-9));
  // No body to measure, or a measure that is no upright character, is refused.
  CHECK(!PrintRecipe::mmPerUnit(r, 2.0, 0.0, f, &err) && contains(err, "Charakter laden"));
  CHECK(!PrintRecipe::mmPerUnit(r, 2.0, 0.6, f, &err) && contains(err, "200 bis 2500"));  // 2917
  CHECK(!PrintRecipe::mmPerUnit(r, 2.0, 9.0, f, &err) && contains(err, "200 bis 2500"));  // 194
  CHECK(PrintRecipe::mmPerUnit(r, 2.0, 1750.0 / 2500.0, f, &err));                         // edge
  // Every wearer the panel offers (80..230 cm) fits every playable race: a gnome measures
  // 1.16 units, the largest tauren about 3.5. A gnome at 180 cm was refused before 2.0.0.
  r.bodyMm = 1800;
  CHECK(PrintRecipe::mmPerUnit(r, 2.0, 1.16, f, &err) && nearly(f, 1800.0 / 1.16, 1e-9));
  r.bodyMm = 2300;
  CHECK(PrintRecipe::mmPerUnit(r, 2.0, 1.16, f, &err));
  r.bodyMm = 800;
  CHECK(PrintRecipe::mmPerUnit(r, 2.0, 3.5, f, &err));
  r.bodyMm = 1750;
  // The refusal speaks German numbers: "0,6 Einheiten", a scale of 2917.
  CHECK(!PrintRecipe::mmPerUnit(r, 2.0, 0.6, f, &err) && contains(err, "von 0,6 Einheiten")
        && contains(err, "von 2917 mm je Einheit") && !contains(err, "0.6 "));
  // The range guards the body measurement; the fine adjustment comes after it and is used as
  // asked, even past 2500 (2490 at 125 %).
  r.finePct = 125;
  CHECK(PrintRecipe::mmPerUnit(r, 2.0, 1750.0 / 2490.0, f, &err) && nearly(f, 3112.5, 1e-9));
  r.finePct = 80;
  CHECK(PrintRecipe::mmPerUnit(r, 2.0, 1750.0 / 210.0, f, &err) && nearly(f, 168.0, 1e-9));
  CHECK(!PrintRecipe::mmPerUnit(r, 2.0, 1750.0 / 190.0, f, &err));  // before the fine step: 190
  r.finePct = 100;

  // faktor: as given, then the fine adjustment.
  r.fit = PrintRecipe::FitFactor;
  r.mmPerUnit = 914.4;
  r.finePct = 90;
  CHECK(PrintRecipe::mmPerUnit(r, 0.0, 0.0, f, &err) && nearly(f, 822.96, 1e-9));
}

// =================================================================================================
// the parts report
// =================================================================================================

void testReportJson()
{
  // Under a locale that would write "1.234,5", with names a JSON writer has to escape.
  const std::locale before = std::locale::global(std::locale(std::locale::classic(), new GermanPunct));

  PartsReport::Report r;
  r.mmProEinheit = 972.2222222222222;
  r.passung = "koerper";
  r.koerperMm = 1750;
  r.feinProzent = 103;
  r.modellName = std::string("He said \"hi\"\\ \n\t\x01\x7F end ") + "\xC3\xA4\xE2\x82\xAC\xF0\x9F\x98\x80"
                 + "\xFF" + "\xC3" + "x" + "\xC0\xAF" + "\xED\xA0\x80" + "\xF4\x90\x80\x80";
  r.charakter = true;
  r.rasseId = 1;
  r.geschlecht = 1;
  r.koerperhoeheEinheiten = 1.8;
  PartsReport::Entry e;
  e.datei = "Set_01_kopf.stl";
  e.objekt = PartsReport::partName(0, PartsReport::Middle, 16955);
  e.slot = 0;
  e.itemId = 16955;
  e.huelleMm.lo[0] = -1234.5;
  e.huelleMm.hi[2] = 0.1;
  e.huelleMm.hi[1] = 1e-7;
  e.dreiecke = 5000000000ull;
  e.geschlossen = true;
  e.wandMm = 2.4;
  e.verfeinert = 1;
  r.teile.push_back(e);
  PartsReport::Entry body;
  body.datei = "Set.3mf";
  body.objekt = "K\xC3\xB6rper";
  body.slotWord = "koerper";
  body.huelleMm.hi[0] = std::nan("");
  body.huelleMm.hi[1] = HUGE_VAL;
  body.schnittVon = "Figur";
  body.verschweisst = false;
  r.teile.push_back(body);
  r.hinweise.push_back("\xE2\x9A\xA0 Hinweis mit \"Zeichen\"");
  r.hinweise.push_back(std::string("NUL\0inside", 10));

  const std::string text = PartsReport::toJson(r);
  std::locale::global(before);

  CHECK(text.compare(0, 3, "\xEF\xBB\xBF") != 0);    // no byte order mark
  CHECK(!contains(text, "1.234,5") && !contains(text, ",5]"));
  const QJsonObject o = json(text);
  CHECK(str(o.value("format")) == "mviewer-teile" && o.value("version").toInt() == 1);
  CHECK(str(o.value("einheit")) == "mm");
  CHECK(str(o.value("achsen").toObject().value("oben")) == "+Z");
  CHECK(o.value("mmProEinheit").toDouble() == 972.2222222222222);   // exact round trip
  CHECK(o.value("probelauf").toBool(true) == false);
  const QJsonObject fit = o.value("passung").toObject();
  CHECK(str(fit.value("art")) == "koerper" && fit.value("koerperMm").toDouble() == 1750.0
        && fit.value("feinProzent").toDouble() == 103.0 && !fit.contains("hoeheMm"));
  const QJsonObject model = o.value("modell").toObject();
  const QString name = model.value("name").toString();
  CHECK(name.startsWith(QString::fromUtf8("He said \"hi\"\\ \n\t\x01\x7F end \xC3\xA4\xE2\x82\xAC\xF0\x9F\x98\x80")));
  // Five broken sequences, each byte that is no UTF-8 one U+FFFD (the lone 0xC3 before "x").
  // Every broken sequence became U+FFFD (the lone 0xC3 before "x" too); the valid emoji stays.
  CHECK(name.count(QChar(0xFFFD)) >= 5);
  CHECK(name.contains(QString::fromUtf8("\xEF\xBF\xBD" "x")));
  CHECK(model.value("charakter").toBool() && model.value("rasseId").toInt() == 1);
  CHECK(str(model.value("geschlecht")) == "w" && model.value("koerperhoeheEinheiten").toDouble() == 1.8);

  const QJsonArray parts = o.value("teile").toArray();
  CHECK(parts.size() == 2);
  const QJsonObject p0 = parts.at(0).toObject(), p1 = parts.at(1).toObject();
  CHECK(str(p0.value("objekt")) == "Kopf \xE2\x80\x93 Item 16955");
  CHECK(str(p0.value("slot")) == "kopf" && p0.value("slotNr").toInt() == 0);
  CHECK(str(p0.value("seite")) == "mitte" && p0.value("itemId").toInt() == 16955);
  CHECK(minOf(p0, 0) == -1234.5);
  CHECK(p0.value("huelleMm").toObject().value("max").toArray().at(1).toDouble() == 1e-7);
  CHECK(p0.value("dreiecke").toDouble() == 5e9);
  CHECK(p0.value("geschlossen").toBool() && p0.value("schnittVon").isNull());
  const QJsonObject prep = p0.value("aufbereitung").toObject();
  CHECK(prep.value("verschweisst").toBool() && prep.value("wandMm").toDouble() == 2.4
        && prep.value("verfeinert").toInt() == 1);
  CHECK(str(p1.value("slot")) == "koerper" && p1.value("slotNr").toInt() == -1);
  CHECK(str(p1.value("schnittVon")) == "Figur");
  CHECK(p1.value("huelleMm").toObject().value("max").toArray().at(0).toDouble(-1) == 0.0);  // NaN
  CHECK(p1.value("huelleMm").toObject().value("max").toArray().at(1).toDouble(-1) == 0.0);  // inf
  const QJsonArray hints = o.value("hinweise").toArray();
  CHECK(hints.size() == 2 && hints.at(1).toString().size() == 10);

  // The same report gives the same bytes under any locale.
  CHECK(PartsReport::toJson(r) == text);

  // An empty report is still a file a reader takes.
  const QJsonObject empty = json(PartsReport::toJson(PartsReport::Report()));
  CHECK(empty.value("teile").toArray().isEmpty() && empty.value("hinweise").toArray().isEmpty());
  CHECK(str(empty.value("passung").toObject().value("art")) == "");
}

void testNames()
{
  CHECK(PartsReport::slotWord(0) == "kopf");
  CHECK(PartsReport::slotWord(1) == "schulter");
  CHECK(PartsReport::slotWord(9) == "waffe");
  CHECK(PartsReport::slotWord(10) == "schildhand");
  CHECK(PartsReport::slotWord(13) == "koecher");
  CHECK(PartsReport::slotWord(14).empty() && PartsReport::slotWord(-1).empty());
  for (int s = 0; s < 14; s++)
  {
    // Part of a file name: lower-case ASCII letters only.
    const std::string w = PartsReport::slotWord(s);
    bool plain = !w.empty();
    for (char c : w)
      plain = plain && c >= 'a' && c <= 'z';
    CHECK(plain);
  }
  CHECK(PartsReport::slotLabel(2) == "F\xC3\xBC\xC3\x9F" "e");
  CHECK(PartsReport::partName(1, PartsReport::Left, 90001) == "Schulter links \xE2\x80\x93 Item 90001");
  CHECK(PartsReport::partName(1, PartsReport::Right, 0) == "Schulter rechts");
  // The hands say their side by their name.
  CHECK(PartsReport::partName(9, PartsReport::Right, 0) == "Waffe");
  CHECK(PartsReport::partName(10, PartsReport::Left, 7) == "Schildhand \xE2\x80\x93 Item 7");
  CHECK(PartsReport::partName(99, PartsReport::Middle, 0) == "Teil");
  CHECK(PartsReport::quote("a\"b\\c\nd\x1F") == "\"a\\\"b\\\\c\\nd\\u001f\"");
}

// =================================================================================================
// the export of 1.x
// =================================================================================================

// The statements of the 1.x exporter (STLExporter.cpp before 2.0) from the collected triangle
// list to the bytes of the file, copied unchanged: the reference the new path is held to.
bool exportOf1x(PrintMesh::Triangles tris, bool figure, double heightMm, std::string& bytes,
                int& axisOut, double& realOut)
{
  const int axis = figure ? 2 : PrintMesh::longestAxis(PrintMesh::bounds(tris));
  const double realSizeMm = PrintMesh::bounds(tris).size()[axis] * PrintMesh::MM_PER_MODEL_UNIT;
  if (PrintMesh::fitExtent(tris, axis, (float)heightMm) <= 0.0f)
    return false;
  const size_t degenerate = PrintMesh::dropDegenerate(tris, PrintMesh::MIN_TRIANGLE_AREA_MM2);
  if (degenerate > 0 && PrintMesh::fitExtent(tris, axis, (float)heightMm) <= 0.0f)
    return false;
  std::ostringstream out(std::ios::out | std::ios::binary);
  if (!PrintMesh::writeBinarySTL(out, tris, "MViewer 2.0.0 STL mm height=200"))
    return false;
  bytes = out.str();
  axisOut = axis;
  realOut = realSizeMm;
  return true;
}

bool exportOf2x(const PrintPipeline::Input& in, bool figure, double heightMm, std::string& bytes,
                PrintPipeline::LegacyFit& fit)
{
  PrintMesh::Triangles tris = PrintPipeline::flatten(in);
  if (PrintPipeline::legacyFit(tris, figure, heightMm, fit) != PrintPipeline::LegacyOk)
    return false;
  std::ostringstream out(std::ios::out | std::ios::binary);
  if (!PrintMesh::writeBinarySTL(out, tris, "MViewer 2.0.0 STL mm height=200"))
    return false;
  bytes = out.str();
  return true;
}

void testFlattenOrder()
{
  Tris collected;
  const PrintPipeline::Input in = character(&collected);
  // The body was collected in two stretches around the merged helmet.
  CHECK(in.parts.size() == 6);
  CHECK(in.order.size() == 7);
  const Tris flat = PrintPipeline::flatten(in);
  CHECK(flat.size() == collected.size());
  bool same = flat.size() == collected.size();
  for (size_t k = 0; same && k < flat.size(); k++)
    for (int v = 0; v < 3; v++)
      same = same && flat[k].v[v] == collected[k].v[v];
  CHECK(same);

  // partFor finds a part again by all its facts, and only by all of them.
  PrintPipeline::Input copy = in;
  CHECK(PrintPipeline::partFor(copy, PrintPipeline::Attached, SLOT_SHOULDER, PartsReport::Left, 90001, "") == 3);
  CHECK(PrintPipeline::partFor(copy, PrintPipeline::Attached, SLOT_SHOULDER, PartsReport::Left, 90002, "") == 6);
  CHECK(copy.parts.size() == 7);
  // A stretch that names no part is dropped; one of nothing changes nothing.
  PrintPipeline::appended(copy, 99, 5);
  PrintPipeline::appended(copy, 0, 0);
  CHECK(copy.order.size() == in.order.size());
}

void testLegacyBytes()
{
  Tris collected;
  PrintPipeline::Input in = character(&collected);
  // A sliver at the very top: dropped after scaling, so the 1.x code fits a second time.
  Tris sliver;
  PrintMesh::appendTriangle(sliver, glm::mat4(1.0f), glm::vec3(0, 0, 2.1f), glm::vec3(1e-9f, 0, 2.1f),
                            glm::vec3(0, 1e-9f, 2.1f));
  add(in, 0, sliver);   // to the helmet's part, after everything else: a stretch of its own
  collected.insert(collected.end(), sliver.begin(), sliver.end());

  for (int figure = 0; figure < 2; figure++)
  {
    std::string old, now;
    int axis = -1;
    double real = 0.0;
    PrintPipeline::LegacyFit fit;
    CHECK(exportOf1x(collected, figure == 1, 200.0, old, axis, real));
    CHECK(exportOf2x(in, figure == 1, 200.0, now, fit));
    CHECK(!old.empty() && old == now);
    CHECK(fit.axis == axis && fit.realSizeMm == real);
    CHECK(old.size() == 84 + 50 * collected.size() - 50);   // the sliver is gone
  }

  // A lone weapon lies along its long side.
  const PrintPipeline::Input sword = lone(box(glm::vec3(0, 0, 0), glm::vec3(1.2f, 0.1f, 0.05f)), "sword");
  std::string old, now;
  int axis = -1;
  double real = 0.0;
  PrintPipeline::LegacyFit fit;
  CHECK(exportOf1x(PrintPipeline::flatten(sword), false, 100.0, old, axis, real));
  CHECK(exportOf2x(sword, false, 100.0, now, fit));
  CHECK(old == now && fit.axis == 0 && axis == 0);
  CHECK(nearly(fit.extentUnits, 1.2, 1e-6));

  // Nothing to scale.
  Tris flat;
  PrintMesh::appendTriangle(flat, glm::mat4(1.0f), glm::vec3(0, 0, 0), glm::vec3(0, 0, 0), glm::vec3(0, 0, 0));
  CHECK(PrintPipeline::legacyFit(flat, true, 200.0, fit) == PrintPipeline::LegacyNoExtent);

  // The parts report beside the export of 1.x.
  PrintMesh::Triangles tris = PrintPipeline::flatten(in);
  CHECK(PrintPipeline::legacyFit(tris, true, 200.0, fit) == PrintPipeline::LegacyOk);
  const PrintMesh::Bounds b = PrintMesh::bounds(tris);
  PrintRecipe::Recipe r;
  std::vector<std::string> warned;
  warned.push_back("Ohne Dicke: Umhang \xE2\x80\x94 solche Fl\xC3\xA4" "chen druckt der Slicer nicht.");
  warned.push_back("3 Effektfl\xC3\xA4" "chen (Gl\xC3\xBC" "hen, Partikel-Ebenen) weggelassen.");
  const PartsReport::Report rep = PrintPipeline::legacyReport(in, r, target("Held.stl"), fit,
                                                              tris.size(), b, warned);
  CHECK(rep.teile.size() == 1 && rep.teile[0].datei == "Held.stl" && rep.teile[0].objekt == "Figur");
  CHECK(rep.teile[0].dreiecke == tris.size() && !rep.teile[0].verschweisst && !rep.teile[0].geschlossen);
  CHECK(nearly(rep.teile[0].huelleMm.hi[2] - rep.teile[0].huelleMm.lo[2], 200.0, 0.01));
  CHECK(nearly(rep.mmProEinheit, 200.0 / fit.extentUnits, 1e-9) && rep.passung == "hoehe");
  MemFiles files;
  std::string err;
  CHECK(PrintPipeline::writeReport(files, target("Held.stl"), rep, &err));
  CHECK(files.data.count("Held.teile.json") == 1);
  const QJsonObject o = json(files.data["Held.teile.json"]);
  CHECK(str(o.value("teile").toArray().at(0).toObject().value("slot")) == "figur");
  // The exporter's warnings reach the report in their order: the print page and the hand-over
  // read them only from there.
  const QJsonArray legacyHints = o.value("hinweise").toArray();
  CHECK(legacyHints.size() == 2);
  CHECK(legacyHints.size() == 2 && legacyHints.at(0).toString() == QString::fromUtf8(warned[0].c_str())
        && legacyHints.at(1).toString() == QString::fromUtf8(warned[1].c_str()));
  {
    MemFiles quiet;
    CHECK(PrintPipeline::writeReport(quiet, target("Held.stl"),
                                     PrintPipeline::legacyReport(in, r, target("Held.stl"), fit,
                                                                 tris.size(), b,
                                                                 std::vector<std::string>()),
                                     &err));
    CHECK(json(quiet.data["Held.teile.json"]).value("hinweise").toArray().isEmpty());
  }
  files.refused.insert("Held.teile.json");
  CHECK(!PrintPipeline::writeReport(files, target("Held.stl"), rep, &err));
  CHECK(contains(err, "Held.teile.json"));
}

// =================================================================================================
// the export of 2.0
// =================================================================================================

void testFigureInOne()
{
  // A figure at 200 mm, in one piece, with a wall: the 2.0 path, the target itself.
  const PrintPipeline::Input in = character();
  Params p;
  p[L"prep.wall_mm"] = L"2";
  const PrintRecipe::Recipe r = recipeOf(p);
  CHECK(!PrintRecipe::isLegacy(r));
  MemFiles files;
  PrintPipeline::Outcome out;
  CHECK(PrintPipeline::run(in, r, target("Held.stl"), files, out));
  CHECK(out.error.empty());
  CHECK(out.files.size() == 2 && out.files[0] == "Held.stl" && out.files[1] == "Held.teile.json");
  CHECK(files.created.size() == 2 && files.created.back() == "Held.teile.json");   // report last

  PrintMesh::STLInfo info;
  std::istringstream back(files.data["Held.stl"]);
  CHECK(PrintMesh::readBinarySTL(back, info, PrintMesh::CONTACT_SLAB_MM));
  CHECK(nearly(info.bounds.size().z, 200.0, 1e-3));               // the inward wall keeps it
  CHECK(nearly(info.bounds.min.z, 0.0, 1e-4));
  CHECK(nearly(info.bounds.min.x + info.bounds.max.x, 0.0, 1e-3));

  const QJsonObject o = json(files.data["Held.teile.json"]);
  CHECK(nearly(o.value("mmProEinheit").toDouble(), 100.0, 1e-4));
  CHECK(str(o.value("passung").toObject().value("art")) == "hoehe");
  CHECK(o.value("passung").toObject().value("hoeheMm").toDouble() == 200.0);
  const QJsonArray parts = o.value("teile").toArray();
  CHECK(parts.size() == 1);
  const QJsonObject fig = parts.at(0).toObject();
  CHECK(str(fig.value("datei")) == "Held.stl" && str(fig.value("objekt")) == "Figur");
  CHECK(str(fig.value("slot")) == "figur" && fig.value("slotNr").toInt() == -1);
  CHECK(fig.value("dreiecke").toDouble() == (double)info.triangles);
  CHECK(nearly(sizeOf(fig).z, 200.0, 1e-3));
  CHECK(fig.value("aufbereitung").toObject().value("wandMm").toDouble() == 2.0);
  CHECK(str(o.value("modell").toObject().value("name")) == "humanmale_hd");
  // The effect passes are reported, the lines say what was written.
  bool effects = false;
  for (const QJsonValue& h : o.value("hinweise").toArray())
    effects = effects || h.toString().startsWith("2 Effektfl");
  CHECK(effects);
  CHECK(!out.lines.empty() && contains(out.lines[0], "Figur"));
  bool written = false;
  for (const std::string& l : out.lines)
    written = written || contains(l, "Geschrieben: Held.stl und Held.teile.json");
  CHECK(written);
}

void testSetInPieces(const std::string& folder)
{
  // The owner's case: a set for a wearer of 175 cm, the helmet and both pauldrons.
  const PrintPipeline::Input in = character();
  Params p;
  p[L"fit.mode"] = L"koerper";
  p[L"fit.body_mm"] = L"1750";
  p[L"parts.mode"] = L"teile";
  p[L"parts.slots"] = L"0,1";
  p[L"prep.wall_mm"] = L"2";
  const PrintRecipe::Recipe r = recipeOf(p);
  const double f = 1750.0 / 1.8;

  MemFiles files;
  PrintPipeline::Outcome out;
  CHECK(PrintPipeline::run(in, r, target("Set.stl"), files, out));
  const std::vector<std::string> want = {
    "Set_01_kopf.stl", "Set_02_schulter.stl", "Set_03_schulter.stl", "Set.teile.json" };
  CHECK(out.files == want);
  CHECK(files.created == want);

  const QJsonObject o = json(files.data["Set.teile.json"]);
  CHECK(nearly(o.value("mmProEinheit").toDouble(), f, 1e-9));
  CHECK(str(o.value("passung").toObject().value("art")) == "koerper");
  const QJsonArray parts = o.value("teile").toArray();
  CHECK(parts.size() == 3);
  if (parts.size() != 3)
    return;
  const QJsonObject helm = parts.at(0).toObject(), left = parts.at(1).toObject(),
                    right = parts.at(2).toObject();
  CHECK(str(helm.value("objekt")) == "Kopf \xE2\x80\x93 Item 16955");
  CHECK(str(left.value("objekt")) == "Schulter links \xE2\x80\x93 Item 90001");
  CHECK(str(right.value("objekt")) == "Schulter rechts \xE2\x80\x93 Item 90001");
  CHECK(str(left.value("seite")) == "links" && str(right.value("seite")) == "rechts");
  CHECK(str(helm.value("slot")) == "kopf" && left.value("slotNr").toInt() == 1);
  CHECK(left.value("itemId").toInt() == 90001);

  // One scale: every piece at its modelled size times the one factor.
  CHECK(nearly(sizeOf(helm).x, 0.3 * f, 1e-3) && nearly(sizeOf(helm).z, 0.3 * f, 1e-3));
  CHECK(nearly(sizeOf(left).x, 0.2 * f, 1e-3) && nearly(sizeOf(left).z, 0.15 * f, 1e-3));
  // One shift: the set on the plate as a whole, the helmet still 0.25 units above the
  // pauldrons, the two pauldrons 0.5 apart.
  CHECK(nearly(minOf(left, 2), 0.0, 1e-3) && nearly(minOf(right, 2), 0.0, 1e-3));
  CHECK(nearly(minOf(helm, 2) - minOf(left, 2), 0.25 * f, 1e-3));
  CHECK(nearly(minOf(left, 1) - minOf(right, 1), 0.5 * f, 1e-3));

  // The open pauldrons got the wall and are closed bodies now; the helmet was one already.
  CHECK(left.value("geschlossen").toBool() && right.value("geschlossen").toBool());
  CHECK(left.value("aufbereitung").toObject().value("wandMm").toDouble() == 2.0);
  CHECK(helm.value("geschlossen").toBool());
  CHECK(helm.value("aufbereitung").toObject().value("wandMm").toDouble() == 0.0);
  CHECK(left.value("dreiecke").toDouble() > 10.0);

  // Each file holds its piece where the report says it is.
  for (int k = 0; k < 3; k++)
  {
    const QJsonObject part = parts.at(k).toObject();
    PrintMesh::STLInfo info;
    std::istringstream back(files.data[str(part.value("datei"))]);
    CHECK(PrintMesh::readBinarySTL(back, info, PrintMesh::CONTACT_SLAB_MM));
    CHECK(info.triangles == (uint32_t)part.value("dreiecke").toDouble());
    CHECK(nearly(info.bounds.min.z, minOf(part, 2), 1e-3));
    char header[81] = { 0 };
    std::memcpy(header, files.data[str(part.value("datei"))].data(), 80);
    CHECK(std::strncmp(header, "MViewer 2.0.0 STL mm 972.222 mm/unit", 36) == 0);
  }

  // The same set as one 3MF: the names inside are the names in the report.
  MemFiles three;
  PrintPipeline::Outcome out3;
  CHECK(PrintPipeline::run(in, r, target("Set.3mf"), three, out3));
  CHECK(out3.files.size() == 2 && out3.files[0] == "Set.3mf");
  ThreeMF::Model model;
  std::string err;
  std::istringstream back(three.data["Set.3mf"]);
  CHECK(ThreeMF::read(back, model, &err));
  CHECK(model.unit == "millimeter" && model.objects.size() == 3);
  const QJsonArray parts3 = json(three.data["Set.teile.json"]).value("teile").toArray();
  for (int k = 0; k < 3 && k < (int)model.objects.size() && k < parts3.size(); k++)
  {
    CHECK(model.objects[(size_t)k].name == str(parts3.at(k).toObject().value("objekt")));
    CHECK(str(parts3.at(k).toObject().value("datei")) == "Set.3mf");
  }

  if (!folder.empty())
  {
    for (const auto& kv : three.data)
    {
      std::ofstream file((folder + "/" + kv.first).c_str(), std::ios::binary);
      file.write(kv.second.data(), (std::streamsize)kv.second.size());
    }
    for (const auto& kv : files.data)
    {
      std::ofstream file((folder + "/" + kv.first).c_str(), std::ios::binary);
      file.write(kv.second.data(), (std::streamsize)kv.second.size());
    }
  }

  // Everything in pieces, the body by name: weapon and body as pieces of their own.
  p[L"parts.slots"] = L"";
  MemFiles every;
  PrintPipeline::Outcome all;
  CHECK(PrintPipeline::run(in, recipeOf(p), target("Set.3mf"), every, all));
  CHECK(json(every.data["Set.teile.json"]).value("teile").toArray().size() == 4);   // no body
  p[L"parts.slots"] = L"koerper";
  MemFiles withBody;
  CHECK(PrintPipeline::run(in, recipeOf(p), target("Set.3mf"), withBody, all));
  const QJsonArray onlyBody = json(withBody.data["Set.teile.json"]).value("teile").toArray();
  CHECK(onlyBody.size() == 1 && str(onlyBody.at(0).toObject().value("objekt")) == "K\xC3\xB6rper");
  CHECK(str(onlyBody.at(0).toObject().value("slot")) == "koerper");
}

// Both gloves in one merged mesh are two parts, left and right, each with its own size: as
// one part a pair spans the body, and an orc's gloves came out "44 x 154 x 46 cm". A merged
// piece that crosses the middle (a belt) stays one. The order is the same on every run:
// by slot, left before right, whatever order the parts were met in.
void testMergedPairs()
{
  PrintPipeline::Input in;
  in.modelName = "humanmale_hd";
  in.character = true;
  in.bodyShown = true;
  in.bodyHeightUnits = 1.8;
  const size_t hands = PrintPipeline::partFor(in, PrintPipeline::Merged, 8, PartsReport::Middle,
                                              4711, "");
  const size_t belt = PrintPipeline::partFor(in, PrintPipeline::Merged, 3, PartsReport::Middle,
                                             4712, "");
  add(in, PrintPipeline::partFor(in, PrintPipeline::Body, -1, PartsReport::Middle, 0, ""),
      box(glm::vec3(-0.2f, -0.15f, 0.0f), glm::vec3(0.2f, 0.15f, 1.8f)));
  add(in, hands, box(glm::vec3(-0.05f, -0.4f, 0.8f), glm::vec3(0.05f, -0.3f, 0.95f)));  // right
  add(in, hands, box(glm::vec3(-0.05f, 0.3f, 0.8f), glm::vec3(0.05f, 0.4f, 0.95f)));    // left
  add(in, belt, box(glm::vec3(-0.22f, -0.17f, 0.9f), glm::vec3(0.22f, 0.17f, 1.0f)));
  Params p;
  p[L"fit.mode"] = L"koerper";
  p[L"fit.body_mm"] = L"1800";
  p[L"parts.mode"] = L"teile";
  const double f = 1800.0 / 1.8;

  MemFiles files;
  PrintPipeline::Outcome out;
  CHECK(PrintPipeline::run(in, recipeOf(p), target("Paar.stl"), files, out));
  const std::vector<std::string> want = {
    "Paar_01_guertel.stl", "Paar_02_haende.stl", "Paar_03_haende.stl", "Paar.teile.json" };
  CHECK(out.files == want);
  const QJsonArray parts = json(files.data["Paar.teile.json"]).value("teile").toArray();
  CHECK(parts.size() == 3);
  if (parts.size() != 3)
    return;
  const QJsonObject beltPart = parts.at(0).toObject(), left = parts.at(1).toObject(),
                    right = parts.at(2).toObject();
  CHECK(str(beltPart.value("seite")) == "mitte");
  CHECK(nearly(sizeOf(beltPart).y, 0.34 * f, 1e-3));
  CHECK(str(left.value("objekt")) == "H\xC3\xA4nde links \xE2\x80\x93 Item 4711");
  CHECK(str(right.value("objekt")) == "H\xC3\xA4nde rechts \xE2\x80\x93 Item 4711");
  CHECK(str(left.value("seite")) == "links" && str(right.value("seite")) == "rechts");
  CHECK(left.value("slotNr").toInt() == 8 && right.value("itemId").toInt() == 4711);
  CHECK(nearly(sizeOf(left).y, 0.1 * f, 1e-3) && nearly(sizeOf(right).y, 0.1 * f, 1e-3));

  // The same input with its parts met in another order gives the same files.
  PrintPipeline::Input turned = in;
  std::reverse(turned.parts.begin(), turned.parts.end());
  turned.order.clear();
  MemFiles again;
  PrintPipeline::Outcome out2;
  CHECK(PrintPipeline::run(turned, recipeOf(p), target("Paar.stl"), again, out2));
  CHECK(out2.files == want);
  CHECK(again.data == files.data);

  // In one piece nothing is split: the figure is one part.
  p[L"parts.mode"] = L"eins";
  MemFiles one;
  CHECK(PrintPipeline::run(in, recipeOf(p), target("Paar.stl"), one, out));
  CHECK(json(one.data["Paar.teile.json"]).value("teile").toArray().size() == 1);
}

void testWithoutWall()
{
  // Pieces without a wall are said to be what they are.
  const PrintPipeline::Input in = character();
  Params p;
  p[L"parts.mode"] = L"teile";
  p[L"parts.slots"] = L"1";
  MemFiles files;
  PrintPipeline::Outcome out;
  CHECK(PrintPipeline::run(in, recipeOf(p), target("Set.stl"), files, out));
  const QJsonObject o = json(files.data["Set.teile.json"]);
  const QJsonArray parts = o.value("teile").toArray();
  CHECK(parts.size() == 2);
  CHECK(!parts.at(0).toObject().value("geschlossen").toBool(true));
  bool said = false;
  for (const QJsonValue& h : o.value("hinweise").toArray())
    said = said || h.toString().startsWith(QString::fromUtf8("Ohne Wandst\xC3\xA4rke: Schulter links"));
  CHECK(said);
  // Height mode in pieces: the scale of the whole figure at 200 mm.
  CHECK(nearly(o.value("mmProEinheit").toDouble(), 100.0, 1e-4));
}

void testSplit()
{
  // A closed block of 1 x 1 x 3 units at 600 mm: 200 x 200 x 600 mm on a 256 mm bed.
  const PrintPipeline::Input in = lone(box(glm::vec3(0, 0, 0), glm::vec3(1, 1, 3)), "Saeule");
  Params p;
  p[L"print.height_mm"] = L"600";
  p[L"prep.split"] = L"1";
  MemFiles files;
  PrintPipeline::Outcome out;
  CHECK(PrintPipeline::run(in, recipeOf(p), target("Saeule.stl"), files, out));
  const QJsonArray parts = json(files.data["Saeule.teile.json"]).value("teile").toArray();
  CHECK(parts.size() == 3);
  double volume = 0.0;
  for (int k = 0; k < parts.size(); k++)
  {
    const QJsonObject part = parts.at(k).toObject();
    CHECK(str(part.value("schnittVon")) == "Saeule");
    CHECK(str(part.value("datei")) == "Saeule_0" + std::to_string(k + 1) + "_modell.stl");
    CHECK(str(part.value("objekt")) == "Saeule (St\xC3\xBC" "ck " + std::to_string(k + 1) + " von 3)");
    CHECK(part.value("geschlossen").toBool());
    const glm::vec3 s = sizeOf(part);
    CHECK(PrintCut::fitsBed(s, glm::vec3(256.0f), 5.0f));
    // Every piece read back from its file, its volume summed.
    PrintMesh::Triangles tris;
    {
      const std::string& bytes = files.data[str(part.value("datei"))];
      uint32_t n = 0;
      std::memcpy(&n, bytes.data() + 80, 4);
      for (uint32_t t = 0; t < n; t++)
      {
        PrintMesh::Triangle tri;
        for (int v = 0; v < 3; v++)
        {
          float xyz[3];
          std::memcpy(xyz, bytes.data() + 84 + 50 * t + 12 + 12 * v, 12);
          tri.v[v] = glm::vec3(xyz[0], xyz[1], xyz[2]);
        }
        tris.push_back(tri);
      }
    }
    volume += MeshOps::volume(MeshOps::weld(tris, 1e-3f));
  }
  CHECK(nearly(volume, 200.0 * 200.0 * 600.0, 1.0));
  CHECK(!files.data.count("Saeule.stl"));   // a cut figure is in its pieces only

  // Without a wall, an open piece is not cut: a lid on a surface would be invented.
  PrintPipeline::Input cup = lone(box(glm::vec3(0, 0, 0), glm::vec3(1, 1, 3), false, true), "Becher");
  cup.parts[0].kind = PrintPipeline::ItemModel;
  MemFiles files2;
  PrintPipeline::Outcome out2;
  Params q = p;
  q[L"parts.mode"] = L"teile";
  CHECK(PrintPipeline::run(cup, recipeOf(q), target("Becher.stl"), files2, out2));
  const QJsonObject o2 = json(files2.data["Becher.teile.json"]);
  CHECK(o2.value("teile").toArray().size() == 1);
  bool said = false;
  for (const QJsonValue& h : o2.value("hinweise").toArray())
    said = said || h.toString().contains("nicht zerteilt");
  CHECK(said);
}

void testRefine()
{
  const PrintPipeline::Input in = lone(box(glm::vec3(0, 0, 0), glm::vec3(2, 1, 0.5f)), "Platte");
  Params p;
  p[L"print.height_mm"] = L"100";
  p[L"prep.refine"] = L"1";
  MemFiles files;
  PrintPipeline::Outcome out;
  CHECK(PrintPipeline::run(in, recipeOf(p), target("Platte.3mf"), files, out));
  const QJsonObject part = json(files.data["Platte.teile.json"]).value("teile").toArray().at(0).toObject();
  CHECK(part.value("dreiecke").toDouble() == 48.0);
  CHECK(part.value("aufbereitung").toObject().value("verfeinert").toInt() == 1);
  CHECK(nearly(sizeOf(part).x, 100.0, 1e-3));    // the long side kept its size
  CHECK(part.value("geschlossen").toBool());
}

void testLoneModels()
{
  // A helmet on its own gets a wall where it is open; a creature does not -- its body would
  // become a hollow skin of that wall.
  const Tris open = box(glm::vec3(0, 0, 0), glm::vec3(0.3f, 0.3f, 0.3f), false, true);
  Params p;
  p[L"prep.wall_mm"] = L"2";
  for (int item = 0; item < 2; item++)
  {
    PrintPipeline::Input in = lone(open, "helm");
    if (item)
      in.parts[0].kind = PrintPipeline::ItemModel;
    MemFiles files;
    PrintPipeline::Outcome out;
    CHECK(PrintPipeline::run(in, recipeOf(p), target("helm.stl"), files, out));
    const QJsonObject part = json(files.data["helm.teile.json"]).value("teile").toArray().at(0).toObject();
    CHECK(part.value("geschlossen").toBool() == (item == 1));
    CHECK(part.value("aufbereitung").toObject().value("wandMm").toDouble() == (item ? 2.0 : 0.0));
    CHECK(str(part.value("objekt")) == "helm" && str(part.value("slot")) == "modell");
    CHECK(nearly(sizeOf(part).x, 200.0, 1e-3));   // the long side, as in 1.x
  }
}

void testDryRun()
{
  const PrintPipeline::Input in = character();
  Params p;
  p[L"fit.mode"] = L"koerper";
  p[L"parts.mode"] = L"teile";
  p[L"prep.wall_mm"] = L"2";
  p[L"out.dry_run"] = L"1";
  MemFiles files;
  PrintPipeline::Outcome out;
  CHECK(PrintPipeline::run(in, recipeOf(p), target("Set.3mf"), files, out));
  CHECK(files.created.size() == 1 && files.created[0] == "Set.teile.json");
  CHECK(out.files.size() == 1);
  const QJsonObject o = json(files.data["Set.teile.json"]);
  CHECK(o.value("probelauf").toBool());
  CHECK(o.value("teile").toArray().size() == 4);
  bool probe = false;
  for (const std::string& l : out.lines)
    probe = probe || contains(l, "Probelauf");
  CHECK(probe);
}

void testRefusals()
{
  PrintPipeline::Outcome out;
  Params p;
  p[L"prep.wall_mm"] = L"2";

  // Nothing at all.
  {
    MemFiles files;
    CHECK(!PrintPipeline::run(PrintPipeline::Input(), recipeOf(p), target("a.stl"), files, out));
    CHECK(contains(out.error, "Nichts zu exportieren") && files.created.empty());
  }
  // Pieces asked for that the character does not wear as geometry.
  {
    Params q = p;
    q[L"parts.mode"] = L"teile";
    q[L"parts.slots"] = L"5,6";
    MemFiles files;
    CHECK(!PrintPipeline::run(character(), recipeOf(q), target("a.stl"), files, out));
    CHECK(contains(out.error, "Keines der gew\xC3\xA4" "hlten Teile") && files.created.empty());
  }
  // The body height of a model without a body, and of one that is no standing character.
  {
    Params q = p;
    q[L"fit.mode"] = L"koerper";
    MemFiles files;
    CHECK(!PrintPipeline::run(lone(box(glm::vec3(0), glm::vec3(1)), "Kiste"), recipeOf(q),
                              target("a.stl"), files, out));
    CHECK(contains(out.error, "Charakter laden") && files.created.empty());
    PrintPipeline::Input mount = character();
    mount.bodyHeightUnits = 0.5;       // 3500 mm per unit
    CHECK(!PrintPipeline::run(mount, recipeOf(q), target("a.stl"), files, out));
    CHECK(contains(out.error, "Nichts geschrieben") && files.created.empty());
  }
  // A file that cannot be created; no report then either.
  {
    MemFiles files;
    files.refused.insert("a.stl");
    CHECK(!PrintPipeline::run(character(), recipeOf(p), target("a.stl"), files, out));
    CHECK(contains(out.error, "a.stl") && !files.data.count("a.teile.json"));
  }
  // A report that cannot be written fails the export.
  {
    MemFiles files;
    files.refused.insert("a.teile.json");
    CHECK(!PrintPipeline::run(character(), recipeOf(p), target("a.stl"), files, out));
    CHECK(contains(out.error, "Teilebericht"));
  }
}

void testReadBack()
{
  // A disk that keeps the triangles but not the size: X of every vertex of every STL a tenth
  // short, as a unit mistake would make it. The file is valid and the wrong size; the
  // read-back is what catches it.
  Params p;
  p[L"parts.mode"] = L"teile";
  p[L"prep.wall_mm"] = L"2";
  MemFiles files;
  files.damage = [](const std::string& name, std::string& bytes) {
    if (name.size() < 4 || name.compare(name.size() - 4, 4, ".stl") != 0 || bytes.size() < 84)
      return;
    for (size_t t = 84; t + 50 <= bytes.size(); t += 50)
      for (size_t v = 0; v < 3; v++)
      {
        float x = 0.0f;
        std::memcpy(&x, &bytes[t + 12 + 12 * v], 4);
        x *= 0.9f;
        std::memcpy(&bytes[t + 12 + 12 * v], &x, 4);
      }
  };
  PrintPipeline::Outcome out;
  CHECK(!PrintPipeline::run(character(), recipeOf(p), target("Set.stl"), files, out));
  CHECK(contains(out.error, "Nicht drucken"));
  CHECK(!files.data.count("Set.teile.json"));

  // A 3MF cut short does not read back.
  MemFiles three;
  three.damage = [](const std::string& name, std::string& bytes) {
    if (name == "Set.3mf")
      bytes.resize(bytes.size() / 2);
  };
  CHECK(!PrintPipeline::run(character(), recipeOf(p), target("Set.3mf"), three, out));
  CHECK(contains(out.error, "nicht als 3MF lesbar"));

  // A truncated STL does not either.
  MemFiles cut;
  cut.damage = [](const std::string& name, std::string& bytes) {
    if (name == "Set_01_kopf.stl")
      bytes.resize(100);
  };
  CHECK(!PrintPipeline::run(character(), recipeOf(p), target("Set.stl"), cut, out));
  CHECK(contains(out.error, "Set_01_kopf.stl"));
}

void testGermanNumbers()
{
  CHECK(PrintPipeline::german(1234.5, 1) == "1.234,5");
  CHECK(PrintPipeline::german(-0.04, 1) == "0,0");
  CHECK(PrintPipeline::german(1234567.0, 0) == "1.234.567");
  CHECK(PrintPipeline::german(-12.5, 0) == "-13" || PrintPipeline::german(-12.5, 0) == "-12");
  CHECK(PrintPipeline::german(std::nan(""), 1) == "?");
  CHECK(PrintPipeline::reportName(target("Ein Set.v2.3mf")) == "Ein Set.v2.teile.json");
}

} // namespace

int main(int argc, char** argv)
{
  const std::string folder = argc > 1 ? argv[1] : "";

  testRecipeDefaults();
  testRecipeLegacyHeight();
  testRecipeRoundTrip();
  testRecipeFromPrintPage();
  testRecipeRefusals();
  testScale();
  testReportJson();
  testNames();
  testFlattenOrder();
  testLegacyBytes();
  testFigureInOne();
  testSetInPieces(folder);
  testWithoutWall();
  testSplit();
  testRefine();
  testLoneModels();
  testDryRun();
  testMergedPairs();
  testRefusals();
  testReadBack();
  testGermanNumbers();

  if (failures == 0)
    std::printf("pipelinetest: all checks passed\n");
  else
    std::printf("pipelinetest: %d check(s) FAILED\n", failures);
  return failures;
}
