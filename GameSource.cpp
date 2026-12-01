#include "GameSource.h"

#include <atomic>
#include <cstddef>

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QSettings>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QThread>
#include <QTimer>

namespace gamesource {

const char* const kSettingsFile = "userSettings/qt-frontend.ini";
const char* const kProduct = "wow";

namespace {

const char* kSourceKey = "game/source";          // "local" | "online"; absent = pre-online ini
const char* kFolderKey = "game/installFolder";   // unchanged since 1.0 -- existing ini files keep working
const char* kRegionKey = "online/region";
const char* kLocaleKey = "online/locale";
const char* kCacheKey  = "online/cacheDir";      // empty = defaultCacheDir()
const char* kClearKey  = "online/clearOnNextStart";   // the cache folder to delete first thing

// Named after what it is for, and readable by whoever finds the folder in Explorer.
const char* kMarkerFile = "MVIEWER-CACHE.txt";
// The same marker from before the rename to MViewer. The test builds of 1.5.0 wrote it, and a
// cache they filled is still ours.
const char* kOldMarkerFile = "MODELVIEWER-CACHE.txt";

QString key(const char* k) { return QString::fromLatin1(k); }

QString labelFor(const std::vector<Choice>& list, const QString& code)
{
  for (const Choice& c : list)
    if (code == QLatin1String(c.code))
      return QString::fromUtf8(c.label);
  return code;
}

bool isAllDigits(const QString& s)
{
  if (s.isEmpty())
    return false;
  for (const QChar c : s)
    if (!c.isDigit())
      return false;
  return true;
}

const QDir::Filters kEverything =
  QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System;

// Empty with hidden and system files counted: a folder that holds nothing but a desktop.ini
// is somebody's folder, not a free one. A folder that does not exist yet holds nothing.
bool holdsNothing(const QString& dir)
{
  return QDir(dir).isEmpty(kEverything);
}

// Somebody else's folder: it holds something and does not carry the marker. Asked of every
// folder before it becomes the cache, by the dialog and by the start alike.
bool takenByOthers(const QString& dir)
{
  return !isOurCache(dir) && !holdsNothing(dir);
}

// What CASCFolder::initOnline() and CascLib put into "<cache>/<product>". Files: the two
// version tables, the key list with its ETag, and the name CascLib downloads a version table
// under before it renames it (SaveLocalFile). Folders: CascLib's own (CascFiles.cpp,
// GetSubFolder; "indices" is where other CASC tools and older CascLib keep the archive indexes).
//
// Exact names only. The file QSaveFile leaves behind when the program dies mid-write
// ("versions.AbCdEf") is not on the list: six letters after the dot is also "versions.backup"
// and "versions.sqlite", and a few kilobytes that stay are cheaper than one file that goes.
const char* const kEngineFiles[] = {
  "versions", "cdns", "tactkeys.txt", "tactkeys.txt.etag", "versions.part", "cdns.part",
};
const char* const kEngineFolders[] = { "config", "data", "indices", "patch" };

template <std::size_t N>
bool oneOf(const QString& name, const char* const (&list)[N])
{
  for (const char* own : list)
    if (name.compare(QLatin1String(own), Qt::CaseInsensitive) == 0)
      return true;
  return false;
}

// Ours by name and by kind. The name alone is not enough: a folder somebody called "versions"
// is not the version table, and deleting by name took it with everything in it. A link under
// one of the names counts either way -- it is removed as a link, so nothing behind it is lost.
bool isOwnFile(const QFileInfo& info)
{
  return info.isSymLink() || info.isFile();
}

bool isOwnEntry(const QFileInfo& info)
{
  const QString name = info.fileName();
  if (oneOf(name, kEngineFiles))
    return isOwnFile(info);
  if (oneOf(name, kEngineFolders))
    return info.isSymLink() || info.isDir();
  return false;
}

// Removes a link and never what it points at. DeleteFile() -- QFile::remove() on Windows --
// refuses a link to a directory; RemoveDirectory() takes the link and leaves the target alone.
bool removeLink(const QString& path)
{
  return QFile::remove(path) || QDir().rmdir(path);
}

// Removes one entry of ours, file or folder. A link goes as a link: following it would delete
// what it points at, and that was never in the cache.
bool removeEntry(const QString& path)
{
  const QFileInfo info(path);
  if (info.isSymLink())
    return removeLink(path);
  if (!info.exists())
    return true;
  if (info.isDir())
    return QDir(path).removeRecursively();
  return QFile::remove(path);
}

// What the program keeps in a cache folder, the marker aside: the engine's entries under
// "<dir>/<product>" and the note of the completed build. One list for what "Leeren" deletes
// and for what the dialog measures, so the size it shows is the size a clear frees.
QStringList ownEntries(const QString& dir)
{
  QStringList paths;
  const QDir cache(dir);
  const QDir product(cache.filePath(QString::fromLatin1(kProduct)));
  if (!QFileInfo(product.path()).isSymLink())
    for (const QFileInfo& entry : product.entryInfoList(kEverything))
      if (isOwnEntry(entry))
        paths << entry.filePath();
  const QString build = cache.filePath(QStringLiteral("complete-build.txt"));
  if (isOwnFile(QFileInfo(build)))
    paths << build;
  return paths;
}

}  // namespace

// --- tables ---------------------------------------------------------------------------------

const std::vector<Choice>& regions()
{
  static const std::vector<Choice> r = {
    { "eu", "Europa" },
    { "us", "Amerika" },
    { "kr", "Korea" },
    { "tw", "Taiwan" },
  };
  return r;
}

bool isRegion(const QString& code)
{
  return code == QLatin1String("cn") || labelFor(regions(), code) != code;
}

QString defaultRegion()
{
  switch (QLocale::system().country()) {
  case QLocale::UnitedStates: case QLocale::Canada: case QLocale::Mexico: case QLocale::Brazil:
  case QLocale::Argentina: case QLocale::Chile: case QLocale::Australia: case QLocale::NewZealand:
    return QStringLiteral("us");
  case QLocale::SouthKorea:
    return QStringLiteral("kr");
  case QLocale::Taiwan: case QLocale::HongKong: case QLocale::Macau:
    return QStringLiteral("tw");
  default:
    return QStringLiteral("eu");
  }
}

const std::vector<Choice>& dataLocales()
{
  static const std::vector<Choice> l = {
    { "deDE", "Deutsch" },
    { "enUS", "Englisch (USA)" },
    { "enGB", "Englisch (GB)" },
    { "frFR", "Französisch" },
    { "esES", "Spanisch (Spanien)" },
    { "esMX", "Spanisch (Mexiko)" },
    { "itIT", "Italienisch" },
    { "ptBR", "Portugiesisch (Brasilien)" },
    { "ruRU", "Russisch" },
    { "koKR", "Koreanisch" },
    { "zhTW", "Chinesisch (traditionell)" },
    { "zhCN", "Chinesisch (vereinfacht)" },
  };
  return l;
}

bool isDataLocale(const QString& code)
{
  return labelFor(dataLocales(), code) != code;
}

QString defaultLocale()
{
  // The display language, not QLocale::system() itself: on Windows that is the regional
  // format, and a German Windows set to US formats would get the names in English.
  return dataLocaleFor(QLocale::system().uiLanguages().value(0));
}

QString dataLocaleFor(const QString& uiLanguage)
{
  const QLocale l(uiLanguage);
  switch (l.language()) {
  case QLocale::German:     return QStringLiteral("deDE");
  case QLocale::French:     return QStringLiteral("frFR");
  case QLocale::Spanish:    return l.country() == QLocale::Spain ? QStringLiteral("esES")
                                                                  : QStringLiteral("esMX");
  case QLocale::Italian:    return QStringLiteral("itIT");
  case QLocale::Portuguese: return QStringLiteral("ptBR");
  case QLocale::Russian:    return QStringLiteral("ruRU");
  case QLocale::Korean:     return QStringLiteral("koKR");
  case QLocale::Chinese:    return l.script() == QLocale::TraditionalChineseScript
                                     ? QStringLiteral("zhTW") : QStringLiteral("zhCN");
  case QLocale::English:    return l.country() == QLocale::UnitedKingdom ? QStringLiteral("enGB")
                                                                          : QStringLiteral("enUS");
  default:                  return QStringLiteral("enUS");
  }
}

QString regionLabel(const QString& code)
{
  return code == QLatin1String("cn") ? QString::fromUtf8("China") : labelFor(regions(), code);
}

QString localeLabel(const QString& code) { return labelFor(dataLocales(), code); }

QString defaultCacheDir()
{
#ifdef Q_OS_LINUX
  // The program folder is read-only once installed. Several hundred megabytes that can be
  // downloaded again belong in the per-user cache folder (XDG_CACHE_HOME, normally ~/.cache).
  return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
         + QStringLiteral("/MViewer/cdn-cache");
#else
  return QCoreApplication::applicationDirPath() + QStringLiteral("/cdn-cache");
#endif
}

bool looksLikeWoWInstall(const QString& folder)
{
  return !folder.isEmpty() && QFile::exists(folder + "/.build.info");
}

// --- settings -------------------------------------------------------------------------------

GameSource load()
{
  QSettings s(QString::fromLatin1(kSettingsFile), QSettings::IniFormat);
  GameSource src;
  src.folder = s.value(key(kFolderKey)).toString();

  src.region = s.value(key(kRegionKey)).toString().toLower();
  if (!isRegion(src.region))
    src.region = defaultRegion();
  src.locale = s.value(key(kLocaleKey)).toString();
  if (!isDataLocale(src.locale))
    src.locale = defaultLocale();
  src.cacheDir = s.value(key(kCacheKey)).toString();
  if (src.cacheDir.isEmpty())
    src.cacheDir = defaultCacheDir();

  // No "game/source" key is every ini written before the online mode existed: those people
  // chose a folder, and a valid folder is what they keep getting.
  const QString kind = s.value(key(kSourceKey)).toString();
  if (kind == QLatin1String("online"))
    src.kind = GameSource::Online;
  else if (looksLikeWoWInstall(src.folder))
    src.kind = GameSource::Local;
  else
    src.kind = GameSource::None;
  return src;
}

void save(const GameSource& src)
{
  QDir().mkpath("userSettings");
  QSettings s(QString::fromLatin1(kSettingsFile), QSettings::IniFormat);
  switch (src.kind) {
  case GameSource::Local:
    s.setValue(key(kSourceKey), QStringLiteral("local"));
    s.setValue(key(kFolderKey), src.folder);
    break;
  case GameSource::Online:
    s.setValue(key(kSourceKey), QStringLiteral("online"));
    s.setValue(key(kRegionKey), src.region);
    s.setValue(key(kLocaleKey), src.locale);
    // The default is stored as empty, so a moved installation keeps finding its own cache.
    s.setValue(key(kCacheKey), QDir::cleanPath(src.cacheDir) == QDir::cleanPath(defaultCacheDir())
                                 ? QString() : QDir::cleanPath(src.cacheDir));
    break;
  case GameSource::None:
    s.remove(key(kSourceKey));
    break;
  }
  s.sync();
}

bool sameSource(const GameSource& a, const GameSource& b)
{
#ifdef Q_OS_LINUX
  // File names differ by case there: ".../WoW" and ".../wow" are two folders.
  const Qt::CaseSensitivity pathCase = Qt::CaseSensitive;
#else
  const Qt::CaseSensitivity pathCase = Qt::CaseInsensitive;
#endif
  if (a.kind != b.kind)
    return false;
  if (a.kind == GameSource::Local)
    return QDir::cleanPath(a.folder).compare(QDir::cleanPath(b.folder), pathCase) == 0;
  if (a.kind == GameSource::Online)
    return a.region == b.region && a.locale == b.locale
           && QDir::cleanPath(a.cacheDir).compare(QDir::cleanPath(b.cacheDir), pathCase) == 0;
  return true;
}

QString describe(const GameSource& src)
{
  switch (src.kind) {
  case GameSource::Local:
    return QStringLiteral("local · ") + QDir::toNativeSeparators(src.folder);
  case GameSource::Online:
    return QStringLiteral("online · %1 · %2 · %3%4")
        .arg(src.region, src.locale, QDir::toNativeSeparators(src.cacheDir),
             src.offline ? QStringLiteral(" · offline") : QString());
  case GameSource::None:
    break;
  }
  return QStringLiteral("none");
}

QString installFolder()
{
  QSettings s(QString::fromLatin1(kSettingsFile), QSettings::IniFormat);
  const QString folder = s.value(key(kFolderKey)).toString();
  return looksLikeWoWInstall(folder) ? folder : QString();
}

void setInstallFolder(const QString& folder)
{
  QDir().mkpath("userSettings");
  QSettings s(QString::fromLatin1(kSettingsFile), QSettings::IniFormat);
  s.setValue(key(kFolderKey), folder);
  s.sync();
}

QString pendingClear()
{
  QSettings s(QString::fromLatin1(kSettingsFile), QSettings::IniFormat);
  return s.value(key(kClearKey)).toString();
}

void setPendingClear(const QString& dir)
{
  QDir().mkpath("userSettings");
  QSettings s(QString::fromLatin1(kSettingsFile), QSettings::IniFormat);
  if (dir.isEmpty())
    s.remove(key(kClearKey));
  else
    s.setValue(key(kClearKey), QDir::cleanPath(dir));
  s.sync();
}

// --- command line -----------------------------------------------------------------------------

Arguments parseArguments(const QStringList& args)
{
  Arguments a;

  QStringList positional;
  for (const QString& arg : args) {
    if (arg.startsWith("--"))
      break;
    positional << arg;
  }
  if (!positional.isEmpty()) {
    // All digits and not a folder that exists: the model, with the folder left to the settings.
    // A WoW folder named "917116" still works -- it exists, so it is taken as the folder.
    const bool firstIsModel = isAllDigits(positional.first()) && !QDir(positional.first()).exists();
    if (firstIsModel)
      positional.prepend(QString());
    a.folder = positional.value(0);
    const QString id = positional.value(1);
    if (!id.isEmpty()) {
      bool ok = false;
      a.modelId = id.toUInt(&ok);
      if (!ok)
        a.notes << QString("'%1' ist keine FileDataID -- ignoriert").arg(id);
    }
  }

  for (int i = 0; i < args.size(); ++i) {
    const QString arg = args.at(i);
    const QString next = i + 1 < args.size() ? args.at(i + 1) : QString();
    const bool hasValue = !next.isEmpty() && !next.startsWith("--");
    if (arg == QLatin1String("--online")) {
      a.online = true;
      if (hasValue) {
        ++i;
        if (isRegion(next.toLower()))
          a.region = next.toLower();
        else
          a.notes << QString("--online: Region '%1' gibt es nicht (eu, us, kr, tw, cn) -- "
                             "die gespeicherte gilt").arg(next);
      }
    } else if (arg == QLatin1String("--locale")) {
      if (!hasValue) {
        a.notes << QStringLiteral("--locale ohne Wert -- ignoriert");
        continue;
      }
      ++i;
      if (isDataLocale(next))
        a.locale = next;
      else
        a.notes << QString("--locale: '%1' ist keine Spielsprache (deDE, enUS, frFR, ...) -- "
                           "ignoriert").arg(next);
    } else if (arg == QLatin1String("--cache")) {
      if (!hasValue) {
        a.notes << QStringLiteral("--cache ohne Ordner -- ignoriert");
        continue;
      }
      ++i;
      a.cacheDir = QDir::cleanPath(QDir::fromNativeSeparators(next));
    }
  }

  if (a.online && !a.folder.isEmpty())
    a.notes << QString("--online: der Ordner '%1' wird nicht benutzt").arg(a.folder);
  return a;
}

GameSource applyArguments(GameSource src, const Arguments& a)
{
  if (a.online) {
    src.kind = GameSource::Online;
  } else if (!a.folder.isEmpty()) {
    src.kind = GameSource::Local;
    src.folder = a.folder;
  }
  // Online settings apply to an online run, whichever way it became one.
  if (!a.region.isEmpty())
    src.region = a.region;
  if (!a.locale.isEmpty())
    src.locale = a.locale;
  // Like a folder picked in the dialog: one that already holds other things is not taken over,
  // the cache gets a subfolder of its own in it. A shortcut with "--cache D:\Fotos" must not
  // turn the photo folder into the cache.
  if (!a.cacheDir.isEmpty())
    src.cacheDir = cacheDirFor(QDir(a.cacheDir).absolutePath());
  return src;
}

// --- cache folder ---------------------------------------------------------------------------

bool prepareCache(const QString& dir, QString* error)
{
  // Everything that keeps a folder from being the cache is cacheDirProblem()'s to say: the
  // dialog asks the same function, so it cannot save a folder this start then refuses.
  const QString problem = cacheDirProblem(dir);
  if (!problem.isEmpty()) {
    *error = problem;
    return false;
  }
  if (!QDir().mkpath(dir)) {
    *error = QObject::tr("Der Cache-Ordner ließ sich nicht anlegen:\n%1")
               .arg(QDir::toNativeSeparators(dir));
    return false;
  }
  // Written every start, not only when missing: it doubles as the write test.
  QFile f(QDir(dir).filePath(QString::fromLatin1(kMarkerFile)));
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
    *error = QObject::tr("In den Cache-Ordner kann nicht geschrieben werden:\n%1")
               .arg(QDir::toNativeSeparators(dir));
    return false;
  }
  f.write(QString::fromUtf8(
    "Online-Cache von MViewer -- Spieldateien von Blizzards Download-Servern.\n"
    "Darf gelöscht werden; fehlende Dateien werden beim nächsten Online-Start neu geladen.\n")
            .toUtf8());
#ifdef Q_OS_LINUX
  // One start with sudo leaves files and folders of root's in the cache. The folder itself
  // still passes the test above, but the engine can then neither replace the two tables of
  // the version service nor add downloads -- and reports that as "offline".
  f.close();
  QStringList foreign;
  QDirIterator folders(dir, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
  while (folders.hasNext() && foreign.size() < 5) {
    folders.next();
    if (!folders.fileInfo().isWritable())
      foreign << folders.filePath();
  }
  QDirIterator tables(dir, QStringList() << QStringLiteral("versions") << QStringLiteral("cdns"),
                      QDir::Files, QDirIterator::Subdirectories);
  while (tables.hasNext() && foreign.size() < 5) {
    tables.next();
    if (!tables.fileInfo().isWritable())
      foreign << tables.filePath();
  }
  if (!foreign.isEmpty()) {
    *error = QObject::tr("Im Cache-Ordner liegen Dateien oder Ordner, die dieser Benutzer nicht "
                         "ändern darf – etwa nach einem Start mit sudo:\n%1\n\nAbhilfe: den "
                         "Cache-Ordner löschen oder dem eigenen Benutzer zurückgeben "
                         "(sudo chown -R \"$USER\" \"%2\").")
               .arg(foreign.join(QLatin1Char('\n')), dir);
    return false;
  }
#endif
  return true;
}

bool isOurCache(const QString& dir)
{
  const QDir d(dir);
  return QFile::exists(d.filePath(QString::fromLatin1(kMarkerFile)))
         || QFile::exists(d.filePath(QString::fromLatin1(kOldMarkerFile)));
}

QString cacheDirProblem(const QString& dir)
{
  if (dir.isEmpty())
    return QObject::tr("Kein Cache-Ordner angegeben.");
  // CascLib looks for its build files in the folder it is given and then in every parent
  // (CheckCascBuildFileDirs). Next to a .build.info that finds the installation, not the cache.
  // Walked by name, not with QDir::cdUp(), which refuses to leave a folder that does not exist
  // yet -- and a cache folder about to be created is exactly what gets checked here.
  // From the product folder up: that one is what the engine hands to CascLib, so a cache folder
  // whose "wow" subfolder happens to be an installation is the same mistake one level down.
  const QString start = QDir(dir).absoluteFilePath(QString::fromLatin1(kProduct));
  for (QString path = QDir::cleanPath(start);;) {
    if (QFile::exists(path + QStringLiteral("/.build.info")))
      return QObject::tr("Der Cache darf nicht in einer WoW-Installation liegen (%1) — dort "
                         "würde das Programm die Installation statt des Caches öffnen.")
               .arg(QDir::toNativeSeparators(path));
    const QString parent = QFileInfo(path).path();
    if (parent == path)
      break;
    path = parent;
  }
  // The marker is what lets "Leeren" delete in this folder, so it must never be handed to a
  // folder that came with contents: with --cache or a line in the ini that could be any folder
  // on the machine. Empty, or already ours -- nothing else becomes a cache. Asked here and not
  // only in prepareCache(), so the dialog refuses what the next start would refuse.
  if (takenByOthers(dir))
    return QObject::tr("»%1« enthält bereits andere Dateien und ist kein Cache-Ordner dieses "
                       "Programms (die Datei %2 fehlt). Als Online-Cache dient nur ein leerer "
                       "Ordner — oder einer, den MViewer selbst angelegt hat.")
             .arg(QDir::toNativeSeparators(dir), QString::fromLatin1(kMarkerFile));
  return QString();
}

QString cacheDirFor(const QString& picked)
{
  if (!takenByOthers(picked))
    return QDir::cleanPath(picked);
  // A subfolder of its own -- and the same question asked of that one. An "MViewer-Cache"
  // that is already there and not ours (its marker deleted by hand, or simply somebody's
  // folder of that name) would be refused at the next start, so the next free name is taken.
  const QDir parent(picked);
  QString name = QStringLiteral("MViewer-Cache");
  for (int n = 2; n < 100 && takenByOthers(parent.filePath(name)); ++n)
    name = QStringLiteral("MViewer-Cache-%1").arg(n);
  return QDir::cleanPath(parent.filePath(name));
}

QString completedBuild(const QString& dir)
{
  QFile f(QDir(dir).filePath(QStringLiteral("complete-build.txt")));
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
    return QString();
  return QString::fromUtf8(f.readAll()).trimmed();
}

void setCompletedBuild(const QString& dir, const QString& build)
{
  QFile f(QDir(dir).filePath(QStringLiteral("complete-build.txt")));
  if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
    f.write(build.toUtf8() + "\n");
}

bool clearCache(const QString& dir, QString* error)
{
  if (!QDir(dir).exists())
    return true;
  if (!isOurCache(dir)) {
    *error = QObject::tr("»%1« ist kein Cache-Ordner dieses Programms (die Datei %2 fehlt) — "
                         "gelöscht wird dort nichts.")
               .arg(QDir::toNativeSeparators(dir), QString::fromLatin1(kMarkerFile));
    return false;
  }
  // Entry by entry, and only what the program put there. The marker says the folder is a
  // cache; it does not say that everything in it is: versions before 2.0 wrote it into any
  // folder --cache named, contents and all, and people do save things into folders they find.
  const QDir cache(dir);
  bool ok = true;
  const QString product = cache.filePath(QString::fromLatin1(kProduct));
  const QFileInfo productInfo(product);
  // The names deleted here are CascLib's, and an installation uses the same ones: its "Data"
  // is the game. cacheDirProblem() keeps such a folder from becoming a cache; one marked
  // before that check existed is left alone here.
  if (looksLikeWoWInstall(product)) {
    *error = QObject::tr("»%1« ist eine WoW-Installation und kein Cache — gelöscht wird dort "
                         "nichts.").arg(QDir::toNativeSeparators(product));
    return false;
  }
  if (productInfo.isSymLink())
    ok = removeLink(product);
  for (const QString& path : ownEntries(dir))
    ok = removeEntry(path) && ok;
  QDir().rmdir(product);              // fails while anything else is in it: intended
  if (!ok) {
    *error = QObject::tr("Der Cache ließ sich nicht vollständig löschen. Läuft MViewer "
                         "noch ein zweites Mal?\n%1").arg(QDir::toNativeSeparators(dir));
    return false;
  }

  // The marker goes last and only together with the folder. After a clear that stopped
  // halfway the folder is still recognisably ours and the next attempt finishes the job; and
  // a folder that keeps other people's files keeps the marker too, or the next online start
  // would find it "not empty and not ours" and refuse the cache it used yesterday.
  const QStringList markers = { QString::fromLatin1(kMarkerFile),
                                QString::fromLatin1(kOldMarkerFile) };
  for (const QString& name : cache.entryList(kEverything))
    if (!markers.contains(name, Qt::CaseInsensitive))
      return true;
  for (const QString& name : markers)
    QFile::remove(cache.filePath(name));
  QDir().rmdir(dir);
  return true;
}

quint64 measureCache(const QString& dir, int* files)
{
  quint64 total = 0;
  int n = 0;
  QStringList paths = ownEntries(dir);
  // One marker, whichever is there. A cache from before the rename carries both once it has
  // been used again, and the dialog takes "one file" to mean "only the marker": empty.
  const QString marker = QDir(dir).filePath(QString::fromLatin1(kMarkerFile));
  paths << (QFile::exists(marker) ? marker
                                  : QDir(dir).filePath(QString::fromLatin1(kOldMarkerFile)));
  for (const QString& path : paths) {
    const QFileInfo info(path);
    if (info.isSymLink())
      continue;
    if (info.isFile()) {
      total += (quint64)info.size();
      ++n;
    } else if (info.isDir()) {
      QDirIterator it(path, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot,
                      QDirIterator::Subdirectories);
      while (it.hasNext()) {
        it.next();
        total += (quint64)it.fileInfo().size();
        ++n;
      }
    }
  }
  if (files)
    *files = n;
  return total;
}

qint64 freeBytes(const QString& dir)
{
  // QStorageInfo needs a path that exists; a cache not created yet is measured at the nearest
  // parent that does (by name -- QDir::cdUp() will not leave a folder that does not exist).
  QString path = QDir::cleanPath(QDir(dir).absolutePath());
  while (!QFileInfo::exists(path)) {
    const QString parent = QFileInfo(path).path();
    if (parent == path)
      return -1;
    path = parent;
  }
  const QStorageInfo info(path);
  return info.isValid() ? info.bytesAvailable() : -1;
}

QString formatBytes(quint64 bytes)
{
  const QLocale de(QLocale::German);
  const double kb = 1024.0, mb = kb * 1024.0, gb = mb * 1024.0;
  if (bytes >= (quint64)gb)
    return de.toString(bytes / gb, 'f', 2) + QStringLiteral(" GB");
  if (bytes >= (quint64)mb)
    return de.toString(bytes / mb, 'f', bytes >= 100 * mb ? 0 : 1) + QStringLiteral(" MB");
  if (bytes >= (quint64)kb)
    return de.toString(qRound(bytes / kb)) + QStringLiteral(" KB");
  return de.toString((qulonglong)bytes) + QStringLiteral(" Byte");
}

// --- worker ---------------------------------------------------------------------------------

bool runWhileResponsive(const std::function<bool()>& job, const std::function<void()>& tick,
                        int tickMs)
{
  std::atomic<bool> result(false);
  QThread* worker = QThread::create([&job, &result]() { result = job(); });

  QEventLoop loop;
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, &timer, [&tick]() { tick(); });
  // Queued across threads: a job that finishes before exec() still ends the loop, because the
  // quit waits in this thread's queue until the loop runs.
  QObject::connect(worker, &QThread::finished, &loop, &QEventLoop::quit);
  timer.start(tickMs);
  worker->start();
  if (!worker->isFinished())
    loop.exec();
  worker->wait();
  timer.stop();
  tick();
  delete worker;
  return result;
}

}  // namespace gamesource
