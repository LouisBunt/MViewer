// Entry point. Links core.dll/wow.dll unchanged, initialises CASC the same way the
// wx front-end does, then hands the mounted game data to MainWindow.
//
//   MViewer.exe [<wow-install-folder>] [<fileDataId>] [options]
//   MViewer.exe [<fileDataId>] --online [<region>] [options]
//
// Example:
//   MViewer.exe "C:\Program Files (x86)\World of Warcraft" 1000001
//   MViewer.exe 1000001 --online eu --locale enUS
//
// Both arguments are optional: the data source -- an install folder, or Blizzard's CDN with a
// local cache -- is remembered between runs, and the user is asked when there is none.

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <memory>

#include <QApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QPalette>
#include <QRegularExpression>
#include <QScreen>
#include <QStyleFactory>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QImage>
#include <QLabel>
#include <QNetworkProxyFactory>
#include <QPainter>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSettings>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QIcon>
#include <QInputDialog>
#include <QMenu>
#include <QAction>
#include <QClipboard>
#include <QCursor>
#include <QDesktopServices>
#include <QJsonArray>
#include <QJsonObject>
#include <QMessageBox>
#include <QStandardPaths>
#include <QString>
#include <QUrl>
#include <QVBoxLayout>

#include "GLHost.h"
#include "GameSource.h"
#include "LoadingSplash.h"
#include "MViewerStyle.h"
#include "Theme.h"
#include "BlenderAddonInstaller.h"
#include "Catalog.h"
#include "CharacterPanel.h"
#include "ExportController.h"
#include "Handover.h"
#include "IconCache.h"
#include "InspectorTabs.h"
#include "ItemBrowser.h"
#include "PrintPanel.h"
#include "SafeStart.h"
#include "MVLinkCode.h"
#include "NpcBrowser.h"
#include "MenuController.h"
#include "SourceDialog.h"
#include "TimelinePanel.h"
#include "MainWindow.h"
#ifdef Q_OS_LINUX
#include <clocale>

#include "LinuxPlatform.h"
#endif

#include "Game.h"
#include "GameFile.h"
#include "GlobalSettings.h"
#include "logger/LogOutputFile.h"
#include "logger/Logger.h"
#include "CharTexture.h"
#include "RaceInfos.h"
#include "WoWDatabase.h"
#include "WoWFolder.h"
#include "WoWModel.h"
#include "database.h"

// Append a stage marker to a file. The window never appears while the game data
// is loading, so this is the only way to see which call blocks.
static void trace(const QString& stage)
{
  // Was a hardcoded path under the development checkout, which meant the trace
  // silently went nowhere on any other machine -- exactly where it would be useful.
  static bool dirReady = false;
  if (!dirReady) {
    QDir().mkpath("userSettings");
    dirReady = true;
  }
  QFile f("userSettings/qt-frontend-trace.txt");
  if (f.open(QIODevice::Append | QIODevice::Text)) {
    QTextStream(&f) << QDateTime::currentDateTime().toString("HH:mm:ss.zzz")
                    << "  " << stage << "\n";
  }
}

// --- where the game data comes from ------------------------------------------
//
// The wx front-end asks through ClientChoiceDialog. This is the smaller equivalent: remember
// the source, and ask only when there is none. The source is a WoW installation or -- for
// people without one -- Blizzard's CDN with a cache folder in between (GameSource.h).
//
// The settings live in their own file, userSettings/qt-frontend.ini, on purpose: the wx
// front-end's Config.ini is written by wx's own config machinery, and rewriting it through
// QSettings would reformat keys this build does not own.

static const char* kDefaultFolder = "C:/Program Files (x86)/World of Warcraft";

// The arguments after the program name. From QCoreApplication rather than argv: on Windows it
// reads the wide command line, so a folder or a --cache path outside the ANSI code page
// arrives intact instead of with question marks.
static QStringList argList()
{
  return QCoreApplication::arguments().mid(1);
}

// True when the run is driven by a script (--shot / --export and friends). A modal dialog
// there would block forever instead of failing, so those runs report to the trace and exit.
static bool g_scripted = false;
#ifdef Q_OS_LINUX
// A scripted run in which an export or the 3D view failed ends with a status other than 0, so
// that a smoke test can rely on it. (On Windows such a run ends with 0, as it always did.)
static bool g_scriptFailed = false;
#endif

// The source this run uses -- for the error texts, which differ between a folder and the CDN.
static GameSource g_source;

// Set by "Jetzt neu starten" (menu) and by the start-up error box: main() starts a fresh
// process once this one has shut down, because CASC is mounted once per process.
static bool g_restart = false;

// Where this run's game data comes from. In order: the command line (a folder, or --online),
// the settings, a WoW installation at the default path, and finally the first-start dialog.
// kind == None means there is none: the dialog was closed, or a scripted run found nothing.
//
// A folder on the command line is taken as given and never second-guessed with a dialog:
// --shot and --export are used from scripts, and a modal dialog there would hang the run
// instead of failing it.
static GameSource resolveGameSource(LoadingSplash* splash, const gamesource::Arguments& args)
{
  GameSource src = gamesource::applyArguments(gamesource::load(), args);
  if (src.kind != GameSource::None) {
    trace("game data source: " + gamesource::describe(src));
    return src;
  }

  // Nothing remembered, or the remembered folder is gone. The default path first, silently:
  // someone who has WoW where Battle.net puts it never sees a question -- exactly as before.
#ifdef Q_OS_LINUX
  // There is no such fixed path on Linux; the game sits in a Wine prefix (LinuxPlatform.h).
  const QString folder = linuxplatform::findWoWInstall();
#else
  const QString folder = QString::fromLatin1(kDefaultFolder);
#endif
  if (gamesource::looksLikeWoWInstall(folder)) {
    src.kind = GameSource::Local;
    src.folder = folder;
    gamesource::save(src);
    trace("game folder at the default path, remembered: " + folder);
    return src;
  }

  if (g_scripted) {
    trace("no game data source, and a scripted run asks no questions -- pass a folder or --online");
    return GameSource();
  }

  // The splash would sit on top of the dialog; it comes back once there is an answer.
  trace("no installation found -- asking where the game data should come from");
  splash->hide();
  SourceDialog dlg(SourceDialog::FirstRun, src, false);
  const bool answered = dlg.exec() == QDialog::Accepted;
  splash->show();
  if (!answered)
    return GameSource();
  src = dlg.chosen();
  gamesource::save(src);
  trace("game data source chosen: " + gamesource::describe(src));
  return src;
}

// The source dialog from an error box: the way out of a start that cannot work -- the wrong
// folder, or the online mode on a machine without internet -- without editing the ini.
// True when a new source was saved; the caller restarts.
static bool offerSourceChange()
{
  SourceDialog dlg(SourceDialog::Switch, g_source, false);
  if (dlg.exec() != QDialog::Accepted)
    return false;
  gamesource::save(dlg.chosen());
  trace("game data source changed after a failed start: " + gamesource::describe(dlg.chosen()));
  return true;
}

// The application's whole look, installed in one place and in one order.
//
// The order matters and is not obvious. Fonts have to be loaded before anything measures a
// string; the style has to be set before the palette, because setStyle() re-applies the style's
// standard palette over whatever was there; and the stylesheet comes last, because a widget with
// a stylesheet ignores setPalette() and setFont() afterwards.
//
// What this replaces: a Fusion palette of six hardcoded greys, a window-wide stylesheet whose
// main job was undoing its own cascade for dialogs, and roughly twenty-five per-widget
// stylesheet strings across seven files.
static void applyTheme(QApplication& app, double scale, bool scripted)
{
  ui::setScale(scale);
  fx::setEnabled(!scripted);   // a scripted run must photograph a settled frame

  if (!typo::loadFonts())
    trace("theme: a bundled font is missing from the resources -- falling back to system faces");
  trace(QString("theme: ui=%1 mono=%2 display=%3 scale=%4")
          .arg(typo::uiFamily()).arg(typo::monoFamily()).arg(typo::displayFamily())
          .arg(ui::scale()));

  app.setStyle(new MViewerStyle(QStyleFactory::create("Fusion")));
  app.setPalette(Theme::palette());
  app.setFont(typo::font(typo::Body));
  app.setStyleSheet(Theme::sheet());
}

// The first start builds the database from DB2 (~20 s) and even a warm start reads a
// ~148 MB listfile -- all of it before the window exists. Without this the user
// launches the app and nothing at all appears. A splash with stage messages is the
// honest fix here; threading the whole start is not: GAMEDIRECTORY/GAMEDATABASE are unlocked
// globals and the GL context belongs to the UI thread. The one exception is the online open
// (mountOnline below), which runs alone while this thread only draws the splash.
static void splashStage(LoadingSplash* splash, QApplication& app, const QString& text)
{
  if (!splash)
    return;
  splash->setStage(text);
  app.processEvents();
}

// Startup failures the user has to be TOLD about. They all mean the same thing in practice
// -- the folder is not a usable WoW installation -- and picking the wrong folder is the
// single most likely thing to go wrong on a first run.
//
// This used to write into a QLabel that was never parented, laid out or shown, so the app
// put up an empty window for three seconds and quit without a word. A message box costs one
// dialog and turns a dead end into an instruction.
static int fatalStart(LoadingSplash* splash, QWidget* win, const QString& what,
                      const QString& detail)
{
  if (splash)
    splash->close();
  trace("FATAL: " + what + (detail.isEmpty() ? QString() : " -- " + detail));

  if (g_scripted) {
    if (win)
      win->close();
    return 1;
  }

  QMessageBox box(QMessageBox::Critical, QString(WMV_APP_NAME), what, QMessageBox::Ok);
  if (g_source.kind == GameSource::Online) {
    box.setInformativeText(
        QObject::tr("Im Online-Modus kommen die Spieldaten von Blizzards Download-Servern "
                    "(Region %1) und werden unter\n%2\nzwischengespeichert. Ohne Internet "
                    "startet nur ein Stand, der schon einmal vollständig geladen wurde. "
                    "Einzelne Spieldateien kommen über HTTP auf Port 80 und ohne Proxy: ein "
                    "Netz, das Port 80 sperrt oder nur über einen Proxy ins Internet lässt, "
                    "verhindert den Download ebenfalls.")
          .arg(gamesource::regionLabel(g_source.region))
          .arg(QDir::toNativeSeparators(g_source.cacheDir)));
  } else {
    box.setInformativeText(
        // NOT "_retail_": that folder holds no .build.info, which is exactly the file
        // looksLikeWoWInstall() tests for -- naming it here would have sent the user
        // straight back into the rejection they just got.
        QObject::tr("Erwartet wird der Ordner der WoW-Installation, in dem die Datei "
                    ".build.info liegt — das ist \"World of Warcraft\" selbst, nicht der "
                    "Unterordner \"_retail_\" und nicht \"Data\".\n\n"
                    "Ohne WoW-Installation lassen sich die Spieldaten auch online laden: "
                    "»Spieldaten-Quelle ändern …«."));
  }
  if (!detail.isEmpty())
    box.setDetailedText(detail);
  // The way out, in the box itself. Before, a wrong choice on the first start came back on
  // every start after it, and the only fix was deleting a line from an ini file.
  QPushButton* change = box.addButton(QObject::tr("Spieldaten-Quelle ändern …"),
                                      QMessageBox::ActionRole);
  box.exec();

  if (win)
    win->close();
  if (box.clickedButton() == change && offerSourceChange()) {
    trace("restarting for the new game data source");
#ifdef Q_OS_LINUX
    QProcess::startDetached(linuxplatform::programFile(), QStringList());
#else
    QProcess::startDetached(QCoreApplication::applicationFilePath(), QStringList());
#endif
    return 0;
  }
  return 1;
}

// The online open, off the UI thread.
//
// A cold start moves some 350 MB before the storage is open. The engine's prefetch reports it
// byte by byte, but then CascLib fetches the root table (~50 MB) in one request without a single
// progress report. On this thread the splash would freeze for that long, and Windows greys out a
// window that stops answering after five seconds. So setConfig() -- and only setConfig() -- runs
// on a worker: Game::init(), which asks the version service with Qt networking, has already run
// here; the window does not exist yet; and nothing on this thread touches GAMEDIRECTORY until
// the worker is done. The engine calls the progress callback on the worker, so the callback
// only stores a number and the splash timer here draws it.
//
// The bands, as the engine reports them (CASCFolder::openOnlineStorage): up to 0.70 the prefetch
// of the archive indexes and the encoding table, by bytes; up to 0.90 CascLib's open, which reads
// those back and downloads the root table; the rest the enumeration of every file. On a warm
// cache the prefetch has nothing to fetch and the bar starts at 0.70.
static const float kPrefetchEnd = 0.70f;
static const float kOpenEnd = 0.90f;

static QString onlineStage(float f, bool download)
{
  if (!download)
    return QString::fromUtf8("Online-Cache wird geöffnet …");
  if (f < kPrefetchEnd)
    return QString::fromUtf8("Archiv-Verzeichnisse und Dateitabelle werden geladen …");
  if (f < kOpenEnd)
    return QString::fromUtf8("Dateiverzeichnis wird geladen …");
  return QString::fromUtf8("Vorhandene Dateien werden erfasst …");
}

static bool mountOnline(LoadingSplash* splash, wow::WoWFolder* folder,
                        const core::GameConfig& config, bool* cancelled)
{
  // A download is ahead when this build has never been opened completely: the first online
  // start, the first one after a WoW patch, the first one after "Leeren". Only then is there a
  // size to announce.
  const QString last = gamesource::completedBuild(g_source.cacheDir);
  bool download = last != config.version && !g_source.offline;
  QString expect;
  if (download)
    expect = last.isEmpty()
      ? QString::fromUtf8("einmalig rund %1").arg(gamesource::formatBytes(gamesource::kFirstStartBytes))
      : QString::fromUtf8("neue WoW-Version, rund %1").arg(gamesource::formatBytes(gamesource::kPatchBytes));
  trace(QString("online open: build %1, last complete %2%3")
          .arg(config.version).arg(last.isEmpty() ? QString("none") : last)
          .arg(download ? " -- downloading" : ""));

  // Shared, not a local captured by reference: WoWFolder hands CASCFolder its own copy of the
  // callback, and that copy outlives this function.
  auto progress = std::make_shared<std::atomic<float>>(0.0f);
  GAMEDIRECTORY.setLoadProgressCallback([progress](float f) { progress->store(f); });
  bool offerCancel = download;
  splash->setCancellable(offerCancel);
  splash->setProgress(0.0);

  QElapsedTimer clock;
  clock.start();
  QElapsedTimer sinceCancel;
  int tracedDecile = -1;
  *cancelled = false;
  const bool ok = gamesource::runWhileResponsive(
    [&config]() { return GAMEDIRECTORY.setConfig(config); },
    [&]() {
      const float f = progress->load();
      if (splash->cancelRequested() && !*cancelled) {
        *cancelled = true;
        folder->cancelOnlineOpen();
        sinceCancel.start();
        trace("online open: cancel requested");
      }
      // The prefetch reports only while bytes arrive. Below its end, the cache lacks files of a
      // build it had opened before -- deleted by hand, or found damaged and fetched again. Then
      // it is a download after all, only without a size to announce.
      if (!download && f > 0.0f && f < kPrefetchEnd) {
        download = true;
        trace("online open: the cache is missing files of this build -- downloading");
      }
      // "Abbrechen" only while there is a download to stop. From the enumeration on,
      // everything has arrived, and a cancel would only throw the finished open away.
      if (!*cancelled && offerCancel != (download && f < kOpenEnd)) {
        offerCancel = !offerCancel;
        splash->setCancellable(offerCancel);
      }
      // The engine stops at its next progress report: within a fraction of a second while it
      // prefetches, but CascLib reports only between its steps -- nothing while the root table
      // arrives -- and a connection that went silent can hold it for a while. Ten seconds after
      // the click, the process ends the hard way -- safe for the cache, because the prefetch and
      // CascLib both write every file under a temporary name and give it its real name only once
      // it is complete.
      if (*cancelled && sinceCancel.elapsed() > 10000) {
        trace("online open did not stop within 10 s of the cancel -- exiting");
        std::_Exit(0);
      }
      const qint64 s = clock.elapsed() / 1000;
      splash->setProgress(f);
      splash->setStage(onlineStage(f, download));
      splash->setDetail(QString::fromUtf8("%1 % · %2:%3%4")
                          .arg(int(f * 100)).arg(s / 60).arg(s % 60, 2, 10, QChar('0'))
                          .arg(expect.isEmpty() ? QString() : QString::fromUtf8(" · ") + expect));
      // Scripted runs have only the trace to show that a long download is alive.
      if (int(f * 10) != tracedDecile) {
        tracedDecile = int(f * 10);
        trace(QString("online open %1 % after %2 s").arg(tracedDecile * 10).arg(s));
      }
    });

  // The listfile pass reports nowhere, as before.
  GAMEDIRECTORY.setLoadProgressCallback(std::function<void(float)>());
  splash->setCancellable(false);
  splash->setProgress(-1.0);
  splash->setDetail(QString());
  if (ok)
    *cancelled = false;          // finished anyway -- a late click does not throw that away
  return ok;
}

// A wait cursor for as long as a scope runs, when `on`. Online, the first view of a model
// fetches its files on the UI thread -- a character is around a hundred requests, seconds on
// an ordinary line -- and the window cannot repaint meanwhile; the cursor still changes.
struct BusyCursor
{
  explicit BusyCursor(bool on) : on_(on) { if (on_) QApplication::setOverrideCursor(Qt::WaitCursor); }
  ~BusyCursor() { if (on_) QApplication::restoreOverrideCursor(); }
  BusyCursor(const BusyCursor&) = delete;
  BusyCursor& operator=(const BusyCursor&) = delete;
  const bool on_;
};

// Stamp a freshly built model as a character, or as not one. Both flags have to be set
// before it renders: charModelDetails.isChar sends WoWModel::calcBones down the character
// path (root and key bones first, the rest inheriting), and without it a character's mesh
// is skinned by the generic path -- the body collapses while attached armour stays put.
//
// raceID != -1 is the criterion, not upstream's "does the path start with char": it is the
// same test the character panel and the item slots use, so the three cannot drift apart.
//
// A function rather than two lines repeated at each load site: the startup path had the
// lines missing entirely, so a model named on the command line rendered as a broken
// character while the very same file opened from the tree came out right.
static bool markAsCharacter(WoWModel* m)
{
  if (!m)
    return false;
  const bool isCharacter = (m->infos.raceID != -1);
  m->modelType = isCharacter ? MT_CHAR : MT_NORMAL;
  m->charModelDetails.isChar = isCharacter;
  return isCharacter;
}

// --- the hand-over to Formwerk -------------------------------------------------------------
//
// The program that reads a hand-over into a running Formwerk, or an empty string. The ini line
// [formwerk] cli=<full path> wins on every system (FORMWERK-BRUECKE.md, section 5). Without it,
// on Linux only, Formwerk's own command-line tool is looked for where Formwerk's setup puts it:
// on PATH (the "für mich" install links it into ~/.local/bin) or in its program folder. On
// Windows nothing is looked for: Formwerk has no such tool there, and a program found by name
// in a search path is exactly what handover::runCli refuses to trust.
static QString formwerkCli()
{
  const QSettings settings(QString::fromLatin1(gamesource::kSettingsFile), QSettings::IniFormat);
  const QString configured = settings.value(QStringLiteral("formwerk/cli")).toString().trimmed();
  if (!configured.isEmpty())
    return configured;
#ifdef Q_OS_LINUX
  QString found = QStandardPaths::findExecutable(QStringLiteral("formwerk-cli"));
  if (found.isEmpty())
    found = QStandardPaths::findExecutable(
      QStringLiteral("formwerk-cli"),
      QStringList() << QDir::homePath() + QStringLiteral("/.local/bin")
                    << QStringLiteral("/opt/Formwerk/resources/fern"));
  return found;
#else
  return QString();
#endif
}

#ifdef Q_OS_LINUX
// Whether a Formwerk is running: its remote control listens on this socket (Formwerk's
// electron/fern/server.cjs). Only to word the advice; MViewer never speaks to the socket
// itself -- the command-line tool owns the protocol.
static bool formwerkRunning()
{
  QString socket = qEnvironmentVariable("FORMWERK_FERN_SOCKET");
  if (socket.isEmpty()) {
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (!runtime.isEmpty())
      socket = runtime + QStringLiteral("/formwerk/fern.sock");
  }
  return !socket.isEmpty() && QFileInfo::exists(socket);
}
#endif

// What the item browser's last whole set was, for the name of a hand-over and its manifest.
// Forgotten when another model is loaded.
struct PrintContext
{
  QString setTitle;
  bool cliRunning = false;      // a Formwerk import started from here has not answered yet
};

int main(int argc, char** argv)
{
#ifdef Q_OS_LINUX
  // Before the first trace line: it is written relative to the working directory, which on
  // Linux is a per-user folder rather than the program's (LinuxPlatform.h).
  linuxplatform::prepare(argc, argv);
#endif
  QApplication app(argc, argv);

  // Every data path -- listfile.csv, games/wow/<ver>/database.xml, ./plugins, wowdb.sqlite,
  // userSettings -- is opened RELATIVE. Started from the Start menu that is the install
  // folder and all is well, but the documented command line ("MViewer.exe <folder>
  // <id>" from a shell) left the working directory wherever the user happened to be: no file
  // tree, no item database, no exporters, and a fresh ~80 MB cache written into that folder.
  // Pinning it here fixes all of them at once.
  //
  // Consequence for scripted runs: a RELATIVE --shot/--export path now lands next to the
  // executable, not in the caller's directory. Pass absolute paths there.
#ifdef Q_OS_LINUX
  // QApplication has just switched every locale category to the user's. Numbers in data are
  // read and written by C functions all over the engine and the exporters, and on Windows
  // they do so in the "C" locale -- under a German one "4.6" would be read as 4.
  setlocale(LC_NUMERIC, "C");
  linuxplatform::linkProgramData();
#else
  // safestart::pin does the setCurrent, and on Windows also points the bundled OpenSSL at the
  // program's own (empty) openssl.cnf instead of C:\ssl, a folder any account may create
  // (SafeStart.h). It needs QApplication for the path, and must come before anything writes a
  // file or makes an HTTPS request -- hence before the first trace line. Not on Linux: there
  // the working directory is the per-user data folder prepare() entered, and OpenSSL is the
  // system's (the AppImage's comes with the system's paths too, which only root can write).
  safestart::pin(QCoreApplication::applicationDirPath());
#endif
  trace(QString("main entered -- %1 %2").arg(WMV_APP_NAME).arg(WMV_QT_VERSION));

  // Nothing in the Qt front-end ever registered a log sink, so every LOG_INFO/LOG_ERROR from
  // core.dll, wow.dll and the exporter plugins went nowhere -- while dialogs told the user to
  // "see the log for details". Registered before anything else so early failures are caught.
  QDir().mkpath("userSettings");
  LOGGER.addChild(new WMVLog::LogOutputFile("userSettings/log.txt"));

  // Every HTTPS request the program makes has to follow the Windows proxy settings, or a
  // network that only lets a proxy out fails all of them: the online mode's version tables,
  // start files and key list (all inside the engine), and the Wowhead and armory imports. Qt
  // does that by default only when it was configured with -system-proxies; this makes it hold
  // for any build of Qt. Set before any of them runs. The online mode's single files do not go
  // through Qt -- CascLib fetches them over plain HTTP on port 80, with no proxy at all.
  QNetworkProxyFactory::setUseSystemConfiguration(true);

  // The armory importer talks to a proxy that queries Blizzard's API server-side. Its
  // address is compiled into the plugin, and the runtime override existed only in the wx
  // front-end -- so when that proxy was down, a user here had no way to point anywhere
  // else and the plugin's own error text referred to a settings dialog that does not
  // exist. Same key and same file the wx build uses, so the two agree.
  {
    // The exporters write the program's name and version into every file they make. Without
    // this they wrote the engine's own, "WoW Model Viewer Midnight 0.11.0".
    GLOBALSETTINGS.setAppName(QStringLiteral(WMV_APP_NAME).toStdWString());
    const QStringList v = QStringLiteral(WMV_QT_VERSION).split('.');
    GLOBALSETTINGS.setAppVersion(v.value(0).toInt(), v.value(1).toInt(), v.value(2).toInt());

    QSettings settings(QString::fromLatin1(gamesource::kSettingsFile), QSettings::IniFormat);
    const QString proxy = settings.value("Armory/ProxyURL", "").toString();
    if (!proxy.isEmpty()) {
      GLOBALSETTINGS.setArmoryProxyURL(proxy.toStdString());
      // The host only: the address may carry an access key, and the trace is a file people
      // attach to bug reports.
      trace("armory proxy from settings: " + QUrl(proxy).host());
    }
  }

  // Scripted runs must never stop on a modal dialog; decided here, before anything can fail.
  // Read before the theme, because it decides whether animation runs at all.
  for (int i = 1; i < argc; ++i) {
    const QString a = QString::fromLocal8Bit(argv[i]);
    if (a == "--shot" || a == "--export" || a == "--install-blender-addon"
        || a == "--install-mvlink-addon" || a == "--handover" || a == "--print-export") {
      g_scripted = true;
      break;
    }
  }
#ifdef Q_OS_LINUX
  if (!linuxplatform::sessionSupported(g_scripted))
    return 1;
#endif

  // --ui-scale <faktor> pins the interface scale. Without it the scale comes from the screen's
  // logical DPI. Qt's own AA_EnableHighDpiScaling is deliberately NOT used: on 5.13 it rounds
  // the device pixel ratio to a whole number (150 % would become 2x), and GLHost reads the back
  // buffer with glReadPixels over width()/height(), which at a ratio above 1 captures a quarter
  // of the frame. Scaling the measures ourselves keeps one code path for every display and
  // keeps --shot honest.
  double uiScale = 0.0;
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--ui-scale")
      continue;
    bool ok = false;
    const double v = QString::fromLocal8Bit(argv[i + 1]).toDouble(&ok);
    if (ok)
      uiScale = v;
    else
      trace(QString("--ui-scale: '%1' ist keine Zahl -- ignoriert").arg(argv[i + 1]));
  }
  if (uiScale <= 0.0) {
    const QScreen* s = QGuiApplication::primaryScreen();
    uiScale = s ? s->logicalDotsPerInch() / 96.0 : 1.0;
  }

  applyTheme(app, uiScale, g_scripted);

  // Window/taskbar icon for every top-level widget; the exe's Explorer icon comes
  // from resources/appicon.rc.
  app.setWindowIcon(Theme::appIcon());
  trace("QApplication constructed");

  LoadingSplash* splash = LoadingSplash::create();
  splash->show();
  splashStage(splash, app, QString::fromUtf8("Spieldaten werden geöffnet …"));

  const gamesource::Arguments args = gamesource::parseArguments(argList());
  for (const QString& note : args.notes)
    trace("command line: " + note);

  // A "Leeren" from the last online session, when CascLib still held the files. Done before
  // anything can open the folder again, whichever source this start uses. A few tries: after
  // "Jetzt neu starten" the previous process may still be letting go of its files. What is
  // not gone stays scheduled -- a half-deleted cache heals itself (everything in it is
  // named by its hash and fetched again on demand), a forgotten "Leeren" does not.
  {
    const QString pending = gamesource::pendingClear();
    if (!pending.isEmpty()) {
      QString err;
      bool cleared = false;
      for (int attempt = 0; attempt < 4 && !cleared; ++attempt) {
        if (attempt > 0)
          QThread::msleep(500);
        cleared = gamesource::clearCache(pending, &err);
      }
      trace(cleared ? "online cache cleared: " + pending : "online cache NOT cleared: " + err);
      // A folder clearCache refuses for good (no longer ours) would otherwise cost the four
      // tries on every start from now on.
      if (cleared || !gamesource::isOurCache(pending))
        gamesource::setPendingClear(QString());
    }
  }

  GameSource src = resolveGameSource(splash, args);
  if (src.kind == GameSource::None) {
    trace("no game data source -- exiting");
    return g_scripted ? 1 : 0;
  }
  g_source = src;
  // Nothing is loaded unless an id was asked for. Starting on a fixed model meant every
  // launch began by throwing away someone else's orc: the first act was always to find
  // the browser and replace it. An empty viewport with a pointer to the tree is the
  // honest starting point.
  //
  // This is NOT the same id as MenuController's kMannequinFileId. That one is the figure
  // an item gets put on when the browser is used without a character loaded, and it stays
  // -- a piece of armour needs someone to wear it.
  const bool modelRequested = args.modelId != 0u;
  const uint fileId = args.modelId;

  auto* win = new MainWindow;
  GLHost* host = win->canvas();

  // --- game init: identical to what modelviewer.cpp does, minus the wx wrapping
  const bool online = src.kind == GameSource::Online;
  QString cascFolder;
  if (online) {
    // The cache has to exist and be writable before the engine is pointed at it, and it must
    // not sit inside a WoW installation (prepareCache says why). Checked here rather than
    // left to the engine, whose error would only say "path not found".
    QString err;
    if (!gamesource::prepareCache(src.cacheDir, &err))
      return fatalStart(splash, win, QObject::tr("Der Online-Cache ist nicht nutzbar."), err);
    cascFolder = QDir::toNativeSeparators(src.cacheDir);

    // Several hundred MB on the first start: better said before than discovered halfway.
    const qint64 free = gamesource::freeBytes(src.cacheDir);
    if (gamesource::completedBuild(src.cacheDir).isEmpty() && free >= 0
        && free < gamesource::kComfortBytes) {
      trace(QString("online cache: only %1 free").arg(gamesource::formatBytes((quint64)free)));
      if (!g_scripted) {
        splash->hide();
        const auto answer = QMessageBox::warning(
          nullptr, QString(WMV_APP_NAME),
          QObject::tr("Auf dem Laufwerk des Online-Caches sind nur noch %1 frei. Der erste "
                      "Start lädt rund %2.\n\n%3")
            .arg(gamesource::formatBytes((quint64)free),
                 gamesource::formatBytes(gamesource::kFirstStartBytes), cascFolder),
          QMessageBox::Ignore | QMessageBox::Cancel, QMessageBox::Cancel);
        splash->show();
        if (answer != QMessageBox::Ignore)
          return 0;
      }
    }
  } else {
    // CASCFolder builds the build-info path as "<folder>\..\.build.info", so the
    // folder handed to WoWFolder has to be the client's Data directory, not the
    // install root. Passing the root silently yields zero configs.
    cascFolder = QDir::fromNativeSeparators(src.folder);
    while (cascFolder.endsWith('/'))
      cascFolder.chop(1);
    if (!cascFolder.endsWith("/Data", Qt::CaseInsensitive))
      cascFolder += "/Data";
  }
  trace("CASC folder = " + cascFolder);

  trace("before WoWFolder construction");
  auto* folder = new wow::WoWFolder(QDir::toNativeSeparators(cascFolder));
  if (online) {
    // Before Game::init(): that is where the engine asks Blizzard's version service for the
    // current build and refreshes the key list (HTTPS, about a second; some 20 s when the network
    // swallows packets, after which the cached build is used).
    folder->setOnline(QString::fromLatin1(gamesource::kProduct), src.region, src.locale);
    splashStage(splash, app, QString::fromUtf8("Aktuelle WoW-Version wird bei Blizzard erfragt …"));
  }
  trace("WoWFolder constructed; before Game::init");
  core::Game::instance().init(folder, new wow::WoWDatabase());
  trace("Game::init returned");
  if (online) {
    // No fresh build information: this start serves the cache as it is. Kept in the source,
    // because the title bar, the error texts and a failed model load all word it differently.
    src.offline = !folder->onlineRefreshed();
    g_source = src;
    trace(src.offline ? "online: version service unreachable -- offline, serving the cache"
                      : "online: build information refreshed");
  }
  if (!core::Game::instance().initDone()) {
    return fatalStart(splash, win,
                      QObject::tr("Die Spieldaten konnten nicht geöffnet werden."),
                      cascFolder);
  }
  // Game::init() only wires the objects together -- initDone() merely checks two
  // pointers. Nothing is opened until a config is chosen and handed to setConfig(),
  // which is what actually mounts the CASC storage. Skipping this was why every
  // getFile() came back null.
  trace("before configsFound");
  std::vector<core::GameConfig> configs = GAMEDIRECTORY.configsFound();
  trace(QString("configsFound returned %1 entries").arg(configs.size()));
  if (configs.empty()) {
    if (online) {
      // Nearly always a first online start without a connection. With fresh tables and still
      // no build, the tables themselves were unusable.
      const QString detail = QString("%1\n%2").arg(CASCFolder::errorText(GAMEDIRECTORY.lastError()))
                                              .arg(cascFolder);
      return fatalStart(splash, win,
                        src.offline
                          ? QObject::tr("Keine Verbindung zu Blizzards Servern — und im Cache "
                                        "liegt noch kein Spielstand. Der erste Online-Start "
                                        "braucht Internet.")
                          : QObject::tr("Blizzards Versionsdienst hat keinen lesbaren Spielstand "
                                        "geliefert."),
                        detail);
    }
    return fatalStart(splash, win,
                      QObject::tr("In diesem Ordner wurde keine WoW-Installation gefunden."),
                      cascFolder);
  }

  // Same rule the wx front-end uses: prefer the retail "wow" product, newest build.
  auto isNewer = [](const QString& a, const QString& b) {
    const QStringList va = a.split('.'), vb = b.split('.');
    const int n = qMax(va.size(), vb.size());
    for (int i = 0; i < n; ++i) {
      const long long na = i < va.size() ? va[i].toLongLong() : 0;
      const long long nb = i < vb.size() ? vb[i].toLongLong() : 0;
      if (na != nb) return na > nb;
    }
    return false;
  };
  size_t best = 0;
  for (size_t i = 1; i < configs.size(); ++i) {
    const bool bestRetail = configs[best].product == "wow";
    const bool iRetail    = configs[i].product == "wow";
    if (iRetail != bestRetail) { if (iRetail) best = i; }
    else if (isNewer(configs[i].version, configs[best].version)) best = i;
  }
  const core::GameConfig config = configs[best];
  trace(QString("chosen config: %1 / %2 / %3")
          .arg(config.locale).arg(config.product).arg(config.version));

  trace("before setConfig (mounts CASC)");
  if (online) {
    bool cancelled = false;
    if (!mountOnline(splash, folder, config, &cancelled)) {
      if (cancelled) {
        // Asked for, so no error box. What arrived stays in the cache; the next start
        // continues from there.
        trace("online open cancelled by the user -- exiting");
        splash->close();
        return 0;
      }
      const QString detail = QString("setConfig error %1 (%2)\n%3")
                               .arg(GAMEDIRECTORY.lastError())
                               .arg(CASCFolder::errorText(GAMEDIRECTORY.lastError()))
                               .arg(cascFolder);
      return fatalStart(splash, win,
                        src.offline
                          ? QObject::tr("Offline, und der Cache ist unvollständig: der letzte "
                                        "Download wurde nicht fertig. Mit Internet geht es "
                                        "beim nächsten Start dort weiter, wo er aufgehört hat.")
                          : QObject::tr("Die Spieldaten ließen sich nicht von Blizzards "
                                        "Download-Servern laden."),
                        detail);
    }
    gamesource::setCompletedBuild(src.cacheDir, config.version);
  } else {
    splashStage(splash, app, QString::fromUtf8("Spielarchiv wird eingebunden …"));
    if (!GAMEDIRECTORY.setConfig(config)) {
      return fatalStart(splash, win,
                        QObject::tr("Das Spielarchiv konnte nicht eingebunden werden. "
                                    "Läuft WoW oder der Battle.net-Updater gerade?"),
                        QString("setConfig error %1\n%2").arg(GAMEDIRECTORY.lastError()).arg(cascFolder));
    }
  }
  trace("setConfig returned OK");

  // configFolder must match the client's major version; the listfile path below is
  // resolved relative to it.
  //
  // Only some major versions ship data definitions, so an exact match cannot be assumed:
  // a client we have no folder for (11.x, or any Classic product) used to point the whole
  // database at a directory that does not exist. Everything then "worked" -- empty item
  // list, no race data, untextured characters, imports reporting zero pieces -- with the
  // reason sitting in a trace file nobody reads. Fall back to the newest bundled definition
  // at or below the client's version, and say so when it is not an exact match.
  const int clientMajor = config.version.section('.', 0, 0).toInt();
  QString cfgFolder = QString("games/wow/%1.0/").arg(clientMajor);
  if (!QFile::exists(cfgFolder + "database.xml")) {
    int best = -1;
    const QFileInfoList dirs = QDir("games/wow").entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& d : dirs) {
      const int major = d.fileName().section('.', 0, 0).toInt();
      if (major <= clientMajor && major > best &&
          QFile::exists(d.absoluteFilePath() + "/database.xml"))
        best = major;
    }
    if (best < 0) {
      return fatalStart(splash, win,
                        QObject::tr("Für die WoW-Version %1 liegen dieser Installation keine "
                                    "Datendefinitionen bei.").arg(config.version),
                        QString("kein games/wow/<=%1.0/database.xml gefunden in %2")
                          .arg(clientMajor).arg(QDir::currentPath()));
    }
    trace(QString("no data for client major %1 -- falling back to %2.0").arg(clientMajor).arg(best));
    cfgFolder = QString("games/wow/%1.0/").arg(best);
  }
  core::Game::instance().setConfigFolder(cfgFolder);
  trace("configFolder = " + cfgFolder);

  splashStage(splash, app, QString::fromUtf8("Dateiliste wird geladen … (~148 MB)"));
  trace("before initFromListfile");
  GAMEDIRECTORY.initFromListfile("../../../listfile.csv");
  trace("initFromListfile returned");

  // The game's own display face for the title bar, read out of the player's installation
  // exactly like every other asset. MORPHEUS.TTF belongs to Blizzard and is never shipped
  // with this program -- if it is not there, this does nothing and the bundled face stays.
  //
  // Both routes are tried, not just the name: a name that fails to resolve is one failure
  // mode, but a streaming installation can resolve it and then have no data behind it.
  {
    auto readAsset = [](GameFile* f) -> QByteArray {
      if (!f || !f->open())
        return QByteArray();
      // Deep copy. GameFile::close() releases the buffer with delete[], so handing Qt a
      // fromRawData view would leave it reading freed memory. The GameFile itself belongs
      // to GAMEDIRECTORY and must not be deleted here.
      const QByteArray bytes(reinterpret_cast<const char*>(f->getBuffer()),
                             static_cast<int>(f->getSize()));
      f->close();
      return bytes;
    };

    QByteArray ttf = readAsset(GAMEDIRECTORY.getFile(QString("fonts/morpheus.ttf")));
    if (ttf.isEmpty())
      ttf = readAsset(GAMEDIRECTORY.getFile((uint)615962));      // fonts/morpheus.ttf
    if (ttf.isEmpty()) {
      trace("morpheus.ttf not in the game data -- keeping the bundled display face");
    } else {
      const int fid = QFontDatabase::addApplicationFontFromData(ttf);
      const QStringList fams = fid >= 0 ? QFontDatabase::applicationFontFamilies(fid)
                                        : QStringList();
      if (fams.isEmpty()) {
        trace("morpheus.ttf read but rejected by Qt -- keeping the bundled display face");
      } else {
        // The family name comes from the file, never guessed: Qt registers whatever the
        // face calls itself, and asking for the wrong name silently substitutes.
        win->setDisplayFont(fams.first(), 12);
        trace("title face from the game data: " + fams.first());
      }
    }
  }

  // The database, texture regions and race registry. Without these WoWModel cannot
  // resolve a model file to a race, infos.raceID stays -1, and character models draw
  // as a handful of untextured geosets -- which is exactly what Phase 1 produced.
  // The expensive stage on a first start or schema bump; a warm start only opens the
  // cached sqlite. One text covers both honestly.
  splashStage(splash, app, QString::fromUtf8("Datenbank wird geladen — beim ersten Start dauert das eine Weile …"));
  trace("before GAMEDATABASE.initFromXML");

  // The database cache (wowdb.sqlite, ~80 MB) is created next to the executable -- that path
  // is baked into core.dll. If the folder is read-only, sqlite3_open fails, initFromXML
  // returns false, and the message below blames the data definitions, which is the one thing
  // that is NOT wrong. Someone who installed into C:\Program Files would go looking for a
  // corrupt install for hours. Test first and say what actually happened.
  {
#ifdef Q_OS_LINUX
    // On Linux all of this lives in the per-user data folder, the working directory.
    QFile probe(QDir::currentPath() + "/.write-test");
    if (!probe.open(QIODevice::WriteOnly)) {
      return fatalStart(splash, win,
        QObject::tr("In den Datenordner kann nicht geschrieben werden.\n\n"
                    "MViewer legt dort seinen Datenbank-Cache (rund 80 MB), die Einstellungen "
                    "und das Protokoll ab. Der Ordner ist normalerweise "
                    "»~/.local/share/MViewer«; die Umgebungsvariable MVIEWER_DATA_HOME "
                    "legt einen anderen fest."),
        QDir::currentPath());
    }
    probe.close();
    probe.remove();
#else
    QFile probe(QCoreApplication::applicationDirPath() + "/.write-test");
    const bool writable = probe.open(QIODevice::WriteOnly);
    probe.close();
    if (writable)
      probe.remove();
    else {
      return fatalStart(splash, win,
        QObject::tr("In den Programmordner kann nicht geschrieben werden.\n\n"
                    "MViewer legt seinen Datenbank-Cache (rund 80 MB), die Einstellungen "
                    "und das Protokoll neben sich selbst ab und braucht dafür einen "
                    "beschreibbaren Ordner. In »C:\\Programme« geht das ohne Administrator "
                    "nicht.\n\nBitte in einen eigenen Ordner installieren, etwa "
                    "»D:\\Programme\\MViewer« oder den vom Setup "
                    "vorgeschlagenen Benutzerordner."),
        QCoreApplication::applicationDirPath());
    }
#endif
  }

  // Without the database every character draws as untextured geosets and every equip is a
  // silent no-op -- an application that LOOKS like it started but can do nothing it promises.
  // Stopping here beats letting the user discover that one broken feature at a time.
  if (!GAMEDATABASE.initFromXML("database.xml")) {
    return fatalStart(splash, win,
                      QObject::tr("Die Datendefinitionen konnten nicht geladen werden."),
                      cfgFolder + "database.xml (" + QDir::currentPath() + ")");
  }
  trace("database.xml loaded");

  CharTexture::initRegions();
  RaceInfos::init();
  trace("RaceInfos::init done");

  splashStage(splash, app, QString::fromUtf8("Gegenstände werden gelesen …"));
  // The item table. items.getById() is what maps an id to its slot, so without this
  // every equip attempt resolves to slot -1 and silently does nothing.
  {
    // OverallQualityID is the seventh column on purpose: ItemRecord reads it from index 6
    // and falls back to 0 for queries that omit it. Without it every item was "poor" and
    // the equipment list rendered in a single colour.
    sqlResult r = GAMEDATABASE.sqlQuery(
      "SELECT Item.ID, ItemSparse.Display_Lang, Item.InventoryType, Item.ClassID, "
      "Item.SubclassID, Item.SheathType, ItemSparse.OverallQualityID FROM Item "
      "LEFT JOIN ItemSparse ON Item.ID = ItemSparse.ID "
      "WHERE Item.InventoryType != 0 AND ItemSparse.Display_Lang != \"\"");
    if (r.valid && !r.empty()) {
      for (int i = 0, imax = r.values.size(); i < imax; i++)
        items.items.push_back(ItemRecord(r.values[i]));
      trace(QString("item database: %1 entries").arg(items.items.size()));
    } else {
      trace("WARNING: item query returned nothing -- equipping will not work");
    }
  }

  // Only look anything up when an id was actually given -- the normal start has none.
  GameFile* file = nullptr;
  if (modelRequested) {
    trace("before getFile");
    file = GAMEDIRECTORY.getFile(fileId);
    trace("getFile returned");
  }
  if (!file && modelRequested) {
    // Not a fatal folder problem: the client is fine, only this one id is not in it.
    // Say so and carry on with an empty viewport -- the browser is right there.
    trace(QString("requested FileDataID %1 not in this client").arg(fileId));
    if (!g_scripted) {
      splash->close();
      QMessageBox::warning(nullptr, QString(WMV_APP_NAME),
                           QObject::tr("Das Modell mit der ID %1 gibt es in dieser "
                                       "WoW-Version nicht.\n\nDer Modellbrowser links "
                                       "zeigt, was vorhanden ist.").arg(fileId));
    }
  }
  if (!file)
    trace("starting with an empty viewport");

  // The model must be built only AFTER the GL context exists: WoWModel uploads its
  // textures during construction, and without a current context those uploads fail
  // silently -- geometry survives (CPU side) but everything renders untextured.
  // GLHost creates the context in showEvent, so show first, pump the event queue,
  // then load.
  splashStage(splash, app, file ? QString::fromUtf8("Modell wird geladen …")
                                : QString::fromUtf8("Fertig"));
  trace("before show (context comes up here)");
  win->show();
  splash->finish(win);
  splash->deleteLater();
  app.processEvents();
  trace(QString("context ready = %1").arg(host->isReady() ? "yes" : "NO"));
  if (!host->isReady())
    trace("GL init error: " + host->lastError());

  trace("before WoWModel construction");
  WoWModel* model = file ? new WoWModel(file, true) : nullptr;
  trace(model ? "WoWModel constructed" : "starting without a model");
  if (model) {
    markAsCharacter(model);
    host->setModel(model);
  }

  // Its own pass, so --shot-frame may stand either side of --shot. A fixed frame number is
  // what makes a screenshot reproducible: the tick is a constant 16 ms, so frame N is always
  // the same instant of the clip. Two runs at different frames are the only way to tell a
  // genuinely frozen model from a slowly moving one.
  int shotFrame = 90;                                             // ~1.5 s of frames
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) == "--shot-frame") {
      const int n = QString::fromLocal8Bit(argv[i + 1]).toInt();
      if (n > 0)
        shotFrame = n;
    }
  }

  for (int i = 1; i < argc - 1; ++i) {
    const QString arg(argv[i]);
    if (arg == "--shot")
      host->grabAfter(shotFrame, QString::fromLocal8Bit(argv[i + 1]));
    else if (arg == "--view") {                                   // "<yaw>,<pitch>"
      const QStringList yp = QString::fromLocal8Bit(argv[i + 1]).split(',');
      if (yp.size() == 2) {
        host->setView(yp[0].toFloat(), yp[1].toFloat());
        trace(QString("view set to yaw=%1 pitch=%2").arg(yp[0]).arg(yp[1]));
      }
    }
  }
  // Only major.minor.patch. The fourth field is Blizzard's five-digit build id (12.0.7.68974),
  // which reads like a date, means nothing to anyone using this, and was the noisiest thing
  // in the title bar. The pill itself stays: its green dot is the only place the window says
  // "game data is mounted".
  //
  // The label names the source too: "CASC" for an installation, "CDN" for the online mode, and
  // "offline" with an amber dot when the CDN could not be asked -- the one state in which
  // models can fail to load for a reason that is not in the model.
  {
    const QString shortVersion = config.version.section('.', 0, 2);
    if (online) {
      const QString where = QString::fromUtf8("Region %1, Sprache %2. Cache: %3")
                              .arg(gamesource::regionLabel(src.region),
                                   gamesource::localeLabel(src.locale), cascFolder);
      win->setDataSource(
        QString("CDN · %1%2").arg(shortVersion).arg(src.offline ? QString(" · offline") : QString()),
        src.offline
          ? QString::fromUtf8("Offline: Blizzards Server waren beim Start nicht erreichbar. "
                              "Benutzt wird der zwischengespeicherte Stand %1 — was schon "
                              "einmal geladen wurde, geht; alles andere erst wieder mit "
                              "Internet.\n%2").arg(config.version, where)
          : QString::fromUtf8("Online von Blizzards Download-Servern, Stand %1.\n%2")
              .arg(config.version, where),
        src.offline);
      if (src.offline)
        win->setStatus(QString::fromUtf8("Offline — nur bereits Geladenes"));
    } else {
      win->setDataSource(QString("CASC · %1").arg(shortVersion),
                         QString::fromUtf8("Spielarchiv eingebunden: %1")
                           .arg(QDir::toNativeSeparators(src.folder)),
                         false);
    }
  }
  win->setPathLabel(file ? file->fullname()
                         : QString::fromUtf8("Kein Modell geladen — links im Baum eines wählen"));

  // Fill the browser and make picking a row load that model.
  trace("before populateTree");
  win->populateTree();
  trace("populateTree returned");

  // --grid turns the reference grid on, so that draw path is verifiable from a shot.
  for (int i = 1; i < argc; ++i)
    if (QString(argv[i]) == "--grid") {
      host->setGridVisible(true);
      win->setGridIndicator(true);
      trace("grid on");
    }

  // --category <0..3> selects a browser tab headlessly (0 all, 1 characters,
  // 2 creatures, 3 items).
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) == "--category") {
      win->setCategory(QString::fromLocal8Bit(argv[i + 1]).toInt());
      trace(QString("category set to %1").arg(argv[i + 1]));
    }
  }

  // --install-blender-addon copies the bundled add-on into every Blender profile, the
  // same as the button in the character tab -- scriptable, so the install path can be
  // verified against a scratch APPDATA without clicking.
  for (int i = 1; i < argc; ++i) {
    if (QString(argv[i]) == "--install-blender-addon") {
      const auto r = BlenderAddonInstaller::install();
      trace(r.error.isEmpty()
              ? QString("blender addon installed into %1 version(s)").arg(r.installedVersions)
              : QString("blender addon install FAILED: %1").arg(r.error));
      // Documented as "install and quit", and it never did the quitting: the window came
      // up and the process sat there until something killed it, which for a script means
      // a timeout instead of a result. The exit code now carries the outcome.
      return r.error.isEmpty() ? 0 : 1;
    }
  }

  // The same for the game side of MVLink. Install and quit, exit code carries the outcome.
  for (int i = 1; i < argc; ++i) {
    if (QString(argv[i]) == "--install-mvlink-addon") {
      // The folder this run resolved, command line included, so the flag installs where
      // this run is looking. Online there is none; then the remembered WoW folder, if any.
      QString err;
      const QString wowFolder = online ? gamesource::installFolder() : src.folder;
      const QString dest = mvlink_install_addon(wowFolder, &err);
      trace(dest.isEmpty() ? QString("mvlink addon install FAILED: %1").arg(err)
                           : QString("mvlink addon installed into %1").arg(dest));
      return dest.isEmpty() ? 1 : 0;
    }
  }

  // --tab <0..4> opens an inspector tab (0 Anpassen, 1 Import, 2 Licht, 3 Export, 4 Druck).
  // Same purpose as --category: a tab that can only be reached by clicking cannot be
  // checked from a script. Applied late, so it wins over the default tab.
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) == "--tab") {
      const int tab = QString::fromLocal8Bit(argv[i + 1]).toInt();
      QTimer::singleShot(0, win, [win, tab]() { win->setInspectorTab(tab); });
      trace(QString("inspector tab set to %1").arg(tab));
    }
  }

  QObject::connect(win, &MainWindow::fileIdActivated, [win](int id) {
    if (GameFile* f = GAMEDIRECTORY.getFile((uint)id))
      emit win->fileActivated(f);
  });

  // The one place a model becomes THE model. Everything that wants to show something
  // -- the browser tree, the menu's character/NPC/armory imports -- routes through
  // here, so the inspector panels can never be left pointing at the previous model.
  auto showModel = [win, host, src](GameFile* picked) {
    if (!picked)
      return;
    const BusyCursor busy(src.kind == GameSource::Online);
    auto* m = new WoWModel(picked, true);

    const bool isCharacter = markAsCharacter(m);

    host->setModel(m);
    win->setPathLabel(picked->fullname());
    // Online, a file in the tree is a file the CDN has -- not one that is on this disk. When
    // it cannot be fetched the model comes back empty, and an empty viewport under a path
    // that looks fine is the least helpful thing to show.
    if (!m->ok && src.kind == GameSource::Online)
      win->setPathLabel(src.offline
        ? QObject::tr("Offline: %1 ist noch nicht im Cache.").arg(picked->fullname())
        : QObject::tr("%1 ließ sich nicht von Blizzards Servern laden.").arg(picked->fullname()));
    // Character models need their CharDetails set up before they render complete;
    // creatures and props resolve raceID == -1 and are left alone.
    win->characterPanel()->setModel(isCharacter ? m : nullptr);
    win->timeline()->setModel(m);
    // Geosets are not character-only, so they get every model -- including the
    // creature that just made characterPanel()->setModel() a null above.
    win->characterPanel()->setGeosetModel(m);
  };
  QObject::connect(win, &MainWindow::fileActivated, win, showModel);

  if (win->characterPanel())
    QObject::connect(win->characterPanel(), &CharacterPanel::itemFocusChanged,
                     host, [host](int) { host->frameVisible(); });

  if (win->characterPanel()) {
    win->characterPanel()->setModel(model && model->infos.raceID != -1 ? model : nullptr);
    // The model loaded at startup went through this path, not showModel(), so it never
    // reached the geoset list -- the section came up empty until the user opened a
    // second model. Same omission the old Material tab had.
    win->characterPanel()->setGeosetModel(model);
  }
  if (win->timeline())
    win->timeline()->setModel(model);

  // Exporters. The plugin API in core is already Qt, so this is just loading the
  // directory and hooking the button up.
  auto* exporters = new ExportController(win);
  const int nExporters = exporters->loadPlugins();
  trace(QString("exporters loaded: %1").arg(nExporters));
#ifdef Q_OS_LINUX
  // A plugin that is there but does not load -- typically the FBX exporter, when a library the
  // FBX SDK needs is not installed -- is reported by the engine on stdout only.
  {
    const QStringList problems =
      linuxplatform::pluginProblems(QCoreApplication::applicationDirPath() + "/plugins");
    for (const QString& problem : problems) {
      trace("  plugin NOT loaded: " + problem);
      LOG_ERROR << "Plugin not loaded:" << problem;
    }
    if (!g_scripted)
      linuxplatform::showPluginProblems(win, problems);
  }
#endif

  // The Export tab lives in the inspector; main owns the controller, so it is
  // installed here rather than in MainWindow's constructor.
  auto* exportTab = new ExportTab(exporters, host);
  exportTab->refreshFormats();
  win->exportHost()->layout()->addWidget(exportTab);

  // The status bar used to claim "FBX · OBJ · glTF" regardless of what loaded, and there
  // is no glTF exporter at all. Say what is actually there.
  QStringList formatLabels;
  for (const auto& f : exporters->formats()) {
    formatLabels << f.label;
    trace("  exporter: " + f.label);
  }
  win->setExportFormats(formatLabels);

  // The menus in the title bar. Built here rather than in MainWindow because nearly
  // every entry needs something that only exists at this point: the mounted game data,
  // the item database, the loaded plugins. It also takes over the viewport's
  // "Exportieren" and "Screenshot" buttons, so each action has exactly one
  // implementation.
  auto* menus = new MenuController(win, host, exporters, win);
  QObject::connect(menus, &MenuController::loadFileRequested, menus, showModel);
  menus->setGameSource(src);
  // "Jetzt neu starten" after a source change: close the window, let this process wind down
  // normally, then start the next one (below, after app.exec()).
  QObject::connect(menus, &MenuController::restartRequested, win, [win]() {
    g_restart = true;
    win->close();
  });
  menus->build();

  // The character tab delegates every button to the menu controller, so it can only be
  // built once that exists.
  win->characterIoHost()->layout()->addWidget(new CharacterIoTab(menus, exporters, host));

  // The clipboard IS the MVLink transport. An addon cannot write a file except through
  // SavedVariables, and WoW flushes those only on /reload -- with the code that was loaded
  // BEFORE the reload. Every file-based route is therefore stale by design, and stale data
  // is exactly what it delivered. Copying in-game is instant, so MViewer watches the
  // clipboard and applies any MVM1 code that shows up; the player copies, switches windows,
  // and is done.
  //
  // Never under --shot/--export: a scripted run must not be dressed by whatever happens to
  // sit in the clipboard, or every reference image becomes a dice roll.
  if (!g_scripted) {
    QClipboard* cb = QApplication::clipboard();
    // Shared state, not a lambda-local: dataChanged fires twice per copy on Windows, and
    // re-applying the identical code would reset the camera mid-look.
    static QString lastApplied;
    auto tryClipboard = [menus, win, cb]() {
      // At most a few KB and starting with MVM1: -- the clipboard is also where every other
      // program and every web page puts its text (SafeStart.h).
      const QString text = safestart::acceptClipboardCode(cb->text());
      if (text.isEmpty() || text == lastApplied)
        return;
      lastApplied = text;
      const QString err = menus->importMVLinkCode(text, false);
      if (err.isEmpty()) {
        win->setPathLabel(QObject::tr("Look aus der Zwischenablage übernommen."));
        trace("mvlink from clipboard OK");
      } else {
        // Quiet on purpose. The clipboard belongs to the user; a half-copied or foreign
        // code must not pop dialogs while they are doing something else.
        trace("mvlink from clipboard FAILED: " + err);
      }
    };
    QObject::connect(cb, &QClipboard::dataChanged, win, tryClipboard);
    // Once at startup too: the common order is copy in game first, launch MViewer
    // second -- and dataChanged only fires for changes after this point.
    tryClipboard();
  }
  // Connected after showModel, so by the time the menu re-reads the state the panels
  // already hold the new model.
  QObject::connect(win, &MainWindow::fileActivated, menus,
                   [menus](GameFile*) { menus->modelChanged(); });

  // The orc's upright posture is a different MODEL, not a different setting -- the panel
  // detects that and names the file, the menu controller performs the swap and carries
  // the customization and equipment across.
  QObject::connect(win->characterPanel(), &CharacterPanel::postureModelRequested,
                   menus, &MenuController::swapModelPreservingState);
  menus->modelChanged();

  // The toolbar's view switch. MainWindow only says "one piece" or "the character" -- it
  // has no business knowing about slots, so the decision which piece is made here:
  // whatever was shown last, otherwise the only candidate, otherwise let the user pick.
  QObject::connect(win, &MainWindow::itemViewRequested, win, [win](bool onlyItem) {
    CharacterPanel* cp = win->characterPanel();
    if (!cp)
      return;
    if (!onlyItem) {
      cp->setItemFocus(-1);
      return;
    }

    const auto candidates = cp->focusableSlots();
    if (candidates.empty()) {
      win->setPathLabel(QObject::tr("Kein getragenes Teil hat ein eigenes Modell — "
                                    "Brust, Beine und Hände sind auf die Haut gemalt."));
      win->setItemFocusIndicator(-1);       // the chip must not stay lit on a no-op
      return;
    }
    if (candidates.size() == 1) {
      cp->setItemFocus(candidates.front().first);
      return;
    }
    // More than one: offer them by name rather than guessing. The remembered slot goes
    // first, so switching back and forth is one click once something has been chosen.
    QMenu pick;
    const int last = cp->lastFocusSlot();
    for (const auto& c : candidates) {
      QAction* a = pick.addAction(c.second);
      a->setData(c.first);
      if (c.first == last)
        pick.setDefaultAction(a);
    }
    if (QAction* chosen = pick.exec(QCursor::pos()))
      cp->setItemFocus(chosen->data().toInt());
    else
      win->setItemFocusIndicator(cp->itemFocus());   // cancelled: leave the chips as they were
  });

  // Keep the toolbar chips and the marks in the equipment list telling the same story.
  QObject::connect(win->characterPanel(), &CharacterPanel::itemFocusChanged,
                   win, &MainWindow::setItemFocusIndicator);

  // The item browser queries the item database directly, so it can only be filled once
  // that database exists.
  //
  // 2.0: it opens on the game's transmog sets and draws an icon on every row. Both can be
  // switched off in userSettings/qt-frontend.ini, [features] transmogSets=false / icons=false,
  // should either misbehave on a game version this release has not seen; the browser then
  // lists the old item sets, or rows without a picture, as 1.x did.
  const QSettings featureSettings(QString::fromLatin1(gamesource::kSettingsFile),
                                  QSettings::IniFormat);
  const bool transmogSets = featureSettings.value(QStringLiteral("features/transmogSets"), true).toBool();
  const bool showIcons = featureSettings.value(QStringLiteral("features/icons"), true).toBool();
  trace(QString("features: transmogSets=%1 icons=%2").arg(transmogSets).arg(showIcons));

  // The browser holds no engine header (ItemBrowser.h); this is its only way into the database.
  // A failed statement answers with no rows, which the catalogue reads as "not there". With the
  // sets switched off, the probe for the transmog tables answers so, and every set query falls
  // back to the ItemSet table on its own.
  const catalog::Runner runner = [transmogSets](const QString& sql) {
    catalog::Rows rows;
    if (!transmogSets && sql.startsWith(QLatin1String("/* catalog:tables */")))
      return rows;
    sqlResult r = GAMEDATABASE.sqlQuery(sql);
    if (!r.valid)
      return rows;
    rows.reserve((int)r.values.size());
    for (const auto& row : r.values) {
      QStringList cells;
      for (const QString& c : row)
        cells << c;
      rows.push_back(cells);
    }
    return rows;
  };
  win->itemBrowser()->setRunner(runner);

  if (showIcons) {
    // Icons are BLP files in the game data, decoded on the UI thread in small slices and kept
    // as PNG under userSettings/icon-cache (IconCache.h). The loader returns a deep copy: the
    // GameFile belongs to GAMEDIRECTORY, and close() frees its buffer.
    auto* icons = new IconCache([](int fileId) -> QByteArray {
      if (fileId <= 0)
        return QByteArray();
      GameFile* f = GAMEDIRECTORY.getFile((uint)fileId);
      if (!f || !f->open())
        return QByteArray();
      QByteArray bytes;
      const size_t size = f->getSize();
      if (f->getBuffer() && size > 0 && size <= size_t(4) * 1024 * 1024)
        bytes = QByteArray(reinterpret_cast<const char*>(f->getBuffer()), static_cast<int>(size));
      f->close();
      return bytes;
    }, IconCache::defaultCacheDir(), win);
    win->itemBrowser()->setIconProvider([icons](int id) { return icons->pixmap(id); });
    QObject::connect(icons, &IconCache::ready, win->itemBrowser(), &ItemBrowser::iconReady);
  }

  QObject::connect(win->itemBrowser(), &ItemBrowser::itemActivated,
                   menus, &MenuController::showItem);
  QObject::connect(win->itemBrowser(), &ItemBrowser::piecesActivated,
                   menus, &MenuController::showPieces);
  // What equipBatch and the id field have to say -- what was put on, what was left out and
  // why -- goes to the status bar. The full text stays in the tooltip, as a long list of
  // missing pieces does not fit the bar.
  QObject::connect(win->characterPanel(), &CharacterPanel::notice, win,
                   [win](const QString& text, bool error) {
                     win->setStatus(text);
                     trace(QString("notice%1: %2").arg(error ? " (error)" : "").arg(text));
                   });
  win->itemBrowser()->initialise();

  // --- the "Druck" tab ------------------------------------------------------------------------
  auto* print = new PrintPanel;
  win->printHost()->layout()->addWidget(print);
  {
    QSettings settings(QString::fromLatin1(gamesource::kSettingsFile), QSettings::IniFormat);
    print->load(settings);
  }
  QObject::connect(print, &PrintPanel::settingsChanged, print, [print]() {
    QSettings settings(QString::fromLatin1(gamesource::kSettingsFile), QSettings::IniFormat);
    print->save(settings);
  });
  QObject::connect(exportTab, &ExportTab::printTabRequested, win,
                   [win]() { win->setInspectorTab(MainWindow::TabPrint); });

  auto printContext = std::make_shared<PrintContext>();
  // The set name for the hand-over: remembered once the set is on. Connected after
  // showPieces, so a mannequin loaded on the way (which forgets the name) comes first.
  QObject::connect(win->itemBrowser(), &ItemBrowser::piecesActivated, win,
                   [printContext](const QVector<catalog::Piece>&, bool, const QString& title) {
                     printContext->setTitle = title;
                   });

  // What the character wears, as the page lists it. The same list twice is a no-op there.
  auto refreshPrintPieces = [win, print]() {
    QVector<PrintPiece> pieces;
    if (CharacterPanel* cp = win->characterPanel()) {
      for (const WornPiece& w : cp->wornPieces()) {
        const PrintPiece piece = { w.slot, w.itemId, w.name, w.kind };
        pieces.push_back(piece);
      }
    }
    print->setPieces(pieces);
  };
  QObject::connect(win->characterPanel(), &CharacterPanel::customizationChanged, print,
                   refreshPrintPieces);
  // Another model: other pieces, and sizes the list cannot see change (race, body).
  auto modelReplaced = [printContext, print, refreshPrintPieces]() {
    printContext->setTitle.clear();
    refreshPrintPieces();
    print->requestPreview();
  };
  QObject::connect(win, &MainWindow::fileActivated, print,
                   [modelReplaced](GameFile*) { modelReplaced(); });
  QObject::connect(menus, &MenuController::loadFileRequested, print,
                   [modelReplaced](GameFile*) { modelReplaced(); });
  refreshPrintPieces();

  // Hidden parts are not exported, and the item view hides all but one piece. The page is
  // about the whole outfit, so the view goes back to the whole character first.
  auto leaveItemView = [win]() {
    CharacterPanel* cp = win->characterPanel();
    if (cp && cp->itemFocus() >= 0)
      cp->setItemFocus(-1);
  };

  // The measurement: a dry run that writes nothing but the parts report.
  QObject::connect(print, &PrintPanel::previewRequested, print,
                   [host, print, exporters, leaveItemView, src]() {
    WoWModel* m = host->model();
    if (!m) {
      print->setReport(QJsonObject());
      return;
    }
    leaveItemView();
    const BusyCursor busy(src.kind == GameSource::Online);
    QJsonObject report;
    const QString err = exporters->exportPrint(m, QString(), print->previewParameters(), &report);
    if (err.isEmpty())
      print->setReport(report);
    else
      print->setNotice(err, true);      // alone: a setReport first would end the wait
  });

  // The name a print export or a hand-over is given: the set, else the race.
  auto printTitle = [host, printContext]() -> QString {
    if (!printContext->setTitle.isEmpty())
      return printContext->setTitle;
    WoWModel* m = host->model();
    if (m && m->infos.raceID > 0) {
      const auto q = GAMEDATABASE.sqlQuery(
        QString("SELECT Name_Lang FROM ChrRaces WHERE ID = %1").arg(m->infos.raceID));
      if (q.valid && !q.values.empty() && !q.values[0].empty() && !q.values[0][0].isEmpty())
        return q.values[0][0];
    }
    return m ? QFileInfo(m->name()).baseName() : QString::fromUtf8("Figur");
  };

  // How many parts a report lists, for the notice.
  auto partCount = [](const QJsonObject& report) {
    return report.value(QStringLiteral("teile")).toArray().size();
  };

  // Writes a hand-over into `dir`: the parts as one 3MF, the parts report, and uebergabe.json
  // last (Handover.h). Returns the 3MF's path, or an empty string with *err set.
  auto writeHandover = [host, print, exporters, leaveItemView, printTitle, printContext, config,
                        src](const QString& dir, const QMap<QString, QString>& parameters,
                             QString* err) -> QString {
    WoWModel* m = host->model();
    if (!m) {
      *err = QObject::tr("Kein Modell geladen.");
      return QString();
    }
    leaveItemView();
    if (!handover::prepareFolder(dir, err))
      return QString();
    const QString title = printTitle();
    const QString file = QDir(dir).filePath(handover::sanitise(title) + QStringLiteral(".3mf"));
    QJsonObject report;
    {
      const BusyCursor busy(src.kind == GameSource::Online);
      *err = exporters->exportPrint(m, file, parameters, &report);
    }
    if (!err->isEmpty())
      return QString();
    print->setReport(report);

    handover::Context context;
    context.appVersion = QStringLiteral(WMV_QT_VERSION);
    context.gameBuild = config.version;
    context.setName = printContext->setTitle;
    if (m->infos.raceID > 0) {
      const auto q = GAMEDATABASE.sqlQuery(
        QString("SELECT Name_Lang FROM ChrRaces WHERE ID = %1").arg(m->infos.raceID));
      if (q.valid && !q.values.empty() && !q.values[0].empty())
        context.race = q.values[0][0];
      context.gender = m->infos.sexID == 0 ? QStringLiteral("m") : QStringLiteral("w");
    }
    if (parameters.value(QStringLiteral("fit.mode")) == QLatin1String("koerper"))
      context.bodyMm = parameters.value(QStringLiteral("fit.body_mm")).toDouble();
    if (!handover::writeManifest(dir, report, context, err))
      return QString();
    return file;
  };

  QObject::connect(print, &PrintPanel::exportRequested, print,
                   [win, host, print, exporters, leaveItemView, printTitle, partCount,
                    writeHandover, printContext, src](bool toFormwerk) {
    if (!host->model()) {
      print->setNotice(QObject::tr("Kein Modell geladen."), true);
      return;
    }
    if (!toFormwerk) {
      const QString target = exporters->askPrintTarget(win, handover::sanitise(printTitle()));
      if (target.isEmpty())
        return;                       // cancelled
      leaveItemView();
      QJsonObject report;
      QString err;
      {
        const BusyCursor busy(src.kind == GameSource::Online);
        err = exporters->exportPrint(host->model(), target, print->parameters(), &report);
      }
      if (!err.isEmpty()) {
        print->setNotice(err, true);
        return;
      }
      print->setReport(report);       // first: the notice after it scrolls into view
      const int n = partCount(report);
      print->setNotice(QString::fromUtf8("%1 exportiert nach %2")
                         .arg(n == 1 ? QString::fromUtf8("1 Teil")
                                     : QString::fromUtf8("%1 Teile").arg(n))
                         .arg(QDir::toNativeSeparators(QFileInfo(target).absolutePath())),
                       false);
      trace("print export OK -> " + target);
      return;
    }

    if (printContext->cliRunning) {
      print->setNotice(QString::fromUtf8("Die letzte Übergabe wartet noch auf Formwerk."), true);
      return;
    }
    QString err;
    const QString dir = handover::folderFor(QString(), printTitle(), QDateTime::currentDateTimeUtc());
    const QString file = writeHandover(dir, print->parameters(), &err);
    if (file.isEmpty()) {
      print->setNotice(err, true);
      return;
    }
    const QString where = QDir::toNativeSeparators(dir);
    trace("handover written -> " + where);
#ifdef Q_OS_LINUX
    // Not under MViewer's own Qt settings (X11 forced, scaling off): LinuxPlatform.h.
    const auto openFolder = [dir]() { linuxplatform::openFolder(dir); };
#else
    const auto openFolder = [dir]() { QDesktopServices::openUrl(QUrl::fromLocalFile(dir)); };
#endif

    const QString cli = formwerkCli();
    if (cli.isEmpty()) {
      openFolder();
      QString advice = QString::fromUtf8("Übergabe geschrieben: %1. Die Datei %2 ins "
                                         "Formwerk-Fenster ziehen.")
                         .arg(where, QFileInfo(file).fileName());
#ifdef Q_OS_LINUX
      if (formwerkRunning())
        advice += QString::fromUtf8(" (Formwerk läuft, aber sein Befehl „formwerk-cli“ wurde "
                                    "nicht gefunden – in der ini unter [formwerk] cli= "
                                    "eintragen, dann geht es ohne Ziehen.)");
#endif
      print->setNotice(advice, false);
      return;
    }

    // Formwerk's tool waits for the import, up to 20 s. It runs on a thread of its own so the
    // window stays usable meanwhile; the outcome replaces the notice when it comes.
    print->setNotice(QString::fromUtf8("Übergabe geschrieben: %1. Formwerk wird aufgerufen …")
                       .arg(where), false);
    printContext->cliRunning = true;
    auto result = std::make_shared<handover::RunResult>();
    const QStringList args = handover::cliArgs(file);
#ifdef Q_OS_LINUX
    const QProcessEnvironment env = linuxplatform::childEnvironment();
#else
    const QProcessEnvironment env;   // empty: the tool inherits MViewer's, as it always did
#endif
    QThread* worker = QThread::create([cli, args, result, env]() {
      *result = handover::runCli(cli, args, 20000, env);
    });
    QObject::connect(worker, &QThread::finished, print,
                     [worker, result, print, printContext, where, file, openFolder]() {
      worker->deleteLater();
      printContext->cliRunning = false;
      const bool ok = result->started &&
                      (result->exitCode == 0 || result->exitCode == handover::kStillRunning);
      QString text = QString::fromUtf8("Übergabe geschrieben: %1. ").arg(where)
                     + handover::describe(*result);
      if (!ok) {
        openFolder();
        // describe() may end on the tool's own last line, which need not end a sentence.
        if (!text.endsWith(QLatin1Char('.')) && !text.endsWith(QLatin1Char('!')) &&
            !text.endsWith(QLatin1Char('?')))
          text += QLatin1Char('.');
        text += QString::fromUtf8(" Der Ordner ist geöffnet: die Datei %1 ins Formwerk-Fenster "
                                  "ziehen.").arg(QFileInfo(file).fileName());
      }
      print->setNotice(text, !ok);
      trace(QString("formwerk cli: started=%1 exit=%2").arg(result->started).arg(result->exitCode));
    });
    worker->start();
  });

  // Applies a CreatureDisplayInfo -- skin textures and geoset selection -- to a freshly
  // loaded creature model. Everything here follows the wx reference (AnimControl::SetSkin,
  // animcontrol.cpp:1406-1479), with one deliberate deviation: the columns are selected by
  // name, because the wx modern-branch reads them positionally and has an off-by-one that
  // hands ParticleColorID to the skin slot. No refresh afterwards -- geoset visibility and
  // replaceTextures are read per frame.
  //
  // Only for creature models: displays with ExtendedDisplayInfoID (humanoids in an outfit)
  // need the whole character pipeline, MenuController::showCharacterNpc().
  auto applyCreatureDisplay = [](WoWModel* m, int displayId) {
    if (!m || displayId <= 0)
      return;
    auto row = GAMEDATABASE.sqlQuery(QString(
      "SELECT TextureVariationFileDataID1, TextureVariationFileDataID2, "
      "TextureVariationFileDataID3 FROM CreatureDisplayInfo WHERE ID = %1").arg(displayId));
    if (!row.valid || row.values.empty())
      return;

    // Geosets first: the set decides what is visible, the textures only what it wears.
    // GeosetValue 0 is skipped on purpose -- the group stays hidden, exactly as the
    // reference computes it (visible id = 100 * (index + 1) + value).
    std::set<WoWModel::GeosetNum> cgd;
    auto geo = GAMEDATABASE.sqlQuery(QString(
      "SELECT GeosetIndex, GeosetValue FROM CreatureDisplayInfoGeosetData "
      "WHERE CreatureDisplayInfoID = %1").arg(displayId));
    if (geo.valid) {
      for (auto& v : geo.values) {
        const int val = v[1].toInt();
        if (val > 0)
          cgd.insert(100 * (v[0].toInt() + 1) + val);
      }
    }
    m->setCreatureGeosetData(cgd);

    // Skin slots are texture types 11..13; a fourth variation column exists in the data
    // but the engine has no slot for it. A zero id is skipped rather than passed on --
    // updateTextureList(nullptr) would bind GL texture 0 and render the part white.
    for (int i = 0; i < 3; ++i) {
      const int fdid = row.values[0][i].toInt();
      if (fdid > 0)
        m->updateTextureList(GAMEDIRECTORY.getFile(fdid), TEXTURE_GAMEOBJECT1 + i);
    }
  };

  // An activated NPC loads its model file like a tree click would, then dresses it in the
  // display the database names. The preview is captured the first time an NPC is shown --
  // the list grows its pictures through use, the same trade the look library makes.
  //
  // A display with an ExtendedDisplayInfoID is not a creature model at all but a character
  // model in an outfit: its model file is the bare race model, and loading it the creature
  // way showed the NPC in underwear. Those go through the menu controller's character path,
  // the same one the Wowhead NPC import takes.
  auto showNpc = [win, host, menus, applyCreatureDisplay](
                   int creatureId, int displayId, int fileDataId, const QString& name) {
    auto ext = GAMEDATABASE.sqlQuery(QString(
      "SELECT ExtendedDisplayInfoID FROM CreatureDisplayInfo WHERE ID = %1").arg(displayId));
    const int extraId = (ext.valid && !ext.values.empty()) ? ext.values[0][0].toInt() : 0;
    if (extraId != 0) {
      const QString err = menus->showCharacterNpc(displayId, creatureId);
      if (!err.isEmpty()) {
        win->setPathLabel(QObject::tr("%1: %2").arg(name, err));
        trace(QString("npc: character display %1 FAILED: %2").arg(displayId).arg(err));
        return;
      }
      win->setPathLabel(name);
      trace(QString("npc shown: %1 (display %2, character model, extra %3)")
              .arg(name).arg(displayId).arg(extraId));
    } else {
      GameFile* f = GAMEDIRECTORY.getFile((uint)fileDataId);
      if (!f) {
        // Silence here meant a double-click that visibly did nothing. The list is built
        // from the database, the files come from the installation, and the two can disagree.
        win->setPathLabel(QObject::tr("%1: das Modell steckt nicht in den geladenen "
                                      "Spieldaten.").arg(name));
        trace(QString("npc: model file %1 not in the game data").arg(fileDataId));
        return;
      }
      // Through the signal, not through showModel() directly: fileActivated is what tells
      // the menu controller a model arrived (modelChanged -> setModelActionsEnabled), and
      // that is what takes the "Kein Modell geladen" hint off the viewport and un-greys
      // Export. Calling the lambda skipped that half, so an NPC rendered underneath the hint
      // that said nothing was loaded. Qt runs the two receivers in connection order --
      // showModel first, the menu second -- so the model is in place before the menu
      // re-reads the state.
      emit win->fileActivated(f);
      WoWModel* m = host->model();
      if (!m)
        return;
      applyCreatureDisplay(m, displayId);
      win->setPathLabel(name);
      trace(QString("npc shown: %1 (display %2, file %3)").arg(name).arg(displayId).arg(fileDataId));
    }

    const QString thumb = NpcBrowser::thumbPath(displayId);
    if (!QFile::exists(thumb)) {
      QDir().mkpath("userSettings/npc-thumbs");
      if (host->saveScreenshot(thumb)) {
        QImage img(thumb);
        if (!img.isNull()) {
          const int side = qMin(img.width(), img.height());
          img = img.copy((img.width() - side) / 2, (img.height() - side) / 2, side, side)
                   .scaled(96, 96, Qt::KeepAspectRatio, Qt::SmoothTransformation);
          img.save(thumb, "PNG");
        }
        win->npcBrowser()->refreshThumb(displayId);
      }
    }
  };
  QObject::connect(win->npcBrowser(), &NpcBrowser::npcActivated, win, showNpc);
  win->npcBrowser()->initialise();
  trace("menus and item browser built");

  // --armory <url> runs the armory import without the dialog, so it is verifiable
  // headlessly (combined with --shot) instead of only by clicking through the menu.
  // Runs before app.exec(), so a --shot grab afterwards catches the imported character.
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--armory")
      continue;
    const QString url = QString::fromLocal8Bit(argv[i + 1]);
    const QString err = menus->importArmory(url, false);
    trace(err.isEmpty() ? QString("armory import OK: %1").arg(url)
                        : QString("armory import FAILED: %1").arg(err));
  }

  // --dressing-room <url> does the same for a Wowhead anprobe link. Quote it on the
  // command line: the '#' that carries the whole look also starts a comment in most
  // shells, and an unquoted link arrives here truncated to "…/dressing-room".
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--dressing-room")
      continue;
    const QString url = QString::fromLocal8Bit(argv[i + 1]);
    const QString err = menus->importWowheadDressingRoom(url, false);
    trace(err.isEmpty() ? QString("dressing room import OK: %1").arg(url)
                        : QString("dressing room import FAILED: %1").arg(err));
  }

  // --mvlink <code|"game"> takes the appearance from the in-game addon: either the code
  // itself, or the word "game" to read it out of the addon's SavedVariables.
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--mvlink")
      continue;
    const QString arg = QString::fromLocal8Bit(argv[i + 1]);
    QString err;
    if (arg.compare("game", Qt::CaseInsensitive) == 0) {
      err = menus->importMVLinkFromGame(QString(), false);
    } else if (arg.endsWith(".lua", Qt::CaseInsensitive) && QFile::exists(arg)) {
      // A SavedVariables file given directly. Lets the file path be exercised against a
      // scratch copy instead of only against a live WoW installation.
      QString code;
      if (mvlink_read_saved_variables(arg, QString(), &code, &err))
        err = menus->importMVLinkCode(code, false);
    } else {
      err = menus->importMVLinkCode(arg, false);
    }
    trace(err.isEmpty() ? QString("mvlink import OK")
                        : QString("mvlink import FAILED: %1").arg(err));
  }

  // --npc <creatureId|Name> shows a named NPC headlessly -- the only way to prove the
  // display pipeline (skin + geosets, or race model + outfit) without clicking through
  // the browser. It calls showNpc, the browser's own receiver, so both take the same path.
  //
  // The name form exists because creature ids are not portable: the client ships a subset
  // of the creature table, so an id read off a database site is as likely to be absent as
  // present, while the name is what the browser searches by and what a bug report says.
  // Same joins and same escaping as NpcBrowser::refresh, so the flag can only reach rows
  // the list can also reach.
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--npc")
      continue;
    const QString wanted = QString::fromLocal8Bit(argv[i + 1]);
    bool numeric = false;
    const int cid = wanted.toInt(&numeric);
    QString needle = wanted;
    needle.replace('\'', "''");     // Zul'jin, O'ros -- apostrophes are the norm in names
    auto r = GAMEDATABASE.sqlQuery(QString(
      "SELECT Creature.DisplayID1, CreatureModelData.FileDataID, Creature.Name_Lang, "
      "Creature.ID "
      "FROM Creature "
      "JOIN CreatureDisplayInfo ON CreatureDisplayInfo.ID = Creature.DisplayID1 "
      "JOIN CreatureModelData ON CreatureModelData.ID = CreatureDisplayInfo.ModelID "
      "WHERE Creature.DisplayID1 != 0 AND %1 "
      "ORDER BY Creature.ID LIMIT 1")
      .arg(numeric ? QString("Creature.ID = %1").arg(cid)
                   : QString("Creature.Name_Lang = '%1'").arg(needle)));
    if (r.valid && !r.values.empty()) {
      showNpc(r.values[0][3].toInt(), r.values[0][0].toInt(), r.values[0][1].toInt(),
              r.values[0][2]);
      trace(QString("npc flag OK: %1 (creature %2)").arg(wanted).arg(r.values[0][3]));
    } else {
      trace(QString("npc flag FAILED: creature %1 not found").arg(wanted));
    }
  }

  // The look library, scriptable. --look loads a saved look by name; --save-look stores
  // the current character under a name AFTER the import flags above ran, then keeps
  // going -- so one run can import, save and screenshot, and a second run proves the
  // round trip: --mvlink <code> --save-look X --shot a.png must hash-match
  // --look X --shot b.png, colour variants included.
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) == "--look") {
      const QString name = QString::fromLocal8Bit(argv[i + 1]);
      const QString err = menus->loadLook(name);
      trace(err.isEmpty() ? QString("look load OK: %1").arg(name)
                          : QString("look load FAILED: %1").arg(err));
    } else if (QString(argv[i]) == "--save-look") {
      const QString name = QString::fromLocal8Bit(argv[i + 1]);
      const QString err = menus->saveLook(name);
      trace(err.isEmpty() ? QString("look save OK: %1").arg(name)
                          : QString("look save FAILED: %1").arg(err));
    }
  }

  // --clips <id>[,<id>...] selects animation clips for the export below, by the same
  // model animation index the timeline and the Export tab use. Parsed before --export so
  // the animated path is provable headlessly too, not only by clicking the checkbox.
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--clips")
      continue;
    ExportController::Options o = exporters->options();
    o.clips.clear();
    for (const QString& s : QString::fromLocal8Bit(argv[i + 1]).split(',')) {
      bool ok = false;
      const int id = s.trimmed().toInt(&ok);
      if (ok)
        o.clips.push_back(id);
    }
    o.animation = !o.clips.empty();
    exporters->setOptions(o);
    trace(QString("export clips: %1").arg((int)o.clips.size()));
  }

  // --print-height <mm> sets the printed height for an STL export below, the headless twin
  // of the spin box in the Export tab's 3D-print section. Parsed before --export for the
  // same reason --clips is.
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--print-height")
      continue;
    bool ok = false;
    const QString raw = QString::fromLocal8Bit(argv[i + 1]);
    const double mm = raw.toDouble(&ok);
    if (!ok) {
      trace(QString("--print-height: '%1' ist keine Zahl -- ignoriert").arg(raw));
      continue;
    }
    ExportController::Options o = exporters->options();
    o.printHeightMm = mm;
    exporters->setOptions(o);
    trace(QString("print height %1 mm").arg(mm));
  }


  // Keep the scrubber and frame counter in step with playback. The canvas advances
  // the animation itself; this only reads it back.
  auto* uiTick = new QTimer(win);
  QObject::connect(uiTick, &QTimer::timeout, [win]() {
    win->timeline()->tick();
    win->updateStats();     // the measured frame rate in the viewport overlay
  });
  uiTick->start(60);

  // --creature-looks on|off flips the "NPC-Aussehen anbieten" switch of the character tab,
  // with the same refresh of the loaded character (and remembered, like the switch).
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--creature-looks")
      continue;
    const QString v = QString::fromLocal8Bit(argv[i + 1]).toLower();
    const bool on = (v == "on" || v == "1" || v == "an" || v == "ja");
    win->characterPanel()->setShowCreatureLooks(on);
    trace(QString("creature looks %1").arg(on ? "on" : "off"));
  }

  // --customize <optionId>,<choiceId> applies one customization through the same path
  // the panel's pickers use, including the conditional-model check. That is what makes
  // the orc posture verifiable without clicking (and without the armory, which needs a
  // network round trip through a flaky proxy). Like --anim, this has to run after the
  // panel has been given the model.
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--customize")
      continue;
    const QStringList a = QString::fromLocal8Bit(argv[i + 1]).split(',');
    if (a.size() != 2)
      continue;
    WoWModel* cm = win->characterPanel() ? win->characterPanel()->model() : nullptr;
    if (!cm) {
      trace("--customize: no character model loaded");
      continue;
    }
    cm->cd.set(a[0].toUInt(), a[1].toUInt());
    cm->refresh();
    trace(QString("customize option %1 -> choice %2").arg(a[0]).arg(a[1]));
    // Last: on a conditional-model match this replaces the model and frees cm.
    win->characterPanel()->checkPostureVariant(a[1].toUInt());
  }

  // --item / --item-solo / --set drive the item browser's three actions without the list,
  // so the mannequin path, the standalone-model path and set loading are all verifiable
  // from a shot.
  for (int i = 1; i < argc - 1; ++i) {
    const QString a(argv[i]);
    const int id = QString::fromLocal8Bit(argv[i + 1]).toInt();
    if (a == "--item")
      menus->showItem(id, false);
    else if (a == "--item-solo")
      menus->showItem(id, true);
    else if (a == "--set")
      menus->showSet(id, false);
    else if (a == "--transmog-set") {
      // The browser's "Ganzes Set anlegen" for a TransmogSet id (or an ItemSet id, where the
      // cache has no transmog tables), without the list.
      const bool legacy = !catalog::hasTransmogTables(runner);
      const QVector<catalog::Piece> pieces = catalog::pieces(runner, id, legacy);
      if (pieces.isEmpty()) {
        trace(QString("transmog set %1: no pieces").arg(id));
        continue;
      }
      QString title = QString("Set %1").arg(id);
      const catalog::Rows name = runner(QString(legacy
        ? "SELECT Name_Lang FROM ItemSet WHERE ID = %1"
        : "SELECT Name_Lang FROM TransmogSet WHERE ID = %1").arg(id));
      if (!name.isEmpty() && !name.first().isEmpty() && !name.first().first().isEmpty())
        title = name.first().first();
      emit win->itemBrowser()->piecesActivated(pieces, false, title);
      trace(QString("transmog set %1 (%2): %3 pieces").arg(id).arg(title).arg(pieces.size()));
    }
  }

  // --search <text> types into the item browser (and shows it), --browser items|sets picks its
  // mode: the set search is verifiable from a shot.
  for (int i = 1; i < argc - 1; ++i) {
    const QString a(argv[i]);
    if (a == "--browser") {
      win->setCategory(3);
      win->itemBrowser()->setMode(QString::fromLocal8Bit(argv[i + 1]).toLower() == "items"
                                    ? ItemBrowser::Items : ItemBrowser::Sets);
    } else if (a == "--search") {
      win->setCategory(3);
      win->itemBrowser()->setSearchText(QString::fromLocal8Bit(argv[i + 1]));
      trace(QString("item search '%1': %2").arg(QString::fromLocal8Bit(argv[i + 1]))
              .arg(win->itemBrowser()->countText()));
    }
  }

  // --wowhead <url|liste> runs the Wowhead look import without the dialog: either an
  // outfit/transmog-set address to fetch, or a plain list of item ids.
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--wowhead")
      continue;
    const QString arg = QString::fromLocal8Bit(argv[i + 1]);
    std::vector<int> ids;
    if (arg.startsWith("http", Qt::CaseInsensitive)) {
      QString err;
      ids = menus->fetchWowheadItemIds(arg, &err);
      trace(ids.empty() ? QString("wowhead fetch FAILED: %1").arg(err)
                        : QString("wowhead fetch: %1 items").arg((int)ids.size()));
    } else {
      for (const QString& p : arg.split(QRegularExpression("[^0-9-]+"), QString::SkipEmptyParts))
        ids.push_back(p.toInt());
      trace(QString("wowhead list: %1 entries").arg((int)ids.size()));
    }
    if (!ids.empty())
      menus->applyItemIds(ids, "headless");
  }

  // --anim <index> starts a clip by its index into the model's anims[] array. Needed
  // because playback is opt-in now: without it there is no way to reach an animated pose
  // headlessly. Must run AFTER the timeline has been given the model, or there is no
  // animation list to pick from yet.
  for (int i = 1; i < argc - 1; ++i)
    if (QString(argv[i]) == "--anim") {
      const int idx = QString::fromLocal8Bit(argv[i + 1]).toInt();
      const bool ok = win->timeline()->playAnimation(idx);
      trace(QString("anim %1 -> %2").arg(idx).arg(ok ? "playing" : "NOT on this model"));
    }

  // --equip <id>[,<id>...] drives the same path as the panel's id field, so the
  // equipment grid is verifiable without typing into it.
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--equip")
      continue;
    for (const QString& s : QString::fromLocal8Bit(argv[i + 1]).split(',')) {
      bool ok = false;
      const int id = s.trimmed().toInt(&ok);
      if (ok && id > 0 && win->characterPanel()) {
        win->characterPanel()->equip(id);
        trace(QString("equipped item %1").arg(id));
      }
    }
  }

  // --unequip <slot>[,<slot>...] takes single pieces off by CharSlots index -- the
  // headless twin of the equipment rows' "x", same as --equip mirrors the id field.
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--unequip")
      continue;
    for (const QString& p : QString::fromLocal8Bit(argv[i + 1]).split(',', QString::SkipEmptyParts)) {
      win->characterPanel()->unequipSlot(p.toInt());
      trace(QString("unequip slot %1").arg(p.toInt()));
    }
  }

  // --focus <slot> turns on the item view for one CharSlots index (-1 = off), the
  // headless twin of the equipment row's eye.
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--focus")
      continue;
    // toInt() turns anything unparseable into 0, which is CS_HEAD -- a typo would silently
    // focus the helmet slot instead of reporting itself.
    bool ok = false;
    const QString raw = QString::fromLocal8Bit(argv[i + 1]);
    const int slot = raw.toInt(&ok);
    if (!ok) {
      trace(QString("--focus: '%1' ist keine Slot-Nummer -- ignoriert").arg(raw));
      continue;
    }
    win->characterPanel()->setItemFocus(slot);
    trace(QString("item focus %1").arg(slot));
  }

  // The "Druck" tab without clicking. --body-height <cm> and --print-mode tragbar|figur set
  // the page (and are remembered, like the page's own controls); --print-export <file.3mf|
  // file.stl> exports with what the page shows, --handover <folder> writes a hand-over into
  // exactly that folder (no time-stamped subfolder, no Formwerk call: FORMWERK-BRUECKE.md,
  // section 6).
  // A body height that is not a number in the page's range must not become a clamped value:
  // toInt() made "abc", "1,80" and "175.5" into 0 and the spin box into 80 cm, the export ran
  // at that scale with success, and the 80 cm were stored for the next start. A typo in a
  // script is reported instead, and nothing is exported from that command line.
  bool bodyHeightBad = false;
  for (int i = 1; i < argc - 1; ++i) {
    const QString a(argv[i]);
    if (a == "--body-height") {
      const QString raw = QString::fromLocal8Bit(argv[i + 1]).trimmed();
      bool ok = false;
      // A German decimal comma is as good as a point; QString::toDouble reads the C locale.
      const double cm = QString(raw).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
      if (!ok || !std::isfinite(cm) || cm < 80.0 || cm > 230.0) {
        trace(QString("--body-height FAILED: '%1' is not a body height of 80 to 230 cm -- "
                      "nothing changed, no print export").arg(raw));
        bodyHeightBad = true;
#ifdef Q_OS_LINUX
        g_scriptFailed = true;
#endif
        continue;
      }
      print->setBodyHeightCm(qRound(cm));
      trace(QString("print body height %1 cm").arg(print->bodyHeightCm()));
    } else if (a == "--print-mode") {
      print->setMode(QString::fromLocal8Bit(argv[i + 1]).toLower() == "figur"
                       ? PrintPanel::Figure : PrintPanel::Wearable);
    }
  }
  for (int i = 1; i < argc - 1; ++i) {
    const QString a(argv[i]);
    if (a != "--print-export" && a != "--handover")
      continue;
    refreshPrintPieces();             // --equip and friends change the outfit silently
    const QString target = QString::fromLocal8Bit(argv[i + 1]);
    if (bodyHeightBad) {
      trace(a + " FAILED: --body-height was not usable, so the scale is not the one asked for");
#ifdef Q_OS_LINUX
      g_scriptFailed = true;
#endif
      continue;
    }
    if (!print->canExport()) {
      trace(a + " FAILED: nothing ticked to export on the print page");
#ifdef Q_OS_LINUX
      g_scriptFailed = true;
#endif
      continue;
    }
    QString err;
    QString written;
    if (a == "--handover") {
      written = writeHandover(QDir(target).absolutePath(), print->parameters(), &err);
    } else {
      leaveItemView();
      QJsonObject report;
      err = exporters->exportPrint(host->model(), target, print->parameters(), &report);
      if (err.isEmpty()) {
        print->setReport(report);
        written = target;
      }
    }
    trace(err.isEmpty() ? QString("%1 OK -> %2").arg(a, written)
                        : QString("%1 FAILED: %2").arg(a, err));
    if (err.isEmpty() && !exporters->lastReport().isEmpty())
      trace("export report:\n" + exporters->lastReport());
#ifdef Q_OS_LINUX
    if (!err.isEmpty())
      g_scriptFailed = true;
#endif
  }

  // --export <Format>,<Pfad> runs an export without the dialog, so it is verifiable
  // headlessly rather than merely assumed to work.
  for (int i = 1; i < argc - 1; ++i) {
    if (QString(argv[i]) != "--export")
      continue;
    const QStringList a = QString::fromLocal8Bit(argv[i + 1]).split(',');
    if (a.size() != 2)
      continue;
    int idx = -1;
    for (int k = 0; k < (int)exporters->formats().size(); ++k)
      if (exporters->formats()[k].label.compare(a[0], Qt::CaseInsensitive) == 0)
        idx = k;
    const QString err = exporters->exportTo(host->model(), idx, a[1]);
    trace(err.isEmpty() ? QString("export OK -> %1").arg(a[1])
                        : QString("export FAILED: %1").arg(err));
#ifdef Q_OS_LINUX
    if (idx < 0)
      trace(QString("  no exporter called '%1' is loaded").arg(a[0]));
    if (!err.isEmpty())
      g_scriptFailed = true;
#endif
    // What the exporter measured on the written file (STL: size, footprint, warnings) --
    // the trace is the only place a headless run can show it.
    if (err.isEmpty() && !exporters->lastReport().isEmpty())
      trace("export report:\n" + exporters->lastReport());
  }

  // A hand-over or print export asked for from a script ends the run once it is written --
  // the day Formwerk starts MViewer with --handover, it waits for the process to end. With a
  // --shot as well, the shot ends it, as before. (--export alone keeps the window open, as it
  // always has.)
  {
    bool printRun = false, shot = false;
    for (int i = 1; i < argc; ++i) {
      const QString a(argv[i]);
      printRun = printRun || a == "--handover" || a == "--print-export";
      shot = shot || a == "--shot";
    }
    if (printRun && !shot)
      QTimer::singleShot(0, &app, &QApplication::quit);
  }

  win->show();

  // The GL context is set up in GLHost::showEvent, i.e. after show(). If it did
  // not come up, report why to a file and quit -- otherwise the window just sits
  // there doing nothing and the reason stays invisible.
  QTimer::singleShot(2500, [host]() {
    if (host->isReady())
      return;
    const QString why = host->lastError().isEmpty()
                          ? QStringLiteral("video never initialised and no error was recorded "
                                           "-- showEvent/initVideo did not run at all")
                          : host->lastError();
    QFile f("userSettings/qt-frontend-error.txt");
    if (f.open(QIODevice::WriteOnly | QIODevice::Text))
      QTextStream(&f) << why << "\n";
    trace("FATAL: OpenGL init failed -- " + why);
#ifdef Q_OS_LINUX
    g_scriptFailed = true;
#endif

    // This is the likeliest failure on hardware we have never seen -- remote desktop, a VM
    // without GPU passthrough, an ancient display driver. Writing it only to a file the user
    // does not know about made the application appear to vanish two seconds after launch.
    if (!g_scripted) {
      QMessageBox box(QMessageBox::Critical, QString(WMV_APP_NAME),
                      QObject::tr("Die 3D-Ansicht konnte nicht gestartet werden."),
                      QMessageBox::Ok);
#ifdef Q_OS_LINUX
      box.setInformativeText(
          QObject::tr("Das Programm braucht OpenGL über X11 (GLX). Häufige Ursachen:\n\n"
                      "• kein OpenGL-Treiber installiert (Mesa bzw. der NVIDIA-Treiber)\n"
                      "• Sitzung ohne GLX, etwa über SSH, VNC oder Remotedesktop\n"
                      "• die Umgebungsvariable QT_QPA_PLATFORM nennt eine Plattform ohne "
                      "OpenGL (offscreen, vnc …)\n"
                      "• virtuelle Maschine ohne 3D-Beschleunigung"));
#else
      box.setInformativeText(
          QObject::tr("Das Programm braucht OpenGL. Häufige Ursachen:\n\n"
                      "• Start über Remotedesktop — dort steht meist kein OpenGL bereit\n"
                      "• Grafiktreiber veraltet oder nur der Windows-Standardtreiber aktiv\n"
                      "• virtuelle Maschine ohne Grafikdurchreichung"));
#endif
      box.setDetailedText(why);
      box.exec();
    }
    qApp->quit();
  });

  const int rc = app.exec();
  if (g_restart) {
    trace("restarting for the new game data source");
#ifdef Q_OS_LINUX
    QProcess::startDetached(linuxplatform::programFile(), QStringList());
#else
    QProcess::startDetached(QCoreApplication::applicationFilePath(), QStringList());
#endif
  }
#ifdef Q_OS_LINUX
  if (g_scripted && g_scriptFailed && rc == 0)
    return 1;
#endif
  return rc;
}
