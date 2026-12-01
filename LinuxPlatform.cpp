#include "LinuxPlatform.h"

#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <QApplication>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMessageBox>
#include <QOpenGLContext>
#include <QPluginLoader>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QSurfaceFormat>
#include <QTimer>
#include <QUrl>
#include <QWidget>
#include <QWindow>

namespace {

QString g_launchDir;

// The Qt variables prepare() changes for this process, and what they were before it did.
// Programs MViewer starts get them back (childEnvironment()). The process itself keeps its
// own values for good: Qt may read some of them again later (screen changes), and a scale
// factor that came back would make the program draw into a corner of its viewport.
const char* const kForcedVariables[] = { "QT_QPA_PLATFORM", "QT_AUTO_SCREEN_SCALE_FACTOR",
                                         "QT_ENABLE_HIGHDPI_SCALING", "QT_SCALE_FACTOR",
                                         "QT_SCREEN_SCALE_FACTORS" };
const int kForcedCount = int(sizeof(kForcedVariables) / sizeof(kForcedVariables[0]));
bool g_originalSet[kForcedCount] = { false, false, false, false, false };
QByteArray g_originalValue[kForcedCount];
bool g_originalsSaved = false;

// --- command line -----------------------------------------------------------------------------

bool isRelativePath(const QString& p)
{
  return !p.isEmpty() && QDir::isRelativePath(p);
}

char* absoluteArg(const QString& path)
{
  // Lives as long as the process, like the argv it replaces an entry of.
  return strdup(QFile::encodeName(QDir::cleanPath(QDir(g_launchDir).absoluteFilePath(path))).constData());
}

// The program resolves every path against its working directory, and that is about to become
// the per-user folder. A relative path typed in a shell means the shell's folder.
void absolutizeArguments(int argc, char** argv)
{
  // The install folder: the first argument, when it is not an option and names a folder.
  if (argc > 1) {
    const QString first = QFile::decodeName(argv[1]);
    if (!first.startsWith("--") && isRelativePath(first)
        && QFileInfo(QDir(g_launchDir).absoluteFilePath(first)).isDir())
      argv[1] = absoluteArg(first);
  }

  for (int i = 1; i < argc - 1; ++i) {
    const QString arg = QFile::decodeName(argv[i]);
    const QString value = QFile::decodeName(argv[i + 1]);
    // --print-export and --handover came with 2.0 and name a file or folder like --shot.
    if (arg == "--shot" || arg == "--cache" || arg == "--print-export" || arg == "--handover") {
      if (isRelativePath(value) && !value.startsWith("--"))
        argv[i + 1] = absoluteArg(value);
    } else if (arg == "--export") {                       // "<format>,<path>"
      const int comma = value.indexOf(',');
      if (comma > 0 && isRelativePath(value.mid(comma + 1))) {
        const QByteArray joined = QFile::encodeName(value.left(comma + 1))
                                  + QByteArray(absoluteArg(value.mid(comma + 1)));
        argv[i + 1] = strdup(joined.constData());
      }
    }
  }
}

// --- a start that cannot go on -----------------------------------------------------------------

// The options that make a run a scripted one, as main() reads them: such a run must never stop
// on a dialog.
bool scriptedRun(int argc, char** argv)
{
  for (int i = 1; i < argc; ++i)
    for (const char* option : { "--shot", "--export", "--install-blender-addon",
                                "--install-mvlink-addon", "--handover", "--print-export" })
      if (std::strcmp(argv[i], option) == 0)
        return true;
  return false;
}

// Ends the program before it has written anything. Started from the desktop's menu nobody sees
// stderr, so the reason is shown in a message box as well -- when there is a display to show it
// on and the run is not a scripted one.
[[noreturn]] void refuseToStart(int argc, char** argv, bool display, const QString& what,
                                const QString& detail)
{
  std::fprintf(stderr, "MViewer: %s\n%s\n", qPrintable(what), qPrintable(detail));
  if (display && !scriptedRun(argc, argv)) {
    QApplication app(argc, argv);
    QMessageBox box(QMessageBox::Critical, QStringLiteral("MViewer"), what, QMessageBox::Ok);
    box.setInformativeText(detail);
    box.exec();
  }
  std::exit(1);
}

// --- the per-user folder ----------------------------------------------------------------------

QString userDataDir()
{
  const QString fromEnv = QFile::decodeName(qgetenv("MVIEWER_DATA_HOME"));
  if (!fromEnv.isEmpty())
    return QDir::cleanPath(QDir(g_launchDir).absoluteFilePath(fromEnv));
  return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/MViewer";
}

// One bundled file: a link in the per-user folder that points at it. A link left by another
// installation (or by this one before it moved) is repointed; anything that is not a link was
// put there by the user and stays.
void linkFile(const QString& source, const QString& target)
{
  const QFileInfo t(target);
  if (t.isSymLink()) {
    if (QFileInfo(t.symLinkTarget()) == QFileInfo(source) && t.exists())
      return;
    QFile::remove(target);
  } else if (t.exists()) {
    return;
  }
  if (!QFile::link(source, target))
    std::fprintf(stderr, "MViewer: could not link %s -> %s\n",
                 qPrintable(target), qPrintable(source));
}

// A bundled folder: real folders with links to the files. Linking the folder itself would not
// do -- the listfile is opened as "games/wow/<version>/../../../listfile.csv", and ".." out of
// a linked folder leads to the program folder rather than back here.
void linkTree(const QString& source, const QString& target)
{
  if (!QDir().mkpath(target))
    return;

  // Links whose file is gone: the data definitions of a version that is no longer bundled.
  const QFileInfoList present = QDir(target).entryInfoList(
    QDir::Files | QDir::Dirs | QDir::System | QDir::Hidden | QDir::NoDotAndDotDot);
  for (const QFileInfo& fi : present)
    if (fi.isSymLink() && !fi.exists())
      QFile::remove(fi.absoluteFilePath());

  const QFileInfoList entries =
    QDir(source).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
  for (const QFileInfo& fi : entries) {
    // canonicalFilePath: in a build tree the program folder itself holds links into the
    // source tree, and a link to a link breaks when the build tree goes away first.
    const QString real = fi.canonicalFilePath();
    if (real.isEmpty())
      continue;
    if (fi.isDir())
      linkTree(real, target + "/" + fi.fileName());
    else
      linkFile(real, target + "/" + fi.fileName());
  }
}

// --- OpenGL -----------------------------------------------------------------------------------

QOpenGLContext* g_context = nullptr;
QPointer<QWindow> g_surface;

}  // namespace

namespace linuxplatform {

QProcessEnvironment childEnvironment()
{
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  if (!g_originalsSaved)
    return env;
  for (int k = 0; k < kForcedCount; ++k) {
    const QString name = QString::fromLatin1(kForcedVariables[k]);
    if (g_originalSet[k])
      env.insert(name, QString::fromLocal8Bit(g_originalValue[k]));
    else
      env.remove(name);
  }
  return env;
}

void openFolder(const QString& dir)
{
  // What QDesktopServices does on a desktop without a Qt platform theme of its own, but with
  // the environment the session gave MViewer instead of the one MViewer runs Qt with.
  QProcess opener;
  opener.setProgram(QStringLiteral("xdg-open"));
  opener.setArguments(QStringList() << QUrl::fromLocalFile(dir).toString());
  opener.setProcessEnvironment(childEnvironment());
  opener.setStandardInputFile(QProcess::nullDevice());
  opener.setStandardOutputFile(QProcess::nullDevice());
  opener.setStandardErrorFile(QProcess::nullDevice());
  if (!opener.startDetached())
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void prepare(int argc, char** argv)
{
  // QCoreApplication does this in its constructor. Everything below, and the first trace line
  // in main(), turns file names into bytes before one exists -- in the "C" locale Qt would
  // settle on an ASCII codec for the rest of the run, and a home folder with an umlaut in it
  // would stop being found.
  setlocale(LC_ALL, "");

  for (int k = 0; k < kForcedCount; ++k) {
    g_originalSet[k] = qEnvironmentVariableIsSet(kForcedVariables[k]);
    g_originalValue[k] = qgetenv(kForcedVariables[k]);
  }
  g_originalsSaved = true;

  const QByteArray platform = qgetenv("QT_QPA_PLATFORM");

  // No desktop session at all: Qt would abort with a core dump and a text about platform
  // plugins. Not asked when a platform was named, which may be one that needs no display.
  bool platformArgument = false;
  for (int i = 1; i < argc; ++i)
    platformArgument = platformArgument || std::strcmp(argv[i], "-platform") == 0;
  if (platform.isEmpty() && !platformArgument && qEnvironmentVariableIsEmpty("DISPLAY")
      && qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
    refuseToStart(argc, argv, false,
                  QStringLiteral("there is no display to open a window on."),
                  QStringLiteral("Neither DISPLAY nor WAYLAND_DISPLAY is set. Start MViewer from "
                                 "a desktop session;\nfor a run without a screen use xvfb-run "
                                 "(e.g. xvfb-run -a MViewer <id> --online eu --shot bild.png)."));

  // X11, see the header. Only chosen when there is an X server to talk to; an explicit
  // platform that is not Wayland (offscreen, vnc, ...) is left alone.
  if (!qEnvironmentVariableIsSet("MVIEWER_ALLOW_WAYLAND") && !qEnvironmentVariableIsEmpty("DISPLAY")
      && (platform.isEmpty() || platform.contains("wayland")))
    qputenv("QT_QPA_PLATFORM", "xcb");
  // A Wayland session without an X server. Left to itself Qt may still try X11 and abort; on
  // Wayland the program at least comes far enough to say what it needs (sessionSupported).
  else if (platform.isEmpty() && !platformArgument && qEnvironmentVariableIsEmpty("DISPLAY"))
    qputenv("QT_QPA_PLATFORM", "wayland");

  // The program scales its own measures from the screen's logical DPI (--ui-scale pins it) and
  // reads the viewport back in widget pixels. A device pixel ratio other than 1 -- which desktop
  // sessions switch on through these variables -- would make it draw into a corner of the frame.
  qputenv("QT_AUTO_SCREEN_SCALE_FACTOR", "0");
  qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");
  qunsetenv("QT_SCALE_FACTOR");
  qunsetenv("QT_SCREEN_SCALE_FACTORS");

  // The format of every window and of the viewport's context: the engine draws with the fixed
  // function pipeline (a compatibility context, which is what a request without a version and
  // profile gets), into a double-buffered surface with depth and stencil. The X visual is
  // chosen when a window is created, so this has to be in place before the first one.
  QSurfaceFormat format;
  format.setRenderableType(QSurfaceFormat::OpenGL);
  format.setDepthBufferSize(24);
  format.setStencilBufferSize(8);
  format.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
  format.setSwapInterval(1);
  QSurfaceFormat::setDefaultFormat(format);

  g_launchDir = QDir::currentPath();
  absolutizeArguments(argc, argv);

  const QString dir = userDataDir();
  // A relative MVIEWER_DATA_HOME was relative to the folder the program was started from. A
  // restart from the menu starts in the data folder, so hand the absolute path on.
  if (qEnvironmentVariableIsSet("MVIEWER_DATA_HOME"))
    qputenv("MVIEWER_DATA_HOME", QFile::encodeName(dir));
  // Going on in the folder the program was started from would put the database cache, the
  // settings and the log there -- from the desktop's menu that is the home folder.
  if (!QDir().mkpath(dir) || !QDir::setCurrent(dir) || !QFileInfo(dir).isWritable())
    refuseToStart(argc, argv, true,
                  QString::fromUtf8("In den Datenordner kann nicht geschrieben werden."),
                  QString::fromUtf8("%1\n\nMViewer legt dort seinen Datenbank-Cache (rund "
                                    "100 MB), die Einstellungen und das Protokoll ab. Der Ordner "
                                    "ist normalerweise »~/.local/share/MViewer«; die "
                                    "Umgebungsvariable MVIEWER_DATA_HOME legt einen anderen fest.")
                    .arg(dir));
}

bool sessionSupported(bool scripted)
{
  if (!QGuiApplication::platformName().startsWith(QLatin1String("wayland")))
    return true;

  // Reached without an X server (DISPLAY is empty) or with MVIEWER_ALLOW_WAYLAND. Qt's widgets
  // work there, the viewport's own context does not get its frames onto the screen: the 3D
  // view stays black. A picture read back for --shot is right, so scripted runs go on.
  const bool allowed = qEnvironmentVariableIsSet("MVIEWER_ALLOW_WAYLAND");
  std::fprintf(stderr,
               "MViewer: running on Wayland without X11. The 3D view is known to stay black "
               "there;\nthe program needs XWayland (%s).\n",
               allowed ? "MVIEWER_ALLOW_WAYLAND is set, going on -- experimental"
                       : scripted ? "scripted run, going on" : "not starting");
  if (allowed || scripted)
    return true;

  QMessageBox box(QMessageBox::Critical, QStringLiteral("MViewer"),
                  QString::fromUtf8("MViewer braucht X11 – unter Wayland also XWayland."),
                  QMessageBox::Ok);
  box.setInformativeText(
    QString::fromUtf8("Diese Sitzung läuft unter Wayland, und ein X-Server ist nicht erreichbar "
                      "(DISPLAY ist leer). Ohne ihn bliebe die 3D-Ansicht schwarz.\n\n"
                      "KDE Plasma und GNOME starten XWayland von selbst, wenn es installiert ist "
                      "(Paket xorg-xwayland bzw. xwayland)."));
  box.setDetailedText(
    QString::fromUtf8("Zum Ausprobieren trotzdem starten: MVIEWER_ALLOW_WAYLAND=1 mviewer"));
  box.exec();
  return false;
}

QStringList pluginProblems(const QString& folder)
{
  QStringList problems;
  const QFileInfoList files =
    QDir(folder).entryInfoList(QStringList() << QStringLiteral("*.so"), QDir::Files, QDir::Name);
  for (const QFileInfo& fi : files) {
    // Loaded already when the engine could load it; then this only looks it up.
    QPluginLoader loader(fi.absoluteFilePath());
    if (!loader.load())
      problems << fi.fileName() + QStringLiteral(": ") + loader.errorString();
  }
  return problems;
}

void showPluginProblems(QWidget* parent, const QStringList& problems)
{
  if (problems.isEmpty())
    return;

  // Once per problem, not on every start: somebody who never exports FBX can live without it.
  const QString all = problems.join(QLatin1Char('\n'));
  QSettings seen(QStringLiteral("userSettings/qt-frontend.ini"), QSettings::IniFormat);
  if (seen.value(QStringLiteral("linux/pluginProblems")).toString() == all)
    return;

  QStringList names;
  for (const QString& p : problems)
    names << p.section(QLatin1Char(':'), 0, 0);
  const bool fbx = all.contains(QLatin1String("fbx"), Qt::CaseInsensitive);

  // After the main window is up, not in front of the splash screen.
  QTimer::singleShot(1500, parent, [parent, all, names, fbx]() {
    QMessageBox box(QMessageBox::Warning, QStringLiteral("MViewer"),
                    QString::fromUtf8("Ein Plugin konnte nicht geladen werden: %1")
                      .arg(names.join(QStringLiteral(", "))),
                    QMessageBox::Ok, parent);
    box.setInformativeText(
      QString::fromUtf8("%1Meist fehlt dem System eine Bibliothek, die das Plugin braucht; "
                        "ihr Name steht in den Details. Dieser Hinweis erscheint nur einmal, "
                        "der Grund steht auch in userSettings/log.txt im Datenordner.")
        .arg(fbx ? QString::fromUtf8("Der FBX-Export (der Weg nach Blender) steht deshalb "
                                     "nicht zur Verfügung. ")
                 : QString()));
    box.setDetailedText(all);
    box.exec();
    QSettings(QStringLiteral("userSettings/qt-frontend.ini"), QSettings::IniFormat)
      .setValue(QStringLiteral("linux/pluginProblems"), all);
  });
}

void linkProgramData()
{
  const QString program = QCoreApplication::applicationDirPath();
  const QString user = QDir::currentPath();
  if (QFileInfo(program) == QFileInfo(user))
    return;                                   // MVIEWER_DATA_HOME names the program folder

  for (const char* tree : { "games", "dbd" })
    if (QFileInfo(program + "/" + tree).isDir())
      linkTree(program + "/" + tree, user + "/" + tree);

  for (const char* file : { "extraEncryptionKeys.csv", "listfile.csv" }) {
    const QFileInfo fi(program + "/" + file);
    if (fi.exists())
      linkFile(fi.canonicalFilePath(), user + "/" + file);
    else if (QFileInfo(user + "/" + file).isSymLink() && !QFileInfo::exists(user + "/" + file))
      QFile::remove(user + "/" + file);       // a link to a bundled file that is gone
  }

  // Nothing in the program says so otherwise: it starts, and the file tree is empty.
  if (!QFileInfo::exists(user + "/listfile.csv"))
    std::fprintf(stderr,
                 "MViewer: no listfile.csv, so the file tree will be empty. It is neither in the "
                 "program folder (%s)\nnor in the data folder (%s). The community listfile is at\n"
                 "https://github.com/wowdev/wow-listfile/releases/latest/download/community-listfile.csv\n",
                 qPrintable(program), qPrintable(user));
}

QString launchDir()
{
  return g_launchDir;
}

QString programFile()
{
  const QString image = QFile::decodeName(qgetenv("APPIMAGE"));
  if (!image.isEmpty() && QFileInfo(image).isFile())
    return image;
  return QCoreApplication::applicationFilePath();
}

QString dialogFolder(const QString& remembered)
{
  if (remembered.isEmpty() || QDir::isRelativePath(remembered))
    return QDir::homePath();
  QDir dir(remembered);
  while (!dir.exists() && dir.cdUp()) {
  }
  return dir.exists() && !dir.isRoot() ? dir.absolutePath() : QDir::homePath();
}

QString saveFileName(QWidget* parent, const QString& title, const QString& suggested,
                     const QString& filter)
{
  // The "*.ext" patterns of a filter, whichever way it is written: Qt's
  // "PNG-Bild (*.png);;JPEG (*.jpg *.jpeg)" or the exporters' "FBX files (*.fbx)|*.fbx".
  const auto extensions = [](const QString& of) {
    QStringList found;
    QRegularExpressionMatchIterator it =
      QRegularExpression(QStringLiteral("\\*(\\.[A-Za-z0-9]+)")).globalMatch(of);
    while (it.hasNext())
      found << it.next().captured(1);
    return found;
  };
  // Not "has a suffix": in "Ork v1.5" everything after the last dot would pass for one.
  const auto complete = [](const QString& name, const QStringList& known) {
    for (const QString& extension : known)
      if (name.endsWith(extension, Qt::CaseInsensitive))
        return true;
    return known.isEmpty();
  };

  QString start = suggested;
  if (!start.isEmpty() && !complete(start, extensions(filter)))
    start += extensions(filter).first();

  for (;;) {
    QString chosen;
    QString path = QFileDialog::getSaveFileName(parent, title, start, filter, &chosen);
    const QStringList known = extensions(chosen.isEmpty() ? filter : chosen);
    if (path.isEmpty() || complete(path, known))
      return path;

    // Typed without the extension. The dialog asked about overwriting the name as typed, not
    // about the file that is going to be written.
    path += known.first();
    if (!QFileInfo::exists(path)
        || QMessageBox::question(parent, title,
                                 QString::fromUtf8("%1 gibt es schon. Überschreiben?")
                                   .arg(QDir::toNativeSeparators(path)),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
             == QMessageBox::Yes)
      return path;
    start = path;
  }
}

QString findWoWInstall()
{
  const QString home = QDir::homePath();

  // Wine prefixes: the default one, then every prefix of the front-ends that keep theirs in a
  // folder of their own. Each of those folders holds one prefix per game or "bottle".
  QStringList prefixes;
  prefixes << home + "/.wine";
  const QStringList collections = {
    home + "/Games",                                                      // Lutris
    home + "/.local/share/bottles/bottles",                               // Bottles
    home + "/.var/app/com.usebottles.bottles/data/bottles/bottles",       // Bottles (Flatpak)
    home + "/.local/share/Steam/steamapps/compatdata",                    // Steam (Proton)
    home + "/.steam/steam/steamapps/compatdata",
  };
  for (const QString& collection : collections) {
    const QFileInfoList entries =
      QDir(collection).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo& fi : entries)
      prefixes << fi.absoluteFilePath() << fi.absoluteFilePath() + "/pfx";  // pfx: Proton
  }

  for (const QString& prefix : prefixes) {
    for (const char* programs : { "Program Files (x86)", "Program Files" }) {
      const QString folder = prefix + "/drive_c/" + programs + "/World of Warcraft";
      if (QFile::exists(folder + "/.build.info"))
        return folder;
    }
    // Installed without a Windows path in between, e.g. ~/Games/World of Warcraft.
    if (QFile::exists(prefix + "/.build.info"))
      return prefix;
  }
  return QString();
}

bool createGLContext(QWidget* host, QString* error)
{
  auto fail = [error](const QString& what) {
    if (error)
      *error = what;
    return false;
  };

  host->winId();                              // the native window, if it does not exist yet
  QWindow* window = host->windowHandle();
  if (!window || !window->supportsOpenGL())
    return fail(QStringLiteral("the Qt platform plugin \"%1\" gives the viewport no OpenGL surface")
                  .arg(QGuiApplication::platformName()));

  if (!g_context) {
    g_context = new QOpenGLContext(qApp);
    g_context->setFormat(window->requestedFormat());
    if (!g_context->create()) {
      delete g_context;
      g_context = nullptr;
      return fail(QStringLiteral("no OpenGL context could be created (is a GL driver installed?)"));
    }
  }

  g_surface = window;
  if (!g_context->makeCurrent(window))
    return fail(QStringLiteral("the OpenGL context could not be made current on the viewport"));

  return true;
}

void makeGLContextCurrent()
{
  if (g_context && g_surface)
    g_context->makeCurrent(g_surface);
}

void swapGLBuffers()
{
  if (g_context && g_surface)
    g_context->swapBuffers(g_surface);
}

}  // namespace linuxplatform
