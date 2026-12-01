#include "Handover.h"

#include <algorithm>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QLocale>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryFile>
#include <QStandardPaths>
#include <QTimer>

namespace handover {

const char* const kManifestFile = "uebergabe.json";
const char* const kManifestFormat = "mviewer-uebergabe";

namespace {

// What the exporter's parts report calls itself (PartsReport, engine/.../exporters/stl).
const char* const kPartsFormat = "mviewer-teile";
const int kPartsVersion = 1;

// Long enough for "Tyrannenhelm des Zorns (Mythisch)", short enough that
// <Dokumente>/MViewer/Formwerk-Uebergabe/<stamp>-<name>/<name>.3mf stays far below the 260
// characters a Windows path may have.
const int kNameLength = 60;

// Formwerk's limits for an imported mesh (its src/netz/typen.ts and src/import/netzteile.ts,
// v1.2.0). Past them the import is refused, so the user should hear it here, before the drag.
const double kFormwerkTrianglesPerPart = 5000000.0;
const double kFormwerkTrianglesPerFile = 25000000.0;

const int kStdErrLength = 2000;

// Formwerk keeps at most this many characters of an object's name, and compares the names of
// a file's parts after that cut (src/import/einfuegen.ts, 1.2.0).
const int kFormwerkNameLength = 180;

// What describe() quotes of the tool's last line: a status line holds a sentence, not the
// stack trace or JSON object a tool may print on one line.
const int kQuoteLength = 200;

QString de(const char* utf8)
{
  return QString::fromUtf8(utf8);
}

void fail(QString* err, const QString& text)
{
  if (err)
    *err = text;
}

bool isDash(ushort u)
{
  // Hyphen-minus, the Unicode hyphens and dashes, the minus sign: "Schulter links – Item 1"
  // keeps its dash as a plain '-'.
  return u == '-' || (u >= 0x2010 && u <= 0x2015) || u == 0x2212;
}

bool isApostrophe(ushort u)
{
  return u == '\'' || u == '`' || u == 0x00B4 || u == 0x2018 || u == 0x2019;
}

// CON, PRN, AUX, NUL, COM0-9, LPT0-9 -- and the superscript digits Windows 11 counts as well.
// Windows looks only at what stands before the FIRST dot, in any case and without the spaces
// in front of that dot: "nul.tar.gz" is the null device, and so is "NUL .txt".
bool isDeviceName(const QString& name)
{
  const int dot = name.indexOf(QLatin1Char('.'));
  QString stem = (dot < 0 ? name : name.left(dot)).toUpper();
  while (stem.endsWith(QLatin1Char(' ')))
    stem.chop(1);
  if (stem == QLatin1String("CON") || stem == QLatin1String("PRN")
      || stem == QLatin1String("AUX") || stem == QLatin1String("NUL"))
    return true;
  if (stem.size() != 4)
    return false;
  if (!stem.startsWith(QLatin1String("COM")) && !stem.startsWith(QLatin1String("LPT")))
    return false;
  const ushort d = stem.at(3).unicode();
  return (d >= '0' && d <= '9') || d == 0x00B9 || d == 0x00B2 || d == 0x00B3;
}

void trimTail(QString& s)
{
  while (!s.isEmpty()) {
    const ushort u = s.at(s.size() - 1).unicode();
    if (u != '.' && u != ' ' && u != '_')
      break;
    s.chop(1);
  }
}

void trimEnds(QString& s)
{
  // A leading '-' too: a name that starts with one reads as an option to every command line.
  int from = 0;
  while (from < s.size()) {
    const ushort u = s.at(from).unicode();
    if (u != '.' && u != ' ' && u != '_' && u != '-')
      break;
    from++;
  }
  s.remove(0, from);
  trimTail(s);
}

// The file name of a `datei` entry, whichever platform's separators it was written with. A
// hand-over never points outside its folder, so a path is cut down to its last component
// rather than trusted.
QString fileNameOf(const QString& path)
{
  const int cut = (std::max)(path.lastIndexOf(QLatin1Char('/')),
                             path.lastIndexOf(QLatin1Char('\\')));
  return path.mid(cut + 1).trimmed();
}

QString quoted(const QString& name)
{
  return de("„") + name + de("“");
}

// Everything writeManifest refuses about the report and the files, in one place and before a
// byte is written. `dir` is an existing folder. Fills the size of every file the parts name.
bool check(const QString& dir, const QJsonObject& teile, QMap<QString, qint64>* fileBytes,
           QString* problem)
{
  if (teile.value(QLatin1String("format")).toString() != QLatin1String(kPartsFormat)
      || teile.value(QLatin1String("version")).toInt(0) != kPartsVersion) {
    *problem = de("Der Teilebericht des Exports fehlt oder hat ein unbekanntes Format. "
                  "Ohne ihn lässt sich keine Übergabedatei schreiben.");
    return false;
  }
  const QJsonArray parts = teile.value(QLatin1String("teile")).toArray();
  if (parts.isEmpty()) {
    *problem = de("Der Export hat kein Teil geschrieben, es gibt nichts zu übergeben.");
    return false;
  }
  const QDir folder(dir);
  for (const QJsonValue& v : parts) {
    const QString name = fileNameOf(v.toObject().value(QLatin1String("datei")).toString());
    if (name.isEmpty()
        || name.compare(QLatin1String(kManifestFile), Qt::CaseInsensitive) == 0) {
      *problem = de("Der Teilebericht nennt ein Teil ohne Datei. Die Übergabe wäre "
                    "unvollständig und wurde nicht geschrieben.");
      return false;
    }
    // A colon is not part of a name anywhere this is read: "C:teil.3mf" is a file in drive
    // C's current folder to Windows, "teil.3mf:x" a stream inside a file, and Qt itself reads
    // a leading ':' as its resource system. A leading dot covers "." and ".." and is what
    // FORMWERK-BRUECKE.md tells every reader of the manifest to turn down.
    if (name.contains(QLatin1Char(':')) || name.startsWith(QLatin1Char('.'))) {
      *problem = de("Der Teilebericht nennt eine Datei mit einem Namen, der in einer Übergabe "
                    "nicht vorkommen darf (%1). Die Übergabe wurde nicht geschrieben.")
                   .arg(quoted(name));
      return false;
    }
    if (fileBytes->contains(name))
      continue;
    const QFileInfo file(folder.filePath(name));
    // No link either: Formwerk refuses to read through one, and a link is how a file from
    // somewhere else would get into a folder that claims to be self-contained.
    if (!file.exists() || !file.isFile() || file.isSymLink() || file.size() <= 0) {
      *problem = de("Die Datei %1 fehlt im Übergabe-Ordner oder ist leer. Die Übergabe wäre "
                    "unvollständig und wurde nicht geschrieben.").arg(quoted(name));
      return false;
    }
    fileBytes->insert(name, file.size());
  }
  return true;
}

// What Formwerk will do with these parts that the user would otherwise find out after the
// drag: names it will not keep, meshes it will not take.
QStringList formwerkHints(const QJsonArray& parts)
{
  QStringList hints;
  QMap<QString, QStringList> namesPerFile;
  QMap<QString, double> trianglesPerFile;
  for (const QJsonValue& v : parts) {
    const QJsonObject p = v.toObject();
    const QString file = fileNameOf(p.value(QLatin1String("datei")).toString());
    const QString object = p.value(QLatin1String("objekt")).toString().trimmed();
    const double triangles = p.value(QLatin1String("dreiecke")).toDouble(0.0);
    // Two names that differ only past the cut are the same name to Formwerk.
    namesPerFile[file].append(object.left(kFormwerkNameLength));
    trianglesPerFile[file] += triangles;
    if (triangles > kFormwerkTrianglesPerPart)
      hints << de("%1 hat mehr als 5 Millionen Dreiecke; so große Netze nimmt Formwerk nicht "
                  "an. Mit weniger Glättung noch einmal exportieren.")
                 .arg(quoted(object.isEmpty() ? file : object));
  }
  for (auto it = namesPerFile.constBegin(); it != namesPerFile.constEnd(); ++it) {
    const QStringList& names = it.value();
    if (names.size() < 2)
      continue;                 // one part: Formwerk names it after the file anyway
    QSet<QString> seen;
    bool usable = true;
    for (const QString& n : names) {
      if (n.isEmpty() || seen.contains(n))
        usable = false;
      seen.insert(n);
    }
    if (!usable)
      hints << de("In %1 sind die Namen der Teile nicht eindeutig. Formwerk nummeriert die "
                  "Teile dann nach dem Dateinamen durch, statt die Namen zu übernehmen.")
                 .arg(quoted(it.key()));
  }
  for (auto it = trianglesPerFile.constBegin(); it != trianglesPerFile.constEnd(); ++it) {
    if (it.value() > kFormwerkTrianglesPerFile)
      hints << de("%1 enthält mehr als 25 Millionen Dreiecke; so große Dateien liest Formwerk "
                  "nicht.").arg(quoted(it.key()));
  }
  return hints;
}

// A refused hand-over leaves no manifest behind: an older one would go on vouching for files
// this export has just replaced. Where it cannot be taken away (open in another program,
// write-protected), the reason handed back says so -- the caller must not believe the folder
// is clean.
void withdraw(const QString& file, QString* problem)
{
  QFile::remove(file);
  if (QFileInfo::exists(file))
    *problem += de("\nAchtung: Eine ältere Übergabedatei liegt noch im Ordner und ließ sich "
                   "nicht entfernen:\n%1\nSie beschreibt diesen Export nicht.")
                  .arg(QDir::toNativeSeparators(file));
}

bool isBatchFile(const QString& program)
{
  const QString suffix = QFileInfo(program).suffix().toLower();
  return suffix == QLatin1String("bat") || suffix == QLatin1String("cmd");
}

// Windows runs a batch file through cmd.exe even when it is started without a shell, and
// cmd.exe parses the command line a second time by its own rules: quotes do not protect
// against %VAR% or a quote inside the argument, and unquoted , ; = split a parameter.
// There is no escaping that is right for every batch file, so such arguments do not go to one.
bool safeForBatch(const QStringList& args)
{
  static const QString risky = QStringLiteral("\"%&|<>^!,;=()\r\n");
  for (const QString& a : args)
    for (const QChar c : a)
      if (risky.contains(c))
        return false;
  return true;
}

// The end of the program's stderr as text for a status line: escape sequences and control
// characters out, the LAST characters kept -- a command-line tool says what went wrong at the
// end, after whatever progress it printed.
// The end of what the tool wrote to stderr. Enough to hold kStdErrLength characters even
// after colour codes and blank padding are taken out; the start of a long log is never shown.
QByteArray errorTail(const QString& logFile)
{
  if (logFile.isEmpty())
    return QByteArray();
  QFile f(logFile);
  if (!f.open(QIODevice::ReadOnly))
    return QByteArray();
  const qint64 keep = 64 * 1024;
  if (f.size() > keep)
    f.seek(f.size() - keep);
  return f.readAll();
}

QString errorText(const QByteArray& raw)
{
  QString s = QString::fromUtf8(raw);
  static const QRegularExpression ansi(QStringLiteral("\\x1B\\[[0-9;?]*[A-Za-z]"));
  s.remove(ansi);
  for (int i = 0; i < s.size(); i++) {
    const ushort u = s.at(i).unicode();
    if (u < 0x20 && u != '\n')
      s[i] = QLatin1Char(' ');
  }
  s = s.trimmed();
  return s.size() > kStdErrLength ? s.right(kStdErrLength) : s;
}

// Waits for the process without freezing the caller's window: events keep being delivered,
// the user's clicks and keys are held back so that nothing can start a second hand-over or
// close the model while this one is under way.
void waitFor(QProcess* process, int timeoutMs)
{
  if (process->state() == QProcess::NotRunning)
    return;
  if (!QCoreApplication::instance()) {
    process->waitForFinished(timeoutMs);
    return;
  }
  QEventLoop loop;
  QTimer timer;
  timer.setSingleShot(true);
  QObject::connect(process,
                   QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                   &loop, &QEventLoop::quit);
  QObject::connect(process, &QProcess::errorOccurred, &loop, &QEventLoop::quit);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(timeoutMs);
  loop.exec(QEventLoop::ExcludeUserInputEvents);
}

}

QString sanitise(const QString& text)
{
  // Composed form first: an "ü" that arrives as u + combining dots would otherwise lose
  // the dots, which are no letter on their own.
  const QString in = text.normalized(QString::NormalizationForm_C);

  // A run of anything that is not kept becomes ONE separator: a space if the run held one
  // ("Überwurf (Heroisch)" -> "Überwurf Heroisch"), an underscore otherwise ("a/b" -> "a_b").
  enum Gap { NoGap, Underscore, Space };
  QString out;
  Gap gap = NoGap;
  for (const QChar c : in) {
    const ushort u = c.unicode();
    // "Dal'Rend" reads better as "DalRend" than as "Dal_Rend". A combining mark that found
    // no letter to merge with goes the same way instead of splitting its word.
    if (isApostrophe(u) || c.isMark())
      continue;
    QChar keep;
    // Half of a surrogate pair is no letter for QChar, so characters beyond the BMP fall
    // out here -- no name can be cut through the middle of one below.
    if (c.isLetterOrNumber() || u == '.')
      keep = c;
    else if (isDash(u))
      keep = QLatin1Char('-');
    if (keep.isNull()) {
      if (c.isSpace())
        gap = Space;
      else if (gap == NoGap)
        gap = Underscore;
      continue;
    }
    if (gap != NoGap && !out.isEmpty())
      out += QLatin1Char(gap == Space ? ' ' : '_');
    gap = NoGap;
    out += keep;
  }
  // Once more: dropping a character can bring two together that compose (the halves of a
  // Korean syllable around an apostrophe), and the next pass would then change the name.
  out = out.normalized(QString::NormalizationForm_C);

  trimEnds(out);
  if (out.size() > kNameLength) {
    out.truncate(kNameLength);
    trimEnds(out);
  }
  if (isDeviceName(out)) {
    // Trimming strips this underscore again and the test above puts it back, so the
    // function stays idempotent.
    out.prepend(QLatin1Char('_'));
    if (out.size() > kNameLength) {
      out.truncate(kNameLength);
      trimTail(out);
    }
  }
  return out.isEmpty() ? QStringLiteral("Unbenannt") : out;
}

QString defaultBase()
{
  QString documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
  if (documents.isEmpty())
    documents = QDir::homePath();
  return QDir::cleanPath(documents + QLatin1String("/MViewer/Formwerk-Uebergabe"));
}

QString folderFor(const QString& base, const QString& title, const QDateTime& utc)
{
  const QDateTime when = utc.isValid() ? utc.toUTC() : QDateTime::currentDateTimeUtc();
  const QDir parent(base.isEmpty() ? defaultBase() : base);
  // Through the C locale: QDateTime::toString(format) writes the digits of the system's
  // locale, and a folder stamped in Persian or Arabic digits sorts nowhere near the others.
  const QString name = QLocale::c().toString(when, QStringLiteral("yyyyMMdd-HHmmss"))
                       + QLatin1Char('-') + sanitise(title);
  QString path = QDir::cleanPath(parent.absoluteFilePath(name));
  // Two hand-overs of the same set within one second: the second gets its own folder
  // instead of writing into the first.
  for (int n = 2; QFileInfo::exists(path); n++)
    path = QDir::cleanPath(parent.absoluteFilePath(name + QLatin1Char('-') + QString::number(n)));
  return path;
}

bool prepareFolder(const QString& dir, QString* err)
{
  if (dir.isEmpty() || (QFileInfo::exists(dir) && !QFileInfo(dir).isDir())
      || !QDir().mkpath(dir)) {
    fail(err, de("Der Übergabe-Ordner ließ sich nicht anlegen:\n%1")
                .arg(QDir::toNativeSeparators(dir)));
    return false;
  }
  const QString manifest = QDir(dir).filePath(QString::fromLatin1(kManifestFile));
  if (QFile::exists(manifest) && !QFile::remove(manifest)) {
    fail(err, de("Die alte Übergabedatei ließ sich nicht entfernen:\n%1")
                .arg(QDir::toNativeSeparators(manifest)));
    return false;
  }
  return true;
}

QJsonObject buildManifest(const QJsonObject& teile, const Context& context,
                          const QMap<QString, qint64>& fileBytes, const QDateTime& createdUtc)
{
  QJsonObject m;
  m[QLatin1String("format")] = QString::fromLatin1(kManifestFormat);
  m[QLatin1String("version")] = kManifestVersion;
  m[QLatin1String("erzeugt")] = createdUtc.toUTC().toString(Qt::ISODate);

  QJsonObject source;
  source[QLatin1String("programm")] = QStringLiteral("MViewer");
  source[QLatin1String("version")] = context.appVersion;
  source[QLatin1String("spielversion")] = context.gameBuild;
  m[QLatin1String("quelle")] = source;

  // Millimetres and Z up are what the exporter writes; a WoW model faces +X, and the
  // exporter does not turn it (STLExporter.cpp, "faces +X and stands along Z"). Should the
  // parts report ever state its axes itself, it knows better than this constant.
  m[QLatin1String("einheit")] = QStringLiteral("mm");
  if (teile.value(QLatin1String("achsen")).isObject()) {
    m[QLatin1String("achsen")] = teile.value(QLatin1String("achsen"));
  } else {
    QJsonObject axes;
    axes[QLatin1String("oben")] = QStringLiteral("+Z");
    axes[QLatin1String("vorne")] = QStringLiteral("+X");
    m[QLatin1String("achsen")] = axes;
  }

  // The size is in the geometry -- Formwerk ignores every number that is not a vertex. The
  // scale is here so a reader can check it against the boxes, and say what it was meant for.
  QJsonObject scale;
  const double factor = teile.value(QLatin1String("mmProEinheit")).toDouble(0.0);
  if (factor > 0.0)
    scale[QLatin1String("faktor")] = factor;
  if (context.bodyMm > 0.0) {
    scale[QLatin1String("bezug")] = QStringLiteral("koerpergroesse");
    scale[QLatin1String("koerpergroesseMm")] = context.bodyMm;
  } else {
    scale[QLatin1String("bezug")] = QStringLiteral("frei");
  }
  m[QLatin1String("massstab")] = scale;

  QJsonObject wearer;
  if (!context.race.isEmpty())
    wearer[QLatin1String("rasse")] = context.race;
  if (!context.gender.isEmpty())
    wearer[QLatin1String("geschlecht")] = context.gender;
  if (!wearer.isEmpty())
    m[QLatin1String("traeger")] = wearer;

  if (context.setId > 0 || !context.setName.isEmpty()) {
    QJsonObject set;
    set[QLatin1String("id")] = context.setId;
    set[QLatin1String("name")] = context.setName;
    m[QLatin1String("set")] = set;
  }

  if (teile.value(QLatin1String("modell")).isObject())
    m[QLatin1String("modell")] = teile.value(QLatin1String("modell"));

  QJsonArray files;
  for (auto it = fileBytes.constBegin(); it != fileBytes.constEnd(); ++it) {
    QJsonObject f;
    f[QLatin1String("name")] = it.key();
    f[QLatin1String("bytes")] = (double)it.value();
    files.append(f);
  }
  m[QLatin1String("dateien")] = files;

  const QJsonArray reported = teile.value(QLatin1String("teile")).toArray();
  QJsonArray parts;
  for (const QJsonValue& v : reported) {
    QJsonObject p = v.toObject();
    p[QLatin1String("datei")] = fileNameOf(p.value(QLatin1String("datei")).toString());
    parts.append(p);
  }
  m[QLatin1String("teile")] = parts;

  QJsonArray hints;
  for (const QJsonValue& v : teile.value(QLatin1String("hinweise")).toArray())
    if (v.isString())
      hints.append(v);
  for (const QString& h : formwerkHints(reported))
    hints.append(h);
  m[QLatin1String("hinweise")] = hints;

  return m;
}

bool writeManifest(const QString& dir, const QJsonObject& teile, const Context& context,
                   QString* err)
{
  // First, and without touching anything: no folder means no manifest of ours to take away
  // either. An empty name is the working directory to the file system, and an uebergabe.json
  // lying there belongs to somebody else.
  if (dir.isEmpty() || !QFileInfo(dir).isDir()) {
    fail(err, de("Der Übergabe-Ordner fehlt:\n%1").arg(QDir::toNativeSeparators(dir)));
    return false;
  }
  const QString file = QDir(dir).filePath(QString::fromLatin1(kManifestFile));

  QMap<QString, qint64> fileBytes;
  QString problem;
  if (!check(dir, teile, &fileBytes, &problem)) {
    withdraw(file, &problem);
    fail(err, problem);
    return false;
  }

  const QJsonObject manifest =
    buildManifest(teile, context, fileBytes, QDateTime::currentDateTimeUtc());
  const QByteArray text = QJsonDocument(manifest).toJson(QJsonDocument::Indented);

  // QSaveFile: the manifest appears whole or not at all. Whoever waits for it -- a person
  // looking into the folder or Formwerk polling for the name -- never reads a half-written one.
  QSaveFile out(file);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)
      || out.write(text) != (qint64)text.size() || !out.commit()) {
    out.cancelWriting();
    problem = de("Die Übergabedatei ließ sich nicht schreiben:\n%1")
                .arg(QDir::toNativeSeparators(file));
    withdraw(file, &problem);
    fail(err, problem);
    return false;
  }
  return true;
}

QStringList cliArgs(const QString& file)
{
  const QString path =
    QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(file).absoluteFilePath()));
  return QStringList{ QStringLiteral("import"), path,
                      QStringLiteral("--einheit"), QStringLiteral("mm"),
                      QStringLiteral("--achse"), QStringLiteral("z") };
}

int reportedExitCode(int processCode)
{
  return processCode < 0 ? 255 : processCode;
}

RunResult runCli(const QString& program, const QStringList& args, int timeoutMs,
                 const QProcessEnvironment& env)
{
  RunResult result;
  result.started = false;
  result.exitCode = kNoExitCode;

  // Absolute and existing: a bare name would be searched for -- on Windows in the
  // application's own folder first -- and whatever is found there under that name would run.
  const QFileInfo exe(program);
  if (program.isEmpty() || !exe.isAbsolute() || !exe.isFile()) {
    // The path comes from an ini file, where a single backslash is an escape character:
    // "C:\tools\new" arrives here as C:, a tab, "ools", a line break, "ew". The commonest
    // reason for landing here is named with its cure.
    result.stdErr = de("Der Formwerk-Befehl wurde nicht gefunden. Angegeben sein muss der "
                       "vollständige Pfad einer Programmdatei:\n%1\nIn der ini-Datei wird der "
                       "Pfad mit Schrägstrichen (/) geschrieben, nicht mit einzelnen "
                       "Rückstrichen.")
                      .arg(QDir::toNativeSeparators(program));
    return result;
  }
  for (const QString& a : args) {
    if (a.contains(QChar(0))) {
      result.stdErr = de("Der Formwerk-Befehl wurde nicht gestartet: Ein Argument enthält "
                         "ein Nullzeichen.");
      return result;
    }
  }
  if (isBatchFile(program) && !safeForBatch(args)) {
    result.stdErr = de("Der Formwerk-Befehl ist eine Stapeldatei (.bat/.cmd) und wurde nicht "
                       "gestartet: Der Pfad der Übergabe enthält Zeichen, die eine "
                       "Stapeldatei als Befehle lesen würde (etwa & % ^ ! oder Klammern). "
                       "Einen Übergabe-Ordner ohne solche Zeichen wählen.");
    return result;
  }

  // stderr goes into a file, not a pipe. A tool that outlives the wait may outlive MViewer
  // too, and writing into a pipe whose reader has gone ends a program (SIGPIPE, or a write
  // error Node.js throws). A file has no reader to lose. Without a temporary file the tool
  // writes into nothing: its last words are lost, its run is not.
  QString logFile;
  {
    QTemporaryFile log(QDir(QDir::tempPath()).filePath(QStringLiteral("mviewer-formwerk-XXXXXX.log")));
    log.setAutoRemove(false);
    if (log.open()) {
      logFile = log.fileName();
      log.close();
    }
  }

  // On the heap: a process that outlives the wait has to outlive this function too.
  QProcess* process = new QProcess;
  process->setProgram(exe.absoluteFilePath());
  process->setArguments(args);
  if (!env.isEmpty())
    process->setProcessEnvironment(env);
  // No input to wait for, and nobody reads the result it prints to stdout -- collected, it
  // would only pile up in memory for as long as the tool runs.
  process->setStandardInputFile(QProcess::nullDevice());
  process->setStandardOutputFile(QProcess::nullDevice());
  process->setStandardErrorFile(logFile.isEmpty() ? QProcess::nullDevice() : logFile);
  process->start(QIODevice::ReadOnly);
  if (!process->waitForStarted(5000)) {
    result.stdErr = de("Der Formwerk-Befehl ließ sich nicht starten (%1):\n%2")
                      .arg(process->errorString(), QDir::toNativeSeparators(program));
    delete process;
    if (!logFile.isEmpty())
      QFile::remove(logFile);
    return result;
  }
  result.started = true;

  waitFor(process, (std::max)(0, timeoutMs));

  if (process->state() != QProcess::NotRunning) {
    // Deleting the QProcess would kill the tool, and Formwerk aborts an import whose client
    // goes away. So it is left alone: it ends by itself (Formwerk's own limit for an import
    // is five minutes) and is tidied up then. It has no parent on purpose -- a parent would
    // delete it, and kill the tool, when MViewer closes; without one it is merely not cleaned
    // up if MViewer ends first, and the tool goes on.
    result.exitCode = kStillRunning;
    result.stdErr = errorText(errorTail(logFile));
    // MViewer calls this on a thread of its own, which ends as soon as this returns and
    // never turns an event loop again. Left there, the process would never hear of its own
    // end: the log would stay in the temporary folder for good and, on Linux, the finished
    // tool would remain a zombie for as long as MViewer runs. So it moves to the thread of
    // the application, whose loop delivers `finished`. (Only the thread an object lives in
    // may move it, and this is that thread.)
    QCoreApplication* app = QCoreApplication::instance();
    if (app && process->thread() != app->thread())
      process->moveToThread(app->thread());
    QObject::connect(process,
                     QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                     process, [process, logFile]() {
                       if (!logFile.isEmpty())
                         QFile::remove(logFile);
                       process->deleteLater();
                     });
    return result;
  }

  if (process->exitStatus() == QProcess::NormalExit)
    result.exitCode = reportedExitCode(process->exitCode());
  delete process;
  result.stdErr = errorText(errorTail(logFile));
  if (!logFile.isEmpty())
    QFile::remove(logFile);
  return result;
}

QString describe(const RunResult& result)
{
  if (!result.started)
    return result.stdErr.isEmpty() ? de("Der Formwerk-Befehl ließ sich nicht starten.")
                                   : result.stdErr;

  QString text;
  if (result.exitCode == 0)
    return de("Formwerk hat die Datei übernommen.");
  if (result.exitCode == kStillRunning)
    return de("Formwerk arbeitet noch an der Datei. Der Import läuft dort weiter.");
  if (result.exitCode == kNoExitCode)
    text = de("Der Formwerk-Befehl ist abgestürzt.");
  else if (result.exitCode == 1)
    text = de("Formwerk hat die Datei nicht importiert.");
  else if (result.exitCode == 2)
    text = de("Formwerk hat den Aufruf nicht verstanden. Passt die Version des "
              "Formwerk-Befehls zu dieser MViewer-Version?");
  else if (result.exitCode == 3)
    text = de("Formwerk läuft nicht und ließ sich nicht starten.");
  else if (result.exitCode == 4)
    text = de("Formwerk hat nicht rechtzeitig geantwortet.");
  else if (result.exitCode == 130)
    text = de("Der Formwerk-Befehl wurde unterbrochen.");
  else
    text = de("Der Formwerk-Befehl endete mit dem Fehlercode %1.").arg(result.exitCode);

  // The tool's own last line: it names the file or the reason, which no code can.
  const QStringList lines = result.stdErr.split(QLatin1Char('\n'), QString::SkipEmptyParts);
  if (!lines.isEmpty()) {
    QString quote = lines.last().simplified();
    if (quote.size() > kQuoteLength) {
      // The beginning is kept: a long line starts with what happened and goes on with detail.
      int cut = kQuoteLength - 1;
      if (quote.at(cut - 1).isHighSurrogate())
        cut--;
      quote = quote.left(cut).trimmed() + de("…");
    }
    text += QLatin1Char(' ') + quote;
  }
  return text;
}

}
