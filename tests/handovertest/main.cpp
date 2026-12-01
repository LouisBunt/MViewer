// Tests for the hand-over to Formwerk (Handover.cpp): the names that become folders and
// files, the manifest another program reads, and the one place where MViewer starts a
// foreign program.
//
// Each of these goes wrong without anyone noticing in the application. A set called
// "..\CON" writes somewhere else or nowhere; a manifest that lists a file the export did not
// write makes Formwerk import the rest without a word; and an argument that reaches a shell
// runs whatever an item name happens to spell.
//
// QtCore only: no display, no game data, no Formwerk. The program that is started is this
// test itself, called with --child, so the argument check runs through the real process
// start of the platform it is built on -- on Windows through CreateProcess and its quoting.
//
//   handovertest
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <climits>
#include <cstdio>
#include <initializer_list>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStringList>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include "Handover.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
      failures++;                                                          \
    }                                                                      \
  } while (0)

QString u(const char* utf8)
{
  return QString::fromUtf8(utf8);
}

void writeFile(const QString& path, const QByteArray& bytes)
{
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  f.open(QIODevice::WriteOnly | QIODevice::Truncate);
  f.write(bytes);
}

QByteArray readFile(const QString& path)
{
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly))
    return QByteArray();
  return f.readAll();
}

// The rule a name has to obey, written a second time and differently from the function
// under test: only letters, digits, space, '-', '_' and '.', nothing at the ends that Windows
// drops or a command line misreads, no device name.
bool harmless(const QString& name)
{
  if (name.isEmpty() || name.size() > 60)
    return false;
  for (const QChar c : name) {
    const ushort ch = c.unicode();
    if (!(c.isLetterOrNumber() || ch == ' ' || ch == '-' || ch == '_' || ch == '.'))
      return false;
  }
  const QChar first = name.at(0), last = name.at(name.size() - 1);
  if (first == QLatin1Char('.') || first == QLatin1Char(' ') || first == QLatin1Char('-'))
    return false;
  if (last == QLatin1Char('.') || last == QLatin1Char(' '))
    return false;
  // Windows takes the name up to the first dot and ignores spaces in front of that dot.
  static const QRegularExpression device(
    QString::fromUtf8("^(CON|PRN|AUX|NUL|(COM|LPT)[0-9\xC2\xB9\xC2\xB2\xC2\xB3]) *(\\..*)?$"),
    QRegularExpression::CaseInsensitiveOption);
  return !device.match(name).hasMatch();
}

// --- names ------------------------------------------------------------------------------------
void testSanitise()
{
  // What a set is really called stays readable.
  CHECK(handover::sanitise(u("Tyrannenhelm des Zorns")) == u("Tyrannenhelm des Zorns"));
  CHECK(handover::sanitise(u("Überwurf (Heroisch)")) == u("Überwurf Heroisch"));
  CHECK(handover::sanitise(u("Schulter links – Item 12345")) == u("Schulter links - Item 12345"));
  CHECK(handover::sanitise(u("Dal'Rends Heiligtum")) == u("DalRends Heiligtum"));
  CHECK(handover::sanitise(u("T2.5 Set")) == u("T2.5 Set"));
  // u + combining diaeresis is the same name as the composed letter.
  CHECK(handover::sanitise(u("U\xCC\x88" "ber")) == u("Über"));
  // A mark with nothing to merge into disappears; it does not split the word.
  CHECK(handover::sanitise(u("q\xCC\x88" "x")) == u("qx"));

  // The plan's case: a way out of the folder that ends in a Windows device.
  CHECK(handover::sanitise(u("..\\CON")) == u("_CON"));
  CHECK(handover::sanitise(u("../../etc/passwd")) == u("etc_passwd"));
  CHECK(handover::sanitise(u("C:\\Windows\\system32")) == u("C_Windows_system32"));
  CHECK(handover::sanitise(u("a/b")) == u("a_b"));

  // Device names, in any case and with any extension -- Windows reads the part before the
  // first dot.
  CHECK(handover::sanitise(u("CON")) == u("_CON"));
  CHECK(handover::sanitise(u("con")) == u("_con"));
  CHECK(handover::sanitise(u("nul.tar.gz")) == u("_nul.tar.gz"));
  CHECK(handover::sanitise(u("COM1")) == u("_COM1"));
  CHECK(handover::sanitise(u("LPT9.3mf")) == u("_LPT9.3mf"));
  CHECK(handover::sanitise(u("Aux")) == u("_Aux"));
  CHECK(handover::sanitise(u("COM\xC2\xB9")) == u("_COM\xC2\xB9"));   // superscript one
  // Spaces between the name and the dot do not count for Windows: "CON .txt" is the console.
  CHECK(handover::sanitise(u("CON .txt")) == u("_CON .txt"));
  CHECK(handover::sanitise(u("COM1 .3mf")) == u("_COM1 .3mf"));
  CHECK(handover::sanitise(u("nul  .x")) == u("_nul .x"));
  CHECK(handover::sanitise(u("lpt\xC2\xB2 \t.x")) == u("_lpt\xC2\xB2 .x"));
  // ... and names that only look like one are left alone.
  CHECK(handover::sanitise(u("CONAN")) == u("CONAN"));
  CHECK(handover::sanitise(u("COM10")) == u("COM10"));
  CHECK(handover::sanitise(u("CON und NUL.txt")) == u("CON und NUL.txt"));
  // The rule this test checks every result against knows these cases too.
  CHECK(!harmless(u("CON .txt")) && !harmless(u("com7")) && !harmless(u("Lpt0  .a.b")));
  CHECK(harmless(u("_CON .txt")) && harmless(u("COM10")) && harmless(u("CON x.txt")));

  // Windows silently drops trailing dots and spaces, which makes two names one file.
  CHECK(handover::sanitise(u("Helm. . ")) == u("Helm"));
  CHECK(handover::sanitise(u("  .versteckt")) == u("versteckt"));
  // A leading dash would be an option to whatever command line the name ends up on.
  CHECK(handover::sanitise(u("--einheit zoll")) == u("einheit zoll"));

  // Nothing to keep is still a name.
  CHECK(handover::sanitise(QString()) == u("Unbenannt"));
  CHECK(handover::sanitise(u("...")) == u("Unbenannt"));
  CHECK(handover::sanitise(u("///\\\\")) == u("Unbenannt"));
  CHECK(handover::sanitise(u("\"'`")) == u("Unbenannt"));

  CHECK(handover::sanitise(QString(300, QLatin1Char('a'))).size() == 60);

  // Two halves of a Korean syllable with something dropped between them: the result is the
  // composed syllable at once, not on the second pass.
  const QString halves = QString(QChar(0x1100)) + QLatin1Char('\'') + QString(QChar(0x1161));
  CHECK(handover::sanitise(halves) == QString(QChar(0xAC00)));

  // Whatever comes in: the result obeys the rule, and sanitising it again changes nothing.
  QStringList hostile;
  hostile << u("a&b|c;d$(e)`f`\"g\"'h'<i>j%k^l!m*n?o") << u("x\ny\tz\r") << u("$(touch pwned)")
          << u("; rm -rf ~") << u("%PATH%") << u("a\\b/c:d") << u("CON.") << u("NUL ")
          << u(".. .. ..") << u("-rf") << u("name with    many   spaces")
          << u("ends with underscore_") << u("_CON") << u("__CON__") << u("PRN.txt.")
          << u("\xE2\x80\xAE" "fdp.exe")                     // right-to-left override
          << u("\xF0\x9F\x98\x80 Helm \xF0\x9F\x98\x80")      // emoji, outside the BMP
          << u("\xE6\x88\x98\xE5\xA3\xAB")                    // CJK letters stay
          << (QString(57, QLatin1Char('x')) + u("...CON"))
          << (u("CON.") + QString(80, QLatin1Char('y')))
          << (QString(59, QLatin1Char('z')) + u("/")  + QString(10, QLatin1Char('w')))
          << QString(QChar(0)) + u("nul") + QString(QChar(0))
          << u("CON .txt") << u("aux  ") + QString(QChar(0)) + u(".a") << u("x/COM3 ..3mf")
          << halves << (u("a") + QString(QChar(0x1100)) + u("\"") + QString(QChar(0x1161))
                        + u("`") + QString(QChar(0x11A8)) + u("z"));
  for (const QString& h : hostile) {
    const QString once = handover::sanitise(h);
    CHECK(harmless(once));
    CHECK(handover::sanitise(once) == once);
    if (!harmless(once) || handover::sanitise(once) != once)
      std::printf("     input: %s -> %s\n", h.toUtf8().constData(), once.toUtf8().constData());
  }
  CHECK(handover::sanitise(u("\xE6\x88\x98\xE5\xA3\xAB")) == u("\xE6\x88\x98\xE5\xA3\xAB"));
}

void testFolderFor(const QString& root)
{
  const QString base = root + "/basis";
  const QDateTime when(QDate(2026, 11, 30), QTime(12, 0, 5), Qt::UTC);

  // Stamp, then the sanitised title, directly inside the base -- also for a title that
  // tries to climb out of it.
  const QString first = handover::folderFor(base, u("..\\CON"), when);
  CHECK(first == base + "/20261130-120005-_CON");
  CHECK(QFileInfo(first).absolutePath() == base);
  CHECK(harmless(QFileInfo(first).fileName()));
  // It only names the folder.
  CHECK(!QFileInfo::exists(first));
  CHECK(!QFileInfo::exists(base));

  // The same instant in another zone is the same folder: the stamp is UTC.
  const QDateTime berlin = when.toOffsetFromUtc(3600);
  CHECK(berlin.time() == QTime(13, 0, 5));
  CHECK(handover::folderFor(base, u("..\\CON"), berlin) == first);

  // A second hand-over in the same second does not write into the first.
  QDir().mkpath(first);
  const QString second = handover::folderFor(base, u("..\\CON"), when);
  CHECK(second == first + "-2");
  QDir().mkpath(second);
  CHECK(handover::folderFor(base, u("..\\CON"), when) == first + "-3");

  CHECK(handover::folderFor(base, u("Zorn"), when) == base + "/20261130-120005-Zorn");
  CHECK(handover::folderFor(base, QString(), when) == base + "/20261130-120005-Unbenannt");

  // No base: the documents folder, never the working directory.
  const QString fallback = handover::folderFor(QString(), u("Zorn"), when);
  CHECK(fallback.startsWith(handover::defaultBase() + "/"));
  CHECK(QDir::isAbsolutePath(handover::defaultBase()));
  CHECK(handover::defaultBase().endsWith(QLatin1String("/MViewer/Formwerk-Uebergabe")));
}

// The folder stamp on a machine whose locale does not write 0-9: the name is the same there.
// QLocale::system() cannot be changed inside a running program, so this test starts itself
// with another locale in the environment. Qt reads those variables on Unix only; on Windows
// the child runs in the user's locale and the check is the plain one from above again.
void testFolderStampLocale(const QString& root)
{
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  for (const char* name : { "LC_ALL", "LC_TIME", "LC_NUMERIC", "LANG" })
    env.insert(QString::fromLatin1(name), QStringLiteral("fa_IR.UTF-8"));
  QProcess process;
  process.setProcessEnvironment(env);
  process.start(QCoreApplication::applicationFilePath(),
                QStringList() << "--child" << "stamp" << root);
  CHECK(process.waitForFinished(20000));
  CHECK(process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0);
  const QString named = QString::fromUtf8(process.readAllStandardError());
  CHECK(named == root + "/20261130-120005-Zorn");
  if (named != root + "/20261130-120005-Zorn")
    std::printf("     folder under fa_IR: %s\n", named.toUtf8().constData());
}

// --- manifest ---------------------------------------------------------------------------------

QJsonArray vec(double x, double y, double z)
{
  return QJsonArray{ x, y, z };
}

// A parts report as the exporter writes it (PLAN, P12): two parts in one 3MF, one cut piece
// as its own STL. Synthetic -- no item of the game is called this.
QJsonObject partsReport()
{
  QJsonObject box;
  box["min"] = vec(-105.5, -90.0, 0.0);
  box["max"] = vec(105.5, 90.0, 160.25);
  QJsonObject prep;
  prep["verschweisst"] = true;
  prep["wandMm"] = 2.0;
  prep["verfeinert"] = 1;

  QJsonObject left;
  left["datei"] = "Probeset.3mf";
  left["objekt"] = u("Schulter links – Item 90001");
  left["slot"] = "schulter";
  left["seite"] = "links";
  left["itemId"] = 90001;
  left["huelleMm"] = box;
  left["dreiecke"] = 48210;
  left["geschlossen"] = true;
  left["schnittVon"] = QJsonValue();          // null: not a cut piece
  left["aufbereitung"] = prep;
  left["zusatzDesExporters"] = u("bleibt erhalten");   // a field this unit does not know

  QJsonObject right = left;
  right["objekt"] = u("Schulter rechts – Item 90001");
  right["seite"] = "rechts";

  QJsonObject helm;
  helm["datei"] = "Probeset_03_kopf.stl";
  helm["objekt"] = u("Kopf – Item 90002 (1/2)");
  helm["slot"] = "kopf";
  helm["seite"] = "mitte";
  helm["itemId"] = 90002;
  helm["huelleMm"] = box;
  helm["dreiecke"] = 1200;
  helm["geschlossen"] = false;
  helm["schnittVon"] = u("Kopf – Item 90002");
  helm["aufbereitung"] = prep;

  QJsonObject model;
  model["hoeheEinheiten"] = 29.36;

  QJsonObject report;
  report["format"] = "mviewer-teile";
  report["version"] = 1;
  report["mmProEinheit"] = 61.3;
  report["modell"] = model;
  report["teile"] = QJsonArray{ left, right, helm };
  report["hinweise"] = QJsonArray{ u("Kopf: offene Kante, nicht verschlossen.") };
  return report;
}

handover::Context context()
{
  handover::Context c;
  c.appVersion = "2.0.0";
  c.gameBuild = "12.0.1.65432";
  c.setName = u("Prüfstück „Zorn“");
  c.race = "Mensch";
  c.gender = "w";
  c.setId = 4711;
  c.bodyMm = 1800.0;
  return c;
}

QString manifestPath(const QString& dir)
{
  return QDir(dir).filePath(QString::fromLatin1(handover::kManifestFile));
}

void fillFolder(const QString& dir)
{
  writeFile(dir + "/Probeset.3mf", QByteArray(1234, 'x'));
  writeFile(dir + "/Probeset_03_kopf.stl", QByteArray(84, 'y'));
}

void testManifestRoundTrip(const QString& root)
{
  const QString dir = root + "/rund";
  CHECK(QString::fromLatin1(handover::kManifestFile) == "uebergabe.json");
  CHECK(handover::prepareFolder(dir, nullptr));
  fillFolder(dir);

  const QDateTime before = QDateTime::currentDateTimeUtc().addSecs(-2);
  QString err = "unberuehrt";
  CHECK(handover::writeManifest(dir, partsReport(), context(), &err));
  CHECK(err == "unberuehrt");
  const QDateTime after = QDateTime::currentDateTimeUtc().addSecs(2);

  // The folder holds the two parts and the manifest -- no temporary file left behind.
  const QStringList names = QDir(dir).entryList(QDir::Files | QDir::Hidden, QDir::Name);
  CHECK(names == (QStringList() << "Probeset.3mf" << "Probeset_03_kopf.stl" << "uebergabe.json"));

  const QByteArray bytes = readFile(manifestPath(dir));
  CHECK(!bytes.startsWith("\xEF\xBB\xBF"));                // no byte-order mark
  CHECK(bytes.contains(u("Prüfstück „Zorn“").toUtf8()));   // UTF-8, not escaped away
  QJsonParseError parse;
  const QJsonObject m = QJsonDocument::fromJson(bytes, &parse).object();
  CHECK(parse.error == QJsonParseError::NoError);

  // What a reader checks first.
  CHECK(m["format"].toString() == "mviewer-uebergabe");
  CHECK(m["version"].isDouble() && m["version"].toInt() == 1);
  const QString created = m["erzeugt"].toString();
  CHECK(created.endsWith(QLatin1Char('Z')));
  const QDateTime stamp = QDateTime::fromString(created, Qt::ISODate);
  CHECK(stamp.isValid() && stamp >= before && stamp <= after);

  CHECK(m["quelle"].toObject()["programm"].toString() == "MViewer");
  CHECK(m["quelle"].toObject()["version"].toString() == "2.0.0");
  CHECK(m["quelle"].toObject()["spielversion"].toString() == "12.0.1.65432");
  CHECK(m["einheit"].toString() == "mm");
  CHECK(m["achsen"].toObject()["oben"].toString() == "+Z");
  CHECK(m["achsen"].toObject()["vorne"].toString() == "+X");

  CHECK(m["massstab"].toObject()["faktor"].toDouble() == 61.3);
  CHECK(m["massstab"].toObject()["bezug"].toString() == "koerpergroesse");
  CHECK(m["massstab"].toObject()["koerpergroesseMm"].toDouble() == 1800.0);
  CHECK(m["traeger"].toObject()["rasse"].toString() == "Mensch");
  CHECK(m["traeger"].toObject()["geschlecht"].toString() == "w");
  CHECK(m["set"].toObject()["id"].toInt() == 4711);
  CHECK(m["set"].toObject()["name"].toString() == u("Prüfstück „Zorn“"));
  CHECK(m["modell"].toObject()["hoeheEinheiten"].toDouble() == 29.36);

  // Every file once, with the size it has on disk.
  const QJsonArray files = m["dateien"].toArray();
  CHECK(files.size() == 2);
  CHECK(files[0].toObject()["name"].toString() == "Probeset.3mf");
  CHECK(files[0].toObject()["bytes"].toDouble() == 1234.0);
  CHECK(files[1].toObject()["name"].toString() == "Probeset_03_kopf.stl");
  CHECK(files[1].toObject()["bytes"].toDouble() == 84.0);

  // The parts arrive as the exporter reported them, in its order, field by field.
  const QJsonArray sent = partsReport()["teile"].toArray();
  const QJsonArray parts = m["teile"].toArray();
  CHECK(parts.size() == 3);
  for (int i = 0; i < sent.size() && i < parts.size(); i++)
    CHECK(parts[i].toObject() == sent[i].toObject());
  const QJsonObject left = parts[0].toObject();
  CHECK(left["objekt"].toString() == u("Schulter links – Item 90001"));
  CHECK(left["itemId"].toInt() == 90001);
  CHECK(left["dreiecke"].toInt() == 48210);
  CHECK(left["geschlossen"].toBool());
  CHECK(left.contains("schnittVon") && left["schnittVon"].isNull());
  CHECK(left["huelleMm"].toObject()["min"].toArray() == vec(-105.5, -90.0, 0.0));
  CHECK(left["huelleMm"].toObject()["max"].toArray() == vec(105.5, 90.0, 160.25));
  CHECK(left["aufbereitung"].toObject()["wandMm"].toDouble() == 2.0);
  CHECK(left["zusatzDesExporters"].toString() == u("bleibt erhalten"));
  CHECK(parts[2].toObject()["schnittVon"].toString() == u("Kopf – Item 90002"));
  CHECK(!parts[2].toObject()["geschlossen"].toBool());

  // The exporter's hints, and none of this unit's own: names are unique, meshes are small.
  CHECK(m["hinweise"].toArray() == QJsonArray{ u("Kopf: offene Kante, nicht verschlossen.") });
}

void testManifestContext(const QString& root)
{
  const QString dir = root + "/kontext";
  handover::prepareFolder(dir, nullptr);
  fillFolder(dir);

  // No set, no wearer: a figure. The manifest leaves out what it does not know instead of
  // inventing an id 0 or a body height.
  handover::Context bare;
  bare.appVersion = "2.0.0";
  CHECK(handover::writeManifest(dir, partsReport(), bare, nullptr));
  QJsonObject m = QJsonDocument::fromJson(readFile(manifestPath(dir))).object();
  CHECK(!m.contains("set"));
  CHECK(!m.contains("traeger"));
  CHECK(m["massstab"].toObject()["bezug"].toString() == "frei");
  CHECK(!m["massstab"].toObject().contains("koerpergroesseMm"));
  CHECK(m["massstab"].toObject()["faktor"].toDouble() == 61.3);

  // No scale in the report: none in the manifest, rather than a factor of 0.
  QJsonObject report = partsReport();
  report.remove("mmProEinheit");
  CHECK(handover::writeManifest(dir, report, bare, nullptr));
  m = QJsonDocument::fromJson(readFile(manifestPath(dir))).object();
  CHECK(m.contains("massstab") && !m["massstab"].toObject().contains("faktor"));
  report["mmProEinheit"] = -1.0;
  CHECK(!handover::buildManifest(report, bare, QMap<QString, qint64>(),
                                 QDateTime::currentDateTimeUtc())["massstab"]
           .toObject().contains("faktor"));

  // A report that states its axes is believed.
  report = partsReport();
  QJsonObject axes;
  axes["oben"] = "+Z";
  axes["vorne"] = "-Y";
  report["achsen"] = axes;
  CHECK(handover::writeManifest(dir, report, bare, nullptr));
  m = QJsonDocument::fromJson(readFile(manifestPath(dir))).object();
  CHECK(m["achsen"].toObject()["vorne"].toString() == "-Y");

  // The pure half gives the same object for the same input: the time is an argument.
  const QDateTime when(QDate(2026, 11, 30), QTime(12, 0, 0), Qt::UTC);
  QMap<QString, qint64> sizes;
  sizes.insert("Probeset.3mf", 1234);
  sizes.insert("Probeset_03_kopf.stl", 84);
  const QJsonObject a = handover::buildManifest(partsReport(), context(), sizes, when);
  const QJsonObject b = handover::buildManifest(partsReport(), context(), sizes,
                                                when.toOffsetFromUtc(7200));
  CHECK(a == b);
  CHECK(a["erzeugt"].toString() == "2026-11-30T12:00:00Z");
}

void testManifestHints(const QString& root)
{
  const QString dir = root + "/hinweise";
  handover::prepareFolder(dir, nullptr);
  fillFolder(dir);

  // Two parts of one file with the same name: Formwerk would drop ALL names of that file.
  QJsonObject report = partsReport();
  QJsonArray parts = report["teile"].toArray();
  QJsonObject twin = parts[1].toObject();
  twin["objekt"] = parts[0].toObject()["objekt"];
  parts[1] = twin;
  // A mesh beyond what Formwerk takes for one object.
  QJsonObject huge = parts[2].toObject();
  huge["dreiecke"] = 5000001;
  parts[2] = huge;
  report["teile"] = parts;

  CHECK(handover::writeManifest(dir, report, context(), nullptr));
  const QJsonArray hints =
    QJsonDocument::fromJson(readFile(manifestPath(dir))).object()["hinweise"].toArray();
  CHECK(hints.size() == 3);
  CHECK(hints[0].toString() == u("Kopf: offene Kante, nicht verschlossen."));
  int naming = 0, size = 0;
  for (const QJsonValue& h : hints) {
    if (h.toString().contains("Probeset.3mf") && h.toString().contains("eindeutig"))
      naming++;
    if (h.toString().contains(u("Kopf – Item 90002")) && h.toString().contains("5 Millionen"))
      size++;
  }
  CHECK(naming == 1);
  CHECK(size == 1);

  // Exactly at the limit is fine.
  huge["dreiecke"] = 5000000;
  parts[2] = huge;
  parts[1] = partsReport()["teile"].toArray()[1];
  report["teile"] = parts;
  CHECK(handover::writeManifest(dir, report, context(), nullptr));
  CHECK(QJsonDocument::fromJson(readFile(manifestPath(dir))).object()["hinweise"].toArray().size()
        == 1);

  // A part without a name in a file of several: Formwerk drops the names of that file then,
  // exactly as for a double one.
  QJsonObject nameless = parts[1].toObject();
  nameless["objekt"] = "  ";
  parts[1] = nameless;
  report["teile"] = parts;
  report["hinweise"] = QJsonArray();
  QMap<QString, qint64> sizes;
  sizes.insert("Probeset.3mf", 1234);
  sizes.insert("Probeset_03_kopf.stl", 84);
  const QDateTime when(QDate(2026, 11, 30), QTime(12, 0, 0), Qt::UTC);
  QJsonArray own = handover::buildManifest(report, context(), sizes, when)["hinweise"].toArray();
  CHECK(own.size() == 1);
  CHECK(own[0].toString().contains("Probeset.3mf") && own[0].toString().contains("eindeutig"));
  // The same lack of a name in a file with ONE part costs nothing: Formwerk names a single
  // part after its file.
  QJsonObject alone = parts[2].toObject();
  alone["objekt"] = "";
  report["teile"] = QJsonArray{ alone };
  CHECK(handover::buildManifest(report, context(), sizes, when)["hinweise"].toArray().isEmpty());

  // Formwerk compares names only up to their 180th character. Two names that differ after
  // that are the same name there, and the file's parts are numbered instead; 179 characters
  // in common are still two names.
  for (int common : { 180, 181, 250 }) {
    QJsonArray twins = partsReport()["teile"].toArray();
    QJsonObject a = twins[0].toObject();
    QJsonObject b = twins[1].toObject();
    a["objekt"] = QString(common, QLatin1Char('n')) + "A";
    b["objekt"] = QString(common, QLatin1Char('n')) + "B";
    twins[0] = a;
    twins[1] = b;
    report = partsReport();
    report["teile"] = twins;
    report["hinweise"] = QJsonArray();
    own = handover::buildManifest(report, context(), sizes, when)["hinweise"].toArray();
    CHECK(own.size() == 1);
    CHECK(own.size() == 1 && own[0].toString().contains("eindeutig"));
  }
  {
    QJsonArray twins = partsReport()["teile"].toArray();
    QJsonObject a = twins[0].toObject();
    QJsonObject b = twins[1].toObject();
    a["objekt"] = QString(179, QLatin1Char('n')) + "A";
    b["objekt"] = QString(179, QLatin1Char('n')) + "B";
    twins[0] = a;
    twins[1] = b;
    report = partsReport();
    report["teile"] = twins;
    report["hinweise"] = QJsonArray();
    CHECK(handover::buildManifest(report, context(), sizes, when)["hinweise"].toArray().isEmpty());
  }

  // Six parts of 5,000,000 triangles each: every one is within Formwerk's limit for a part,
  // the file with 30,000,000 is beyond its limit of 25,000,000 for a file. Five are not.
  QJsonArray many;
  for (int i = 0; i < 6; i++) {
    QJsonObject p = partsReport()["teile"].toArray()[0].toObject();
    p["objekt"] = QString("Teil %1").arg(i + 1);
    p["dreiecke"] = 5000000;
    many.append(p);
  }
  report["teile"] = many;
  own = handover::buildManifest(report, context(), sizes, when)["hinweise"].toArray();
  CHECK(own.size() == 1);
  CHECK(own[0].toString().contains("Probeset.3mf") && own[0].toString().contains("25 Millionen"));
  many.removeLast();
  report["teile"] = many;
  CHECK(handover::buildManifest(report, context(), sizes, when)["hinweise"].toArray().isEmpty());

  // Hints are sentences. Whatever else the report's list holds does not reach the manifest.
  QJsonObject inner;
  inner["text"] = "kein Satz";
  report = partsReport();
  report["hinweise"] = QJsonArray{ 1, u("bleibt"), QJsonValue(), true, inner, QJsonArray{ "x" } };
  CHECK(handover::buildManifest(report, context(), sizes, when)["hinweise"].toArray()
        == QJsonArray{ u("bleibt") });
  report["hinweise"] = u("keine Liste");
  CHECK(handover::buildManifest(report, context(), sizes, when)["hinweise"].toArray().isEmpty());
}

// Refused, a reason given, and no manifest in the folder afterwards -- not even the one that
// was there before.
void refused(const QString& dir, const QJsonObject& report, int line)
{
  writeFile(manifestPath(dir), "{\"format\":\"mviewer-uebergabe\",\"alt\":true}");
  QString err;
  const bool ok = handover::writeManifest(dir, report, context(), &err);
  if (ok || err.isEmpty() || QFileInfo::exists(manifestPath(dir))) {
    std::printf("FAIL %s:%d: refused(): written=%d reason=%d manifest left=%d\n", __FILE__, line,
                ok ? 1 : 0, err.isEmpty() ? 0 : 1, QFileInfo::exists(manifestPath(dir)) ? 1 : 0);
    failures++;
  }
  // A caller that does not want the reason must not crash it.
  handover::writeManifest(dir, report, context(), nullptr);
}

QJsonObject withPart(int index, const char* key, const QJsonValue& value)
{
  QJsonObject report = partsReport();
  QJsonArray parts = report["teile"].toArray();
  QJsonObject p = parts[index].toObject();
  if (value.isUndefined())
    p.remove(key);
  else
    p[key] = value;
  parts[index] = p;
  report["teile"] = parts;
  return report;
}

void testManifestRefusals(const QString& root)
{
  const QString dir = root + "/abgelehnt";
  handover::prepareFolder(dir, nullptr);
  fillFolder(dir);

  // The control: this folder and the plain report are accepted.
  CHECK(handover::writeManifest(dir, partsReport(), context(), nullptr));

  // Not the exporter's report.
  refused(dir, QJsonObject(), __LINE__);
  QJsonObject report = partsReport();
  report["format"] = "mviewer-uebergabe";
  refused(dir, report, __LINE__);
  report = partsReport();
  report["version"] = 2;
  refused(dir, report, __LINE__);
  report = partsReport();
  report["teile"] = QJsonArray();
  refused(dir, report, __LINE__);
  report.remove("teile");
  refused(dir, report, __LINE__);
  report["teile"] = QJsonArray{ 1, 2 };
  refused(dir, report, __LINE__);

  // A part without a file, or with a name that is none.
  refused(dir, withPart(1, "datei", QJsonValue(QJsonValue::Undefined)), __LINE__);
  refused(dir, withPart(1, "datei", ""), __LINE__);
  refused(dir, withPart(1, "datei", ".."), __LINE__);
  refused(dir, withPart(1, "datei", "sub/"), __LINE__);
  refused(dir, withPart(1, "datei", 7), __LINE__);
  refused(dir, withPart(1, "datei", "uebergabe.json"), __LINE__);
  // Names no reader of the manifest may accept, although such a file can lie in the folder:
  // hidden by a leading dot, or with a colon (a drive, a stream inside a file, Qt's resources).
  writeFile(dir + "/.versteckt.3mf", "zzzz");
  refused(dir, withPart(1, "datei", ".versteckt.3mf"), __LINE__);
  QFile::remove(dir + "/.versteckt.3mf");
  refused(dir, withPart(1, "datei", "C:Probeset.3mf"), __LINE__);
  refused(dir, withPart(1, "datei", "Probeset.3mf:strom"), __LINE__);
  refused(dir, withPart(1, "datei", ":Probeset.3mf"), __LINE__);
  {
    QString why;
    CHECK(!handover::writeManifest(dir, withPart(1, "datei", "C:Probeset.3mf"), context(), &why));
    CHECK(why.contains("C:Probeset.3mf") && !why.contains("fehlt"));
  }

  // A file the export did not write. This is the check that keeps a half hand-over from
  // looking like a whole one.
  refused(dir, withPart(2, "datei", "fehlt.stl"), __LINE__);
  QFile::remove(dir + "/Probeset_03_kopf.stl");
  refused(dir, partsReport(), __LINE__);
  writeFile(dir + "/Probeset_03_kopf.stl", QByteArray());          // there, but empty
  refused(dir, partsReport(), __LINE__);
  QFile::remove(dir + "/Probeset_03_kopf.stl");
  QDir().mkpath(dir + "/Probeset_03_kopf.stl");                    // a folder of that name
  refused(dir, partsReport(), __LINE__);
  QDir().rmdir(dir + "/Probeset_03_kopf.stl");
  fillFolder(dir);

  // A file that exists, but outside the folder: the manifest never points out of it.
  writeFile(root + "/draussen.stl", "zzzz");
  refused(dir, withPart(2, "datei", "../draussen.stl"), __LINE__);
  refused(dir, withPart(2, "datei", QDir::toNativeSeparators(root + "/draussen.stl")), __LINE__);
  refused(dir, withPart(2, "datei", "..\\draussen.stl"), __LINE__);
#ifndef Q_OS_WIN
  // Nor through a link inside it (on Windows creating one needs a privilege).
  QFile::link(root + "/draussen.stl", dir + "/verknuepft.stl");
  refused(dir, withPart(2, "datei", "verknuepft.stl"), __LINE__);
  QFile::remove(dir + "/verknuepft.stl");
#endif

  // A full path to a file that IS in the folder is accepted, and written as the bare name.
  CHECK(handover::writeManifest(dir, withPart(2, "datei", dir + "/Probeset_03_kopf.stl"),
                                context(), nullptr));
  QJsonObject m = QJsonDocument::fromJson(readFile(manifestPath(dir))).object();
  CHECK(m["teile"].toArray()[2].toObject()["datei"].toString() == "Probeset_03_kopf.stl");
  CHECK(handover::writeManifest(dir, withPart(2, "datei", "C:\\irgendwo\\Probeset_03_kopf.stl"),
                                context(), nullptr));
  m = QJsonDocument::fromJson(readFile(manifestPath(dir))).object();
  CHECK(m["teile"].toArray()[2].toObject()["datei"].toString() == "Probeset_03_kopf.stl");
  for (const QJsonValue& p : m["teile"].toArray()) {
    const QString name = p.toObject()["datei"].toString();
    CHECK(!name.contains('/') && !name.contains('\\'));
  }

  // No folder at all.
  QString err;
  CHECK(!handover::writeManifest(root + "/gibt-es-nicht", partsReport(), context(), &err));
  CHECK(!err.isEmpty());
  CHECK(!QFileInfo::exists(root + "/gibt-es-nicht"));
  CHECK(!handover::writeManifest(QString(), partsReport(), context(), &err));

  // No folder named means nothing is touched. An empty name is the working directory to the
  // file system, and an uebergabe.json lying there is somebody else's.
  const QString elsewhere = root + "/woanders";
  const QByteArray foreign = "{\"fremd\":true}";
  writeFile(manifestPath(elsewhere), foreign);
  const QString workingDir = QDir::currentPath();
  CHECK(QDir::setCurrent(elsewhere));
  err.clear();
  CHECK(!handover::writeManifest(QString(), partsReport(), context(), &err));
  CHECK(!err.isEmpty());
  CHECK(!handover::writeManifest(QString(), QJsonObject(), context(), nullptr));
  CHECK(readFile(manifestPath(elsewhere)) == foreign);
  CHECK(QDir::setCurrent(workingDir));
  // The same for a "folder" that is a file.
  writeFile(manifestPath(root), foreign);
  CHECK(!handover::writeManifest(root + "/draussen.stl", partsReport(), context(), &err));
  CHECK(readFile(root + "/draussen.stl") == "zzzz");
  CHECK(readFile(manifestPath(root)) == foreign);
  QFile::remove(manifestPath(root));

  // An old manifest that cannot be taken away (here: a folder of that name with something
  // in it; in the field a file another program holds open). The refusal names its own reason
  // AND says that the old one is still there -- "refused" otherwise promises a clean folder.
  const QString stuck = root + "/klemmt";
  CHECK(handover::prepareFolder(stuck, nullptr));
  fillFolder(stuck);
  writeFile(manifestPath(stuck) + "/halt", "x");
  err.clear();
  CHECK(!handover::writeManifest(stuck, QJsonObject(), context(), &err));
  CHECK(err.contains("Teilebericht"));
  CHECK(err.contains("nicht entfernen"));
  CHECK(err.contains(QDir::toNativeSeparators(manifestPath(stuck))));
  // With a good report the manifest cannot be written over it either, and both are said.
  err.clear();
  CHECK(!handover::writeManifest(stuck, partsReport(), context(), &err));
  CHECK(err.contains("nicht schreiben") && err.contains("nicht entfernen"));
  // Where the old one does go away, the reason stands alone.
  err.clear();
  writeFile(manifestPath(dir), "{}");
  CHECK(!handover::writeManifest(dir, QJsonObject(), context(), &err));
  CHECK(err.contains("Teilebericht") && !err.contains("nicht entfernen"));
}

#ifndef Q_OS_WIN
// The manifest is replaced as a whole, never rewritten in place: whoever opened the previous
// one keeps reading that one to its end. (Windows does not let an open file be replaced; the
// hand-over there removes the old manifest before the export, see prepareFolder.)
void testManifestReplacedWhole(const QString& root)
{
  const QString dir = root + "/ganz";
  handover::prepareFolder(dir, nullptr);
  fillFolder(dir);
  const QByteArray old = QByteArray("{\"alt\":\"") + QByteArray(6000, 'a') + QByteArray("\"}");
  writeFile(manifestPath(dir), old);
  QFile reader(manifestPath(dir));
  CHECK(reader.open(QIODevice::ReadOnly));
  const QByteArray firstHalf = reader.read(100);
  CHECK(handover::writeManifest(dir, partsReport(), context(), nullptr));
  CHECK(firstHalf + reader.readAll() == old);
  reader.close();
  CHECK(QJsonDocument::fromJson(readFile(manifestPath(dir))).object()["format"].toString()
        == "mviewer-uebergabe");
}
#endif

void testPrepareFolder(const QString& root)
{
  const QString dir = root + "/neu/tief";
  QString err = "unberuehrt";
  CHECK(handover::prepareFolder(dir, &err));
  CHECK(err == "unberuehrt");
  CHECK(QFileInfo(dir).isDir());

  // A second hand-over into the same folder: the old manifest goes before the export starts,
  // the user's other files stay.
  writeFile(manifestPath(dir), "{}");
  writeFile(dir + "/notiz.txt", "meins");
  CHECK(handover::prepareFolder(dir, &err));
  CHECK(!QFileInfo::exists(manifestPath(dir)));
  CHECK(readFile(dir + "/notiz.txt") == "meins");

  // A file where the folder should be.
  err.clear();
  CHECK(!handover::prepareFolder(dir + "/notiz.txt", &err));
  CHECK(!err.isEmpty());
  CHECK(readFile(dir + "/notiz.txt") == "meins");
  CHECK(!handover::prepareFolder(QString(), &err));
  CHECK(!handover::prepareFolder(QString(), nullptr));
}

// --- the foreign program ----------------------------------------------------------------------

void testCliArgs(const QString& root)
{
  // The worst path a user's folders can spell: spaces, and everything a shell acts on.
  const QString file = root + "/Tom & Jerry/a b $(touch pwned);'q' %PATH%.3mf";
  const QStringList args = handover::cliArgs(file);
  CHECK(args.size() == 6);
  if (args.size() != 6)
    return;
  CHECK(args[0] == "import");
  // The path is ONE argument and carries no quoting of its own.
  CHECK(args[1] == QDir::toNativeSeparators(file));
  CHECK(!args[1].startsWith('"') && !args[1].startsWith('\''));
  CHECK(args[2] == "--einheit" && args[3] == "mm");
  CHECK(args[4] == "--achse" && args[5] == "z");

  // Relative becomes absolute: Formwerk's tool would resolve it against its own folder, and
  // an absolute path cannot start with the dash of an option.
  const QStringList rel = handover::cliArgs("-x.3mf");
  CHECK(QDir::isAbsolutePath(rel[1]));
  CHECK(!rel[1].startsWith('-'));
  CHECK(QDir::fromNativeSeparators(rel[1]) == QDir::current().absoluteFilePath("-x.3mf"));
  CHECK(handover::cliArgs(root + "/a/../b.3mf")[1] == QDir::toNativeSeparators(root + "/b.3mf"));

  // A hand-over as the application makes it has no character in its own two components that
  // a shell or a batch file would read as syntax.
  const QDateTime when(QDate(2026, 11, 30), QTime(12, 0, 5), Qt::UTC);
  const QString title = u("a&b|c;d$(e)`f`\"g\"'h'<i>j%k^l!m*n?o");
  const QString folder = handover::folderFor(root, title, when);
  const QString own =
    handover::cliArgs(folder + "/" + handover::sanitise(title) + ".3mf")[1].mid(
      QDir::toNativeSeparators(root).size());
  for (const QChar c : QString::fromLatin1("\"'`$&|;<>()^%!*?~#{}[]=,\n\r\t"))
    CHECK(!own.contains(c));
}

// This program as the "foreign program": --child echo ... prints its arguments back.
handover::RunResult child(const QStringList& args, int timeoutMs = 20000)
{
  return handover::runCli(QCoreApplication::applicationFilePath(),
                          QStringList() << "--child" << args, timeoutMs);
}

void testRunCli(const QString& root)
{
  // Arguments arrive as they were given: one each, nothing split, nothing expanded, nothing
  // executed on the way.
  const QString marker = root + "/pwned";
  QStringList sent =
    handover::cliArgs(root + "/Tom & Jerry/a b $(touch " + marker + ");'q' %PATH%.3mf");
  sent << u("zwei  Leerzeichen") << "" << u("\"in Anführungszeichen\"") << u("endet auf \\")
       << u("a\"b\\\"c") << u("& echo x > ") + QDir::toNativeSeparators(marker)
       << u("; touch ") + marker << u("`touch ") + marker + u("`") << u("%COMSPEC%") << u("$HOME")
       << u("^caret^") << u("*") << u("Größe –");
  handover::RunResult r = child(QStringList() << "echo" << sent);
  CHECK(r.started);
  CHECK(r.exitCode == 0);
  const QJsonArray got = QJsonDocument::fromJson(r.stdErr.toUtf8()).array();
  CHECK(got.size() == sent.size());
  for (int i = 0; i < sent.size() && i < got.size(); i++) {
    CHECK(got[i].toString() == sent[i]);
    if (got[i].toString() != sent[i])
      std::printf("     argument %d: sent [%s] got [%s]\n", i, sent[i].toUtf8().constData(),
                  got[i].toString().toUtf8().constData());
  }
  CHECK(!QFileInfo::exists(marker));

  // Exit code and the program's own words come back.
  r = child(QStringList() << "exit" << "3" << u("keine_instanz: Formwerk läuft nicht"));
  CHECK(r.started);
  CHECK(r.exitCode == 3);
  CHECK(r.stdErr == u("keine_instanz: Formwerk läuft nicht"));
  CHECK(handover::describe(r).contains(u("läuft nicht und ließ sich nicht starten")));
  CHECK(handover::describe(r).endsWith(u("keine_instanz: Formwerk läuft nicht")));

  // Much output is cut to its end, where a tool states the error; control characters and
  // colour codes do not reach a status line.
  r = child(QStringList() << "noise");
  CHECK(r.started && r.exitCode == 1);
  CHECK(r.stdErr.size() <= 2000);
  CHECK(r.stdErr.endsWith(u("Fehler: zu groß")));
  CHECK(!r.stdErr.contains(QChar(0x1B)) && !r.stdErr.contains('\r') && !r.stdErr.contains('\t'));
  // The whole colour sequence is gone, not only its unprintable first character.
  CHECK(!r.stdErr.contains("[32m") && !r.stdErr.contains("[0m"));
  CHECK(r.stdErr.contains("Fortschritt 10 %"));

  // What cannot be run is not run, and says so.
  r = handover::runCli(root + "/gibt-es-nicht/formwerk-cli", handover::cliArgs("x.3mf"));
  CHECK(!r.started);
  CHECK(r.exitCode == handover::kNoExitCode);
  CHECK(!r.stdErr.isEmpty());
  CHECK(handover::describe(r) == r.stdErr);
  // What QSettings makes of cli=C:\tools\new\formwerk-cli.exe: tab, line break, form feed.
  // The message says how the path has to be written.
  r = handover::runCli(QString::fromLatin1("C:\tools\new\formwerk-cli.exe"), QStringList());
  CHECK(!r.started);
  CHECK(r.stdErr.contains(u("Schrägstrichen")));
  r = handover::runCli(QString(), QStringList());
  CHECK(!r.started && !r.stdErr.isEmpty());
  // A bare name is not looked up: on Windows the search would start in the program's folder.
  r = handover::runCli(QFileInfo(QCoreApplication::applicationFilePath()).fileName(),
                       QStringList() << "--child" << "exit" << "0");
  CHECK(!r.started);
  r = handover::runCli(root, QStringList());                 // a folder is no program
  CHECK(!r.started);
  writeFile(root + "/kein-programm.txt", "nur Text");
  r = handover::runCli(root + "/kein-programm.txt", QStringList());
#ifndef Q_OS_WIN
  CHECK(!r.started && !r.stdErr.isEmpty());
#endif

  // A batch file gets no argument cmd.exe would act on -- decided before anything starts,
  // so the rule is the same on every platform.
  const QString batch = root + "/wrapper.CMD";
  writeFile(batch, "@exit /b 0\r\n");
  for (const char* bad : { "a&b", "%PATH%", "x\"y", "a^b", "a|b", "<in", ">out", "a!b",
                           "a,b", "a;b", "a=b", "(x)", "zwei\nZeilen" }) {
    r = handover::runCli(batch, QStringList() << "import" << QString::fromLatin1(bad));
    CHECK(!r.started);
    CHECK(r.stdErr.contains("Stapeldatei"));
  }
  // An argument with a NUL would end early at the operating system's boundary.
  r = child(QStringList() << "exit" << "0" << (QString("a") + QChar(0) + "b"));
  CHECK(!r.started);

  // A program that ends with -1 or -2 (Windows passes such a code on as it is) has ended
  // with an error. It has not crashed and is not "still at work", which is what those two
  // numbers mean in a RunResult.
  CHECK(handover::reportedExitCode(-1) == 255);
  CHECK(handover::reportedExitCode(-2) == 255);
  CHECK(handover::reportedExitCode(INT_MIN) == 255);
  for (int code : { 0, 1, 2, 3, 4, 130, 255, 256, 65535, INT_MAX })
    CHECK(handover::reportedExitCode(code) == code);
  // Never a sentinel, success, or a code Formwerk's tool gives a meaning to.
  int misread = 0;
  for (int code = -300; code < 0; code++) {
    const int reported = handover::reportedExitCode(code);
    if (reported <= 4 || reported == 130)
      misread++;
  }
  CHECK(misread == 0);
  for (const char* code : { "-1", "-2" }) {
    r = child(QStringList() << "exit" << code << "schlug fehl");
    CHECK(r.started);
    CHECK(r.exitCode == 255 || r.exitCode == 254);          // 254: what POSIX makes of -2
    CHECK(handover::describe(r).contains(QString::number(r.exitCode)));
    CHECK(handover::describe(r).endsWith("schlug fehl"));
  }
}

void testRunCliTimeout(const QString& root)
{
  // The wait ends on time, and the program is left running: Formwerk aborts an import whose
  // client disconnects, so a killed tool would undo the import the user is watching.
  const QString done = root + "/fertig.txt";
  int ticks = 0;
  QTimer heartbeat;
  QObject::connect(&heartbeat, &QTimer::timeout, [&ticks]() { ticks++; });
  heartbeat.start(10);

  QElapsedTimer clock;
  clock.start();
  const handover::RunResult r =
    child(QStringList() << "sleep" << "2000" << done, 300);
  const qint64 waited = clock.elapsed();
  CHECK(r.started);
  CHECK(r.exitCode == handover::kStillRunning);
  CHECK(waited >= 250 && waited < 1800);
  // What the tool said before the time was up is there, although it has not ended.
  CHECK(r.stdErr == "arbeite");
  CHECK(!QFileInfo::exists(done));
  // The event loop turned during the wait -- a window would have kept painting.
  CHECK(ticks >= 5);
  CHECK(!handover::describe(r).isEmpty());

  // ... and the program finishes its work afterwards.
  clock.restart();
  while (!QFileInfo::exists(done) && clock.elapsed() < 10000)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  CHECK(QFileInfo::exists(done));
  // Let the finished process be tidied up before the temporary folder goes.
  clock.restart();
  while (clock.elapsed() < 300)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  // A program that ends before the limit is not waited for any longer than it takes.
  clock.restart();
  const handover::RunResult quick = child(QStringList() << "exit" << "0", 20000);
  CHECK(quick.started && quick.exitCode == 0);
  CHECK(clock.elapsed() < 5000);
}

// Points the temporary folder (and so runCli's log file) at a folder of the test's own while
// it lives, for this process and every child it starts.
class TempHere
{
public:
  explicit TempHere(const QString& folder)
  {
    QDir().mkpath(folder);
    for (int i = 0; i < 3; i++) {
      wasSet_[i] = qEnvironmentVariableIsSet(kNames[i]);
      before_[i] = qgetenv(kNames[i]);
      qputenv(kNames[i], QFile::encodeName(QDir::toNativeSeparators(folder)));
    }
  }
  ~TempHere()
  {
    for (int i = 0; i < 3; i++) {
      if (wasSet_[i])
        qputenv(kNames[i], before_[i]);
      else
        qunsetenv(kNames[i]);
    }
  }

private:
  static const char* const kNames[3];
  QByteArray before_[3];
  bool wasSet_[3] = { false, false, false };
};
const char* const TempHere::kNames[3] = { "TMPDIR", "TEMP", "TMP" };

// A tool still at work when MViewer closes goes on working: Formwerk would drop the import
// the moment it ended. The middle process here is a whole application -- it runs the tool,
// gets kStillRunning back and quits at once, the way a user closes MViewer after reading
// "Formwerk arbeitet noch".
void testRunCliOutlivesApplication(const QString& root)
{
  const QString done = root + "/nach-dem-ende.txt";
  // The middle application leaves the QProcess of its tool behind on purpose (deleting it
  // would kill the tool). A sanitizer build would count that as a leak and change its exit
  // code, so leak detection is off for it.
  // The middle application ends before its tool, so nobody is left to remove the tool's log:
  // it goes into the test's own folder, not into the system's temporary folder, where every
  // run of this test used to leave one more.
  TempHere temp(root + "/temp-verlassen");
  const bool asanSet = qEnvironmentVariableIsSet("ASAN_OPTIONS");
  const QByteArray asan = qgetenv("ASAN_OPTIONS");
  qputenv("ASAN_OPTIONS", asan.isEmpty() ? QByteArray("detect_leaks=0") : asan + ":detect_leaks=0");
  QElapsedTimer clock;
  clock.start();
  const handover::RunResult r = child(QStringList() << "leave" << done, 20000);
  if (asanSet)
    qputenv("ASAN_OPTIONS", asan);
  else
    qunsetenv("ASAN_OPTIONS");
  CHECK(r.started);
  CHECK(r.exitCode == 0);
  CHECK(r.stdErr == QString::number(handover::kStillRunning));
  // The application really ended while its tool was still at work.
  CHECK(clock.elapsed() < 1400);
  CHECK(!QFileInfo::exists(done));
  clock.restart();
  while (!QFileInfo::exists(done) && clock.elapsed() < 10000)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  CHECK(QFileInfo::exists(done));
}

// stderr travels through a temporary file. It is gone again once the tool has ended,
// whether the wait saw the end or not.
void testRunCliTidiesUp(const QString& root)
{
  const QString temp = root + "/eigenes-temp";
  QDir().mkpath(temp);
  const char* const names[] = { "TMPDIR", "TEMP", "TMP" };
  QByteArray before[3];
  bool wasSet[3];
  for (int i = 0; i < 3; i++) {
    wasSet[i] = qEnvironmentVariableIsSet(names[i]);
    before[i] = qgetenv(names[i]);
    qputenv(names[i], QFile::encodeName(QDir::toNativeSeparators(temp)));
  }
  CHECK(QDir::cleanPath(QDir::tempPath()) == QDir::cleanPath(temp));
  const QDir::Filters all = QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;

  handover::RunResult r = child(QStringList() << "exit" << "1" << "nein");
  CHECK(r.started && r.exitCode == 1 && r.stdErr == "nein");
  CHECK(QDir(temp).entryList(all).isEmpty());

  const QString done = root + "/aufgeraeumt.txt";
  r = child(QStringList() << "sleep" << "800" << done, 100);
  CHECK(r.exitCode == handover::kStillRunning);
  CHECK(QDir(temp).entryList(QStringList() << "mviewer-formwerk-*", all).size() == 1);
  QElapsedTimer clock;
  clock.start();
  while ((!QFileInfo::exists(done) || !QDir(temp).entryList(all).isEmpty())
         && clock.elapsed() < 10000)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  CHECK(QFileInfo::exists(done));
  CHECK(QDir(temp).entryList(all).isEmpty());

  for (int i = 0; i < 3; i++) {
    if (wasSet[i])
      qputenv(names[i], before[i]);
    else
      qunsetenv(names[i]);
  }
}

// MViewer runs the tool from a thread of its own, which ends as soon as runCli returns. A
// tool that outlives the wait must still be tidied up when it ends: its log removed and, on
// Linux, its process reaped. Before 2.0.0 the process stayed with the finished thread, never
// heard of its own end, and every slow hand-over left a log file and a zombie behind.
void testRunCliFromThread(const QString& root)
{
  const QString temp = root + "/temp-faden";
  TempHere here(temp);
  CHECK(QDir::cleanPath(QDir::tempPath()) == QDir::cleanPath(temp));
  const QDir::Filters all = QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;

  const QString done = root + "/faden-fertig.txt";
  handover::RunResult r;
  r.started = false;
  r.exitCode = handover::kNoExitCode;
  QThread* worker = QThread::create([&r, done]() {
    r = handover::runCli(QCoreApplication::applicationFilePath(),
                         QStringList() << "--child" << "sleep" << "800" << done, 100);
  });
  worker->start();
  QElapsedTimer clock;
  clock.start();
  while (!worker->isFinished() && clock.elapsed() < 10000)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
  CHECK(worker->wait(10000));
  delete worker;
  CHECK(r.started && r.exitCode == handover::kStillRunning);
  CHECK(QDir(temp).entryList(QStringList() << "mviewer-formwerk-*", all).size() == 1);

  clock.restart();
  while ((!QFileInfo::exists(done) || !QDir(temp).entryList(all).isEmpty())
         && clock.elapsed() < 10000)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  CHECK(QFileInfo::exists(done));
  CHECK(QDir(temp).entryList(all).isEmpty());
}

// On Linux MViewer hands the tool the environment the session started it with, not its own
// (X11 forced, scaling off). An empty environment means MViewer's own, as before.
void testRunCliEnvironment()
{
  const QString app = QCoreApplication::applicationFilePath();
  const QStringList ask = QStringList() << "--child" << "env" << "MVIEWER_HANDOVER_TEST";
  qunsetenv("MVIEWER_HANDOVER_TEST");
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert("MVIEWER_HANDOVER_TEST", "wert");
  handover::RunResult r = handover::runCli(app, ask, 20000, env);
  CHECK(r.started && r.exitCode == 0 && r.stdErr == "wert");
  r = handover::runCli(app, ask, 20000);
  CHECK(r.started && r.exitCode == 0 && r.stdErr.isEmpty());
}

void testDescribe()
{
  // One sentence per outcome, and no two outcomes share one.
  QStringList seen;
  for (int code : { 0, 1, 2, 3, 4, 130, 77, handover::kNoExitCode, handover::kStillRunning }) {
    handover::RunResult r;
    r.started = true;
    r.exitCode = code;
    const QString text = handover::describe(r);
    CHECK(!text.isEmpty());
    CHECK(!seen.contains(text));
    seen << text;
  }
  handover::RunResult ok;
  ok.started = true;
  ok.exitCode = 0;
  ok.stdErr = u("Hinweis: nicht dicht");
  // Success is success; a warning on stderr does not turn the sentence into an error.
  CHECK(handover::describe(ok) == u("Formwerk hat die Datei übernommen."));
  handover::RunResult odd;
  odd.started = true;
  odd.exitCode = 77;
  CHECK(handover::describe(odd).contains("77"));
  handover::RunResult refusedRun;
  refusedRun.started = true;
  refusedRun.exitCode = 1;
  refusedRun.stdErr = u("Fortschritt 10 %\n\nbefehl_fehler: Datei ist kein Netz\n");
  CHECK(handover::describe(refusedRun).endsWith(u("befehl_fehler: Datei ist kein Netz")));
  CHECK(!handover::describe(refusedRun).contains("Fortschritt"));
  // A last line that is no sentence -- a stack trace, a JSON object -- is quoted by its
  // beginning: 199 characters and an ellipsis. One of exactly 200 is quoted whole.
  const QString sentence = u("Formwerk hat die Datei nicht importiert. ");
  handover::RunResult longRun;
  longRun.started = true;
  longRun.exitCode = 1;
  longRun.stdErr = u("Fortschritt\n") + u("Interner Fehler: ") + QString(1983, QLatin1Char('x'));
  CHECK(handover::describe(longRun)
        == sentence + u("Interner Fehler: ") + QString(182, QLatin1Char('x')) + u("…"));
  longRun.stdErr = QString(200, QLatin1Char('y'));
  CHECK(handover::describe(longRun) == sentence + QString(200, QLatin1Char('y')));
  longRun.stdErr = QString(201, QLatin1Char('y'));
  CHECK(handover::describe(longRun) == sentence + QString(199, QLatin1Char('y')) + u("…"));
  // The cut does not go through a character outside the BMP (two code units each).
  const QString emoji = u("\xF0\x9F\x98\x80");
  longRun.stdErr = QString(198, QLatin1Char('y')) + emoji + emoji;
  CHECK(handover::describe(longRun) == sentence + QString(198, QLatin1Char('y')) + u("…"));
  longRun.stdErr = QString(197, QLatin1Char('y')) + emoji + emoji;
  CHECK(handover::describe(longRun) == sentence + QString(197, QLatin1Char('y')) + emoji + u("…"));

  handover::RunResult silent;
  silent.started = false;
  silent.exitCode = handover::kNoExitCode;
  CHECK(!handover::describe(silent).isEmpty());
}

// The other side of testRunCli: what this program does when it is the one being started.
int runChild(const QStringList& args)
{
  const QString mode = args.value(0);
  if (mode == "echo") {
    std::fputs(QJsonDocument(QJsonArray::fromStringList(args.mid(1)))
                 .toJson(QJsonDocument::Compact).constData(), stderr);
    return 0;
  }
  if (mode == "exit") {
    std::fputs(args.value(2).toUtf8().constData(), stderr);
    return args.value(1).toInt();
  }
  if (mode == "noise") {
    for (int i = 0; i < 400; i++)
      std::fputs("Fortschritt \x1B[32m10 %\x1B[0m\r\tweiter und weiter\n", stderr);
    std::fputs(QString::fromUtf8("Fehler: zu groß\n").toUtf8().constData(), stderr);
    return 1;
  }
  if (mode == "stamp") {
    const QDateTime when(QDate(2026, 11, 30), QTime(12, 0, 5), Qt::UTC);
    std::fputs(handover::folderFor(args.value(1), "Zorn", when).toUtf8().constData(), stderr);
    return 0;
  }
  if (mode == "env") {
    // The value of one variable, so that the environment the tool got can be checked.
    std::fputs(qgetenv(args.value(1).toLatin1().constData()).constData(), stderr);
    return 0;
  }
  if (mode == "sleep") {
    std::fputs("arbeite", stderr);
    std::fflush(stderr);
    QThread::msleep((unsigned long)args.value(1).toInt());
    writeFile(args.value(2), "fertig");
    return 0;
  }
  if (mode == "leave") {
    // Starts the tool, gets "still running" back, and ends this application at once.
    const handover::RunResult r = handover::runCli(
      QCoreApplication::applicationFilePath(),
      QStringList() << "--child" << "sleep" << "1500" << args.value(1), 200);
    std::fputs(QByteArray::number(r.started ? r.exitCode : -100).constData(), stderr);
    return 0;
  }
  return 99;
}

}

int main(int argc, char** argv)
{
  QCoreApplication app(argc, argv);

  const QStringList args = QCoreApplication::arguments();
  if (args.value(1) == "--child")
    return runChild(args.mid(2));

  QTemporaryDir tmp;
  if (!tmp.isValid()) {
    std::printf("FAIL: no temporary directory\n");
    return 1;
  }
  const QString root = QDir(tmp.path()).canonicalPath();

  testSanitise();
  testFolderFor(root);
  testFolderStampLocale(root);
  testPrepareFolder(root);
  testManifestRoundTrip(root);
  testManifestContext(root);
  testManifestHints(root);
  testManifestRefusals(root);
#ifndef Q_OS_WIN
  testManifestReplacedWhole(root);
#endif
  testCliArgs(root);
  testRunCli(root);
  testRunCliTimeout(root);
  testRunCliOutlivesApplication(root);
  testRunCliTidiesUp(root);
  testRunCliFromThread(root);
  testRunCliEnvironment();
  testDescribe();

  if (failures == 0)
    std::printf("handovertest: all checks passed\n");
  else
    std::printf("handovertest: %d check(s) failed\n", failures);
  return failures;
}
