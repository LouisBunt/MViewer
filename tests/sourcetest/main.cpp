// Tests for the data-source layer: the settings a start reads, the command line that
// overrides them, and the cache folder the online mode deletes on request.
//
// Every one of these fails silently in the application. A mis-read ini starts the wrong
// source without a word; a command line that takes a model id for a folder ends a scripted
// run with "keine WoW-Installation"; and a "Leeren" that does not insist on its marker file
// deletes whatever folder it was pointed at.
//
// QtCore only: no network, no game data, no display.
//
//   sourcetest
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <cstdio>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QThread>

#include "GameSource.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
      failures++;                                                          \
    }                                                                      \
  } while (0)

void touch(const QString& path)
{
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  f.open(QIODevice::WriteOnly);
  f.write("x");
}

void writeIni(const QString& text)
{
  QDir().mkpath("userSettings");
  QFile::remove(QString::fromLatin1(gamesource::kSettingsFile));
  QFile f(QString::fromLatin1(gamesource::kSettingsFile));
  f.open(QIODevice::WriteOnly | QIODevice::Text);
  f.write(text.toUtf8());
}

// --- settings ---------------------------------------------------------------------------------
void testSettings(const QString& root)
{
  // A machine that never ran the program: nothing is known, the caller has to ask.
  QFile::remove(QString::fromLatin1(gamesource::kSettingsFile));
  CHECK(gamesource::load().kind == GameSource::None);
  CHECK(gamesource::isRegion(gamesource::load().region));
  CHECK(gamesource::isDataLocale(gamesource::load().locale));

  // An ini from before the online mode: only game/installFolder. It must keep meaning "local"
  // -- updating the program must not turn a working setup into a question.
  const QString wow = root + "/World of Warcraft";
  touch(wow + "/.build.info");
  writeIni(QString("[game]\ninstallFolder=%1\n").arg(wow));
  GameSource old = gamesource::load();
  CHECK(old.kind == GameSource::Local);
  CHECK(old.folder == wow);
  CHECK(gamesource::installFolder() == wow);

  // The remembered folder is gone (WoW uninstalled, drive not mounted): None, not Local with a
  // dead path, so the start asks instead of failing -- and the folder is still there to show.
  writeIni(QString("[game]\ninstallFolder=%1\n").arg(root + "/Gone"));
  old = gamesource::load();
  CHECK(old.kind == GameSource::None);
  CHECK(old.folder == root + "/Gone");
  CHECK(gamesource::installFolder().isEmpty());

  // Round trip of an online source, and the WoW folder surviving next to it: someone online
  // with WoW on another drive still installs the MVLink addon there.
  writeIni(QString("[game]\ninstallFolder=%1\n").arg(wow));
  GameSource on;
  on.kind = GameSource::Online;
  on.region = "kr";
  on.locale = "koKR";
  on.cacheDir = root + "/cache";
  gamesource::save(on);
  const GameSource back = gamesource::load();
  CHECK(back.kind == GameSource::Online);
  CHECK(back.region == "kr");
  CHECK(back.locale == "koKR");
  CHECK(back.cacheDir == root + "/cache");
  CHECK(gamesource::installFolder() == wow);
  CHECK(gamesource::sameSource(back, on));

  // The default cache is stored as empty, so a moved installation keeps finding its own.
  on.cacheDir = gamesource::defaultCacheDir();
  gamesource::save(on);
  {
    QFile f(QString::fromLatin1(gamesource::kSettingsFile));
    f.open(QIODevice::ReadOnly | QIODevice::Text);
    CHECK(!QString::fromUtf8(f.readAll()).contains(gamesource::defaultCacheDir()));
  }
  CHECK(gamesource::load().cacheDir == gamesource::defaultCacheDir());

  // Garbage in the ini falls back to a valid default instead of reaching the engine, which
  // would refuse the locale and the open with it.
  writeIni("[game]\nsource=online\n[online]\nregion=moon\nlocale=de_DE\n");
  const GameSource bad = gamesource::load();
  CHECK(bad.kind == GameSource::Online);
  CHECK(gamesource::isRegion(bad.region));
  CHECK(gamesource::isDataLocale(bad.locale));

  // Scheduled clear: set, read, removed.
  gamesource::setPendingClear(root + "/cache/");
  CHECK(gamesource::pendingClear() == QDir::cleanPath(root + "/cache"));
  gamesource::setPendingClear(QString());
  CHECK(gamesource::pendingClear().isEmpty());
}

// --- the command line -------------------------------------------------------------------------
void testArguments(const QString& root)
{
  using gamesource::parseArguments;

  // The documented form: folder, then model.
  auto a = parseArguments({"D:/World of Warcraft", "917116", "--shot", "x.png"});
  CHECK(a.folder == "D:/World of Warcraft");
  CHECK(a.modelId == 917116u);
  CHECK(!a.online);

  // A model alone. This used to be read as a WoW folder named "917116" and ended in
  // "keine WoW-Installation" -- the 3D-print example in LIESMICH.txt does exactly this.
  a = parseArguments({"917116", "--print-height", "180", "--export", "STL,C:/figur.stl"});
  CHECK(a.folder.isEmpty());
  CHECK(a.modelId == 917116u);

  // ... unless a folder of that name really exists.
  QDir().mkpath(root + "/12345");
  const QString cwd = QDir::currentPath();
  QDir::setCurrent(root);
  a = parseArguments({"12345"});
  CHECK(a.folder == "12345");
  CHECK(a.modelId == 0u);
  QDir::setCurrent(cwd);

  // Flags are never positional.
  a = parseArguments({"--shot", "x.png"});
  CHECK(a.folder.isEmpty() && a.modelId == 0u);

  // --online with and without a region; --locale and --cache.
  a = parseArguments({"--online"});
  CHECK(a.online && a.region.isEmpty());
  a = parseArguments({"917116", "--online", "EU", "--locale", "enUS", "--cache", root + "/c"});
  CHECK(a.online);
  CHECK(a.region == "eu");
  CHECK(a.locale == "enUS");
  CHECK(a.cacheDir == QDir::cleanPath(root + "/c"));
  CHECK(a.modelId == 917116u);
  CHECK(a.notes.isEmpty());

  // China: not in the dialog, accepted here.
  a = parseArguments({"--online", "cn"});
  CHECK(a.region == "cn");

  // Wrong values are reported and ignored, never passed on.
  a = parseArguments({"--online", "de", "--locale", "de_DE"});
  CHECK(a.online);
  CHECK(a.region.isEmpty());
  CHECK(a.locale.isEmpty());
  CHECK(a.notes.size() == 2);

  // --online followed directly by another flag takes no value from it.
  a = parseArguments({"--online", "--shot", "x.png"});
  CHECK(a.online && a.region.isEmpty() && a.notes.isEmpty());

  // A folder and --online: the flag wins, and the trace says the folder is unused.
  a = parseArguments({"D:/World of Warcraft", "--online"});
  CHECK(a.online);
  CHECK(!a.notes.isEmpty());

  // --cache names a folder that already holds other things: the cache gets its own subfolder
  // in it, as it does when the same folder is picked in the dialog. This is the route a
  // shortcut or a script takes, and it used to take the folder over as it was.
  const QString photos = root + "/Fotos";
  touch(photos + "/urlaub.jpg");
  GameSource fromArgs = gamesource::applyArguments(
    GameSource(), parseArguments({"--online", "--cache", photos}));
  CHECK(fromArgs.cacheDir == QDir::cleanPath(photos + "/MViewer-Cache"));
  // A folder that does not exist yet, and an empty one, are used as they are.
  fromArgs = gamesource::applyArguments(
    GameSource(), parseArguments({"--online", "--cache", root + "/neu/cache"}));
  CHECK(fromArgs.cacheDir == QDir::cleanPath(root + "/neu/cache"));
  CHECK(!QDir(root + "/neu").exists());              // resolving the path creates nothing
  QDir().mkpath(root + "/leer");
  fromArgs = gamesource::applyArguments(
    GameSource(), parseArguments({"--online", "--cache", root + "/leer"}));
  CHECK(fromArgs.cacheDir == QDir::cleanPath(root + "/leer"));

  // Applying: the command line wins for this run and changes nothing on disk.
  GameSource saved;
  saved.kind = GameSource::Local;
  saved.folder = "D:/WoW";
  saved.region = "eu";
  saved.locale = "deDE";
  saved.cacheDir = root + "/cache";
  GameSource run = gamesource::applyArguments(saved, parseArguments({"--online", "us"}));
  CHECK(run.kind == GameSource::Online);
  CHECK(run.region == "us");
  CHECK(run.locale == "deDE");
  run = gamesource::applyArguments(saved, parseArguments({"E:/Other WoW"}));
  CHECK(run.kind == GameSource::Local && run.folder == "E:/Other WoW");
  run = gamesource::applyArguments(saved, parseArguments({"917116"}));
  CHECK(run.kind == GameSource::Local && run.folder == "D:/WoW");
}

// --- the cache folder -------------------------------------------------------------------------
void testCache(const QString& root)
{
  QString err;

  // Not ours: no marker, nothing deleted.
  const QString foreign = root + "/Documents";
  touch(foreign + "/important.txt");
  CHECK(!gamesource::clearCache(foreign, &err));
  CHECK(!err.isEmpty());
  CHECK(QFile::exists(foreign + "/important.txt"));
  // Picked as the cache location, it gets a subfolder instead of being taken over.
  CHECK(gamesource::cacheDirFor(foreign) == QDir::cleanPath(foreign + "/MViewer-Cache"));

  // ... and it cannot BECOME ours either. prepareCache() used to drop the marker into whatever
  // folder it was given -- "--cache D:\Fotos" or one line in the ini -- and from then on
  // "Leeren" had permission to delete it. Refused, with a reason, and nothing written.
  err.clear();
  CHECK(!gamesource::prepareCache(foreign, &err));
  CHECK(!err.isEmpty());
  CHECK(!gamesource::isOurCache(foreign));
  CHECK(QDir(foreign).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden)
          == QStringList{"important.txt"});
  CHECK(!gamesource::clearCache(foreign, &err));
  CHECK(QFile::exists(foreign + "/important.txt"));
  // A single hidden file is contents too.
  const QString hidden = root + "/OnlyHidden";
  touch(hidden + "/.keep");
  CHECK(!gamesource::prepareCache(hidden, &err));
  CHECK(gamesource::cacheDirFor(hidden) == QDir::cleanPath(hidden + "/MViewer-Cache"));
  // What cacheDirFor() answers is what prepareCache() takes: the two must never disagree, or
  // a folder picked in the dialog fails at the next start.
  CHECK(gamesource::prepareCache(gamesource::cacheDirFor(foreign), &err));
  CHECK(gamesource::isOurCache(foreign + "/MViewer-Cache"));
  CHECK(QFile::exists(foreign + "/important.txt"));
  // The dialog asks cacheDirProblem() before it saves a folder, the start asks prepareCache():
  // one answer, or the dialog saves what the next start ends on with "nicht nutzbar".
  CHECK(!gamesource::cacheDirProblem(foreign).isEmpty());
  CHECK(!gamesource::cacheDirProblem(hidden).isEmpty());
  CHECK(gamesource::cacheDirProblem(foreign + "/MViewer-Cache").isEmpty());   // ours by now
  CHECK(gamesource::cacheDirProblem(root + "/not-there-yet").isEmpty());
  // The subfolder is asked the same question as the folder. An "MViewer-Cache" that is there
  // already and is not a cache -- this one used to be returned, and then refused at the start
  // -- is passed over for the next free name.
  const QString album = root + "/Album";
  touch(album + "/photo.jpg");
  touch(album + "/MViewer-Cache/old.bin");
  CHECK(!gamesource::cacheDirProblem(album + "/MViewer-Cache").isEmpty());
  CHECK(gamesource::cacheDirFor(album) == QDir::cleanPath(album + "/MViewer-Cache-2"));
  touch(album + "/MViewer-Cache-2/also-theirs.bin");
  CHECK(gamesource::cacheDirFor(album) == QDir::cleanPath(album + "/MViewer-Cache-3"));
  err.clear();
  CHECK(gamesource::prepareCache(gamesource::cacheDirFor(album), &err));
  CHECK(err.isEmpty());
  // Once that one is the cache, picking the folder again finds it again ...
  CHECK(gamesource::cacheDirFor(album) == QDir::cleanPath(album + "/MViewer-Cache-3"));
  // ... and a subfolder that IS ours is taken before any numbered one.
  QFile::remove(album + "/MViewer-Cache/old.bin");
  touch(album + "/MViewer-Cache/MVIEWER-CACHE.txt");
  CHECK(gamesource::cacheDirFor(album) == QDir::cleanPath(album + "/MViewer-Cache"));
  CHECK(QFile::exists(album + "/photo.jpg"));
  CHECK(QFile::exists(album + "/MViewer-Cache-2/also-theirs.bin"));
  // A cache whose marker somebody deleted is a folder with contents like any other: refused
  // by both, and picked in the dialog it gets a subfolder.
  const QString unmarked = root + "/unmarked";
  touch(unmarked + "/wow/versions");
  touch(unmarked + "/complete-build.txt");
  CHECK(!gamesource::cacheDirProblem(unmarked).isEmpty());
  CHECK(!gamesource::prepareCache(unmarked, &err));
  CHECK(!gamesource::isOurCache(unmarked));
  CHECK(gamesource::prepareCache(gamesource::cacheDirFor(unmarked), &err));
  CHECK(QFile::exists(unmarked + "/wow/versions"));
  // An empty folder that exists, and one that does not: both become the cache as they are.
  QDir().mkpath(root + "/empty");
  CHECK(gamesource::prepareCache(root + "/empty", &err));
  CHECK(gamesource::prepareCache(root + "/fresh/cache", &err));
  CHECK(gamesource::isOurCache(root + "/empty") && gamesource::isOurCache(root + "/fresh/cache"));

  // A folder that carries the marker AND other people's files. Versions before 2.0 produced
  // exactly this (the marker went into any folder), and "Leeren" then deleted the lot. Now it
  // deletes what the program wrote -- by name, under "wow" -- and nothing else.
  const QString mixed = root + "/Fotos-2019";
  touch(mixed + "/MVIEWER-CACHE.txt");
  touch(mixed + "/complete-build.txt");
  touch(mixed + "/wow/versions");
  touch(mixed + "/wow/cdns");
  touch(mixed + "/wow/tactkeys.txt");
  touch(mixed + "/wow/tactkeys.txt.etag");
  touch(mixed + "/wow/cdns.part");                   // CascLib, interrupted
  touch(mixed + "/wow/config/12/34/1234abcd");
  touch(mixed + "/wow/data/ab/cd/abcd0123.index");
  touch(mixed + "/wow/patch/ab/cd/abcd0123");
  touch(mixed + "/wow/indices/abcd0123.index");
  touch(mixed + "/wow/screenshot.jpg");              // theirs, inside "our" subfolder
  // Theirs as well: names that only begin like one of ours. Six letters or digits after the
  // dot used to pass for a temporary file of QSaveFile, and these were deleted.
  const QStringList lookalikes = {
    "cdns.backup", "cdns.tar.gz", "data.part", "tactkeys.txt.backup", "tactkeys.txt.etag.part",
    "tactkeys.txt.sample", "versions.123456", "versions.AbCdEf", "versions.backup",
    "versions.docx", "versions.sqlite",
  };
  for (const QString& name : lookalikes)
    touch(mixed + "/wow/" + name);
  touch(mixed + "/Urlaub/strand.jpg");
  touch(mixed + "/data/steuer.xlsx");                // "data" outside wow/ is not CascLib's
  touch(mixed + "/notiz.txt");
  // Measured is what a clear frees: the eleven files of ours (marker, build note, four files
  // and one interrupted download under wow/, one file in each of the four folders), not the
  // fifteen of theirs.
  int mixedFiles = 0;
  CHECK(gamesource::measureCache(mixed, &mixedFiles) == 11u);
  CHECK(mixedFiles == 11);
  err.clear();
  CHECK(gamesource::clearCache(mixed, &err));
  CHECK(err.isEmpty());
  // The marker alone is left of ours, which the dialog shows as "leer".
  CHECK(gamesource::measureCache(mixed, &mixedFiles) == 1u);
  CHECK(mixedFiles == 1);
  CHECK(QFile::exists(mixed + "/Urlaub/strand.jpg"));
  CHECK(QFile::exists(mixed + "/data/steuer.xlsx"));
  CHECK(QFile::exists(mixed + "/notiz.txt"));
  CHECK(QFile::exists(mixed + "/wow/screenshot.jpg"));
  for (const QString& name : lookalikes)
    CHECK(QFile::exists(mixed + "/wow/" + name));
  QStringList left = QDir(mixed + "/wow").entryList(QDir::AllEntries | QDir::NoDotAndDotDot
                                                    | QDir::Hidden);
  QStringList expected = lookalikes;
  expected << "screenshot.jpg";
  left.sort();
  expected.sort();
  CHECK(left == expected);
  CHECK(!QFile::exists(mixed + "/complete-build.txt"));
  // It keeps the marker, so it stays the cache it was: the next online start must not find
  // yesterday's cache folder "not empty and not ours".
  CHECK(gamesource::isOurCache(mixed));
  CHECK(gamesource::prepareCache(mixed, &err));
  CHECK(gamesource::completedBuild(mixed).isEmpty());
  CHECK(gamesource::clearCache(mixed, &err));        // and a second clear is as harmless
  CHECK(QFile::exists(mixed + "/notiz.txt"));

  // Ours by name but not by kind. The engine's "versions" is a file and its "data" a folder;
  // a folder called "versions" is somebody's folder, and it used to be deleted with all that
  // was in it.
  const QString kinds = root + "/Sammlung";
  touch(kinds + "/MVIEWER-CACHE.txt");
  const QStringList theirs = {
    "/wow/versions/v1/doc.txt", "/wow/cdns/liste.txt", "/wow/tactkeys.txt/notes/a.txt",
    "/wow/tactkeys.txt.etag/x.txt", "/wow/cdns.part/keep/keep.txt",
    "/wow/versions.part/keep.txt", "/wow/versions.folder/keep.txt",
    "/complete-build.txt/user/file.txt",
    "/wow/data", "/wow/config", "/wow/indices", "/wow/patch",     // files named like folders
  };
  for (const QString& path : theirs)
    touch(kinds + path);
  int kindFiles = 0;
  CHECK(gamesource::measureCache(kinds, &kindFiles) == 1u);      // the marker and nothing else
  CHECK(kindFiles == 1);
  err.clear();
  CHECK(gamesource::clearCache(kinds, &err));
  CHECK(err.isEmpty());
  for (const QString& path : theirs)
    CHECK(QFile::exists(kinds + path));
  CHECK(gamesource::isOurCache(kinds));
  // Ours in name AND kind still goes, next to them and in whatever case the file system
  // reports the name.
  QFile::remove(kinds + "/wow/indices");
  QFile::remove(kinds + "/wow/patch");
  touch(kinds + "/wow/Indices/abcd0123.index");
  touch(kinds + "/wow/Patch/ab/abcd0123");
  CHECK(gamesource::measureCache(kinds, &kindFiles) == 3u);
  CHECK(gamesource::clearCache(kinds, &err));
  CHECK(!QDir(kinds + "/wow/Indices").exists());
  CHECK(!QDir(kinds + "/wow/Patch").exists());
  CHECK(QFile::exists(kinds + "/wow/data"));
  CHECK(QFile::exists(kinds + "/wow/versions/v1/doc.txt"));

  // A marked folder whose "wow" subfolder is an installation: CascLib's folder names are the
  // game's own ("Data"), so nothing is deleted there at all -- and such a folder is no longer
  // accepted as a cache in the first place.
  const QString games = root + "/Spiele";
  touch(games + "/MVIEWER-CACHE.txt");
  touch(games + "/wow/.build.info");
  touch(games + "/wow/data/data.001");
  touch(games + "/wow/versions");
  err.clear();
  CHECK(!gamesource::clearCache(games, &err));
  CHECK(!err.isEmpty());
  CHECK(QFile::exists(games + "/wow/data/data.001"));
  CHECK(QFile::exists(games + "/wow/versions"));
  CHECK(!gamesource::cacheDirProblem(games).isEmpty());
  CHECK(!gamesource::prepareCache(games, &err));

#ifndef Q_OS_WIN
  // An entry of ours that is a link is removed as a link. Followed, the delete would empty
  // the folder it points to, which was never part of the cache.
  const QString outside = root + "/Elsewhere";
  touch(outside + "/keep/me.txt");
  const QString linked = root + "/linked-cache";
  touch(linked + "/MVIEWER-CACHE.txt");
  QDir().mkpath(linked + "/wow");
  CHECK(QFile::link(outside, linked + "/wow/data"));
  CHECK(gamesource::clearCache(linked, &err));
  CHECK(QFile::exists(outside + "/keep/me.txt"));
  CHECK(!QDir(linked).exists());
  // The same for the product folder itself.
  touch(linked + "/MVIEWER-CACHE.txt");
  CHECK(QFile::link(outside, linked + "/wow"));
  CHECK(gamesource::clearCache(linked, &err));
  CHECK(QFile::exists(outside + "/keep/me.txt"));
  CHECK(!QDir(linked).exists());
  // A link under the name of one of our files, and one that points nowhere: both go, as
  // links, and the folder is free again.
  touch(linked + "/MVIEWER-CACHE.txt");
  QDir().mkpath(linked + "/wow");
  CHECK(QFile::link(outside + "/keep/me.txt", linked + "/wow/versions"));
  CHECK(QFile::link(root + "/no/such/folder", linked + "/wow/data"));
  CHECK(QFile::link(outside, linked + "/wow/cdns"));
  CHECK(gamesource::clearCache(linked, &err));
  CHECK(QFile::exists(outside + "/keep/me.txt"));
  CHECK(!QDir(linked).exists());
#endif

  // A cache from before the rename carries only the old marker, and is still ours.
  const QString older = root + "/old-cache";
  touch(older + "/MODELVIEWER-CACHE.txt");
  touch(older + "/wow/versions");
  CHECK(gamesource::isOurCache(older));
  CHECK(gamesource::cacheDirFor(older) == QDir::cleanPath(older));
  CHECK(gamesource::clearCache(older, &err));
  CHECK(!QDir(older).exists());
  // Used again, such a cache carries both markers. They count as the one file the dialog
  // takes for "only the marker": after a clear that leaves somebody's file behind, the dialog
  // has to say "leer" and not offer to clear two bytes.
  touch(older + "/MODELVIEWER-CACHE.txt");
  touch(older + "/wow/versions");
  touch(older + "/meins.txt");
  CHECK(gamesource::prepareCache(older, &err));
  CHECK(QFile::exists(older + "/MVIEWER-CACHE.txt"));
  CHECK(QFile::exists(older + "/MODELVIEWER-CACHE.txt"));
  int olderFiles = 0;
  gamesource::measureCache(older, &olderFiles);
  CHECK(olderFiles == 2);                            // one marker, one version table
  CHECK(gamesource::clearCache(older, &err));
  gamesource::measureCache(older, &olderFiles);
  CHECK(olderFiles == 1);
  CHECK(QFile::exists(older + "/meins.txt"));
  // With nothing of anybody else's left, both markers go and the folder with them.
  QFile::remove(older + "/meins.txt");
  CHECK(gamesource::clearCache(older, &err));
  CHECK(!QDir(older).exists());

  // Inside a WoW installation, CascLib would find the installation's .build.info first.
  const QString wow = root + "/World of Warcraft";
  touch(wow + "/.build.info");
  CHECK(!gamesource::cacheDirProblem(wow + "/cdn-cache").isEmpty());
  CHECK(!gamesource::cacheDirProblem(wow + "/two/levels/down").isEmpty());   // not created yet
  CHECK(!gamesource::prepareCache(wow + "/cdn-cache", &err));
  CHECK(!QDir(wow + "/cdn-cache").exists());

  // Ours: marked, measured, cleared.
  const QString cache = root + "/cdn-cache";
  CHECK(gamesource::cacheDirProblem(cache).isEmpty());
  CHECK(gamesource::prepareCache(cache, &err));
  CHECK(gamesource::isOurCache(cache));
  CHECK(gamesource::cacheDirFor(cache) == QDir::cleanPath(cache));
  touch(cache + "/wow/versions");
  touch(cache + "/wow/data/ab/cd/abcd0123");
  int files = 0;
  CHECK(gamesource::measureCache(cache, &files) > 0);
  CHECK(files == 3);
  // The completed build lives in the cache, so "Leeren" resets it without bookkeeping.
  CHECK(gamesource::completedBuild(cache).isEmpty());
  gamesource::setCompletedBuild(cache, "12.1.0.69933");
  CHECK(gamesource::completedBuild(cache) == "12.1.0.69933");
  CHECK(gamesource::prepareCache(cache, &err));      // a later start keeps it
  CHECK(gamesource::completedBuild(cache) == "12.1.0.69933");
  CHECK(gamesource::freeBytes(cache) > 0);
  CHECK(gamesource::freeBytes(cache + "/not/yet/created") > 0);
  CHECK(gamesource::clearCache(cache, &err));
  CHECK(!QDir(cache).exists());
  CHECK(gamesource::clearCache(cache, &err));        // nothing there: nothing to do

  CHECK(gamesource::formatBytes(1331439862ull) == QString::fromUtf8("1,24 GB"));
  CHECK(gamesource::formatBytes(398458880ull) == QString::fromUtf8("380 MB"));
  CHECK(gamesource::formatBytes(12u * 1024u) == QString::fromUtf8("12 KB"));
  // The sizes the dialog, the splash and the free-space warning announce.
  CHECK(gamesource::formatBytes(gamesource::kFirstStartBytes) == QString::fromUtf8("400 MB"));
  CHECK(gamesource::formatBytes(gamesource::kPatchBytes) == QString::fromUtf8("280 MB"));
}

// --- the data language ------------------------------------------------------------------------
void testLocales()
{
  // The display language decides, in the forms Windows reports it.
  CHECK(gamesource::dataLocaleFor("de-DE") == "deDE");
  CHECK(gamesource::dataLocaleFor("de-CH") == "deDE");
  CHECK(gamesource::dataLocaleFor("en-US") == "enUS");
  CHECK(gamesource::dataLocaleFor("en-GB") == "enGB");
  CHECK(gamesource::dataLocaleFor("fr-FR") == "frFR");
  CHECK(gamesource::dataLocaleFor("es-ES") == "esES");
  CHECK(gamesource::dataLocaleFor("es-MX") == "esMX");
  CHECK(gamesource::dataLocaleFor("pt-BR") == "ptBR");
  CHECK(gamesource::dataLocaleFor("ko-KR") == "koKR");
  CHECK(gamesource::dataLocaleFor("zh-TW") == "zhTW");
  CHECK(gamesource::dataLocaleFor("zh-Hant-HK") == "zhTW");
  CHECK(gamesource::dataLocaleFor("zh-CN") == "zhCN");
  // A language the game has no data for, or none reported at all: English (US).
  CHECK(gamesource::dataLocaleFor("ja-JP") == "enUS");
  CHECK(gamesource::dataLocaleFor(QString()) == "enUS");
  // Whatever this machine reports, the defaults are values the engine takes.
  CHECK(gamesource::isDataLocale(gamesource::defaultLocale()));
  CHECK(gamesource::isRegion(gamesource::defaultRegion()));
}

// --- the worker -------------------------------------------------------------------------------
void testWorker()
{
  // The job runs elsewhere, the ticks here, and the result comes back.
  int ticks = 0;
  const Qt::HANDLE mainThread = QThread::currentThreadId();
  Qt::HANDLE jobThread = nullptr;
  const bool r = gamesource::runWhileResponsive(
    [&jobThread]() { jobThread = QThread::currentThreadId(); QThread::msleep(350); return true; },
    [&ticks]() { ++ticks; }, 50);
  CHECK(r);
  CHECK(jobThread != nullptr && jobThread != mainThread);
  CHECK(ticks >= 4);                 // ~7 while running, and the final one

  // A job that is done before the loop starts must not hang it.
  ticks = 0;
  CHECK(!gamesource::runWhileResponsive([]() { return false; }, [&ticks]() { ++ticks; }, 50));
  CHECK(ticks >= 1);
}

}  // namespace

int main(int argc, char** argv)
{
  QCoreApplication app(argc, argv);
  QTemporaryDir root;
  // The settings path is relative, exactly as in the application.
  QDir::setCurrent(root.path());

  testSettings(root.path());
  testArguments(root.path());
  testCache(root.path());
  testLocales();
  testWorker();

  if (failures == 0)
    std::printf("sourcetest: all checks passed\n");
  else
    std::printf("sourcetest: %d check(s) FAILED\n", failures);
  return failures;
}
