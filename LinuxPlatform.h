#ifndef LINUXPLATFORM_H
#define LINUXPLATFORM_H

// What the program needs from the platform that Windows gives it differently. Compiled on
// Linux only; main.cpp, GLHost.cpp and the CMake build branch here.
//
// Folders. On Windows everything lives next to the executable: the bundled data (games/, dbd/,
// the listfile, plugins/) and what the program writes (userSettings/, wowdb.sqlite, the log).
// All of it is opened relative to the working directory, which main() pins to that folder.
// An installed program's folder is read-only on Linux, so the working directory is a per-user
// one instead:
//
//   $XDG_DATA_HOME/MViewer    (normally ~/.local/share/MViewer; MVIEWER_DATA_HOME overrides)
//
// The bundled data is made reachable from there through symbolic links to the program folder,
// refreshed on every start. A real file in the per-user folder is never replaced -- a
// listfile.csv put there by hand wins over a bundled one. The plugins and the two add-ons are
// taken from the program folder directly, and the online mode's download cache defaults to
// $XDG_CACHE_HOME/MViewer/cdn-cache (GameSource.cpp).
//
// Display. The viewport is a native child window with an OpenGL context of its own, and GLEW
// as distributions build it talks GLX. So the program runs on X11 -- under a Wayland session
// through XWayland. On Wayland itself the 3D view stays black (the frames of the viewport's own
// context do not reach the screen); MVIEWER_ALLOW_WAYLAND starts the program there all the same,
// for trying it out.

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

class QWidget;

namespace linuxplatform {

// First thing in main(), before QApplication and before anything is written: picks the X11
// platform plugin, switches Qt's own high-DPI scaling off (the program scales itself, see
// Theme.h), sets the OpenGL format every window is created with, makes relative paths on the
// command line absolute and enters the per-user folder. Ends the program, saying why, when
// there is no display to open a window on or the per-user folder cannot be written to.
void prepare(int argc, char** argv);

// The environment for a program MViewer starts (Formwerk's tool, the file manager): the
// current one with the Qt variables prepare() set or removed put back as they were when
// MViewer was started. Without this a Dolphin opened for the hand-over folder would inherit
// "X11 only, no scaling" and come up under XWayland, small or blurred, on a HiDPI Plasma.
QProcessEnvironment childEnvironment();

// Shows a folder in the desktop's file manager (xdg-open), started with childEnvironment().
// Falls back to QDesktopServices when xdg-open cannot be started.
void openFolder(const QString& dir);

// Once QApplication exists: false when the program landed on Wayland, where the 3D view does
// not work; the user has been told. Scripted runs and MVIEWER_ALLOW_WAYLAND go on.
bool sessionSupported(bool scripted);

// The plugins in `folder` that did not load, one "file: reason" each. The engine says so on
// stdout only, and the format is then simply missing from the export menu.
QStringList pluginProblems(const QString& folder);

// Tells the user about them in a message box, once per set of problems.
void showPluginProblems(QWidget* parent, const QStringList& problems);

// Once QApplication exists: links the program folder's bundled data into the per-user folder.
void linkProgramData();

// The folder the program was started from, before prepare() left it.
QString launchDir();

// The file that starts the program again. Normally the executable; from an AppImage it is the
// image file ($APPIMAGE), because the executable lies in a mount that goes away together
// with the process that is about to end.
QString programFile();

// The folder a file dialog starts in. The working directory is the per-user data folder, so a
// dialog that is given nothing, or a bare file name, would open in there, among games/ and
// userSettings/. Returns `remembered` when that folder still exists, otherwise its nearest
// existing parent, and the home folder when nothing was remembered.
QString dialogFolder(const QString& remembered);

// QFileDialog::getSaveFileName() for a file whose type is given by `filter`, with the file
// name extension looked after. The Windows dialog appends the extension of the chosen filter
// to a name typed without one; Qt's own dialog, which is what runs on a desktop without a
// Qt 5 platform theme, returns the name as typed -- and the exporters then write "figur"
// instead of "figur.obj". The suggested name is given its extension, and a name that comes
// back without one of the chosen filter's gets it (asking first if that file already exists).
QString saveFileName(QWidget* parent, const QString& title, const QString& suggested,
                     const QString& filter);

// A World of Warcraft installation in one of the places Wine front-ends put it (the default
// Wine prefix, Lutris, Bottles, Steam), or an empty string. The folder is the one that holds
// .build.info. Stands in for the fixed "C:/Program Files (x86)/World of Warcraft" that the
// Windows build tries before it asks.
QString findWoWInstall();

// Creates the OpenGL context for `host` (a native widget that is already shown) and makes it
// current. On failure returns false and says why in `error`.
bool createGLContext(QWidget* host, QString* error);

// What the engine's VideoSettings calls for SetCurrent() and SwapBuffers(); GLHost registers
// them. Kept out of this header's includes: Qt's OpenGL headers and GLEW's do not mix in one
// source file, so LinuxPlatform.cpp never sees the engine's video.h.
void makeGLContextCurrent();
void swapGLBuffers();

}  // namespace linuxplatform

#endif
