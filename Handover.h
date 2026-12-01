#ifndef HANDOVER_H
#define HANDOVER_H

// The hand-over to Formwerk, the owner's CAD: a folder with the exported parts and one
// manifest, uebergabe.json, that says what the parts are and how large they are meant to be.
//
// A folder and not a connection, because that is the only transport that works in every
// setup. Formwerk's remote control is a Unix socket and switched off on Windows, where
// MViewer runs; its plugins cannot receive a file at all. A folder can be dragged into
// Formwerk today, read by its command-line tool where one is configured, and later be
// asked for by Formwerk itself (MViewer.exe --handover <dir>) -- the format is the contract,
// not the way it travels. FORMWERK-BRUECKE.md is the description for the reader of the files.
//
// Three rules follow from "another program reads this":
//  - The manifest is written LAST and atomically. Its presence means the folder is complete;
//    a reader that polls for it never sees half an export.
//  - Nothing a set or an item is called reaches the file system or a command line unfiltered.
//    Names become one harmless path component (sanitise); programs are started with an
//    argument list, never through a shell.
//  - The socket is never spoken to from here. Formwerk's own CLI owns the version handshake.
//
// QtCore only: no engine header, no widget, so the whole unit is tested offscreen
// (tests/handovertest).

#include <QDateTime>
#include <QJsonObject>
#include <QMap>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

namespace handover {

// The manifest's file name inside the hand-over folder, and what its first two fields say.
extern const char* const kManifestFile;     // "uebergabe.json"
extern const char* const kManifestFormat;   // "mviewer-uebergabe"
const int kManifestVersion = 1;

// What the exporter cannot know about its parts: who wears them and what they belong to.
struct Context
{
  QString appVersion;   // "2.0.0"
  QString gameBuild;    // the game version the models were read from, "12.0.1.65432"
  QString setName;      // empty = no set, just what the character wears
  QString race;         // as the interface names it, "Mensch"
  QString gender;       // "m" | "w"
  int setId = 0;        // 0 = no set
  double bodyMm = 0;    // the wearer's body height the parts were scaled to; 0 = not scaled
                        // to a person (a figure of a given height)
};

// One harmless file or folder name out of any text: letters and digits of every script,
// spaces, '-', '_' and '.' survive, everything else -- path separators, quotes, wildcards,
// whatever a shell reads as syntax, control characters -- is dropped or becomes a separator.
// No leading or trailing dot or space, never a Windows device name (CON, NUL, COM1 ...),
// at most 60 characters, never empty ("Unbenannt"). Idempotent.
QString sanitise(const QString& text);

// "<Dokumente>/MViewer/Formwerk-Uebergabe": where hand-overs go unless the caller knows
// better. Not next to the executable like the caches: these are the user's exports, and the
// uninstaller must never take them along.
QString defaultBase();

// "<base>/<yyyyMMdd-HHmmss>-<sanitise(title)>", numbered "-2", "-3" ... if that folder
// exists already. The stamp is the given instant in UTC, whatever zone it is passed in, so
// folders sort by time on every machine. Creates nothing. An empty base is defaultBase().
QString folderFor(const QString& base, const QString& title, const QDateTime& utc);

// Makes the folder and removes a manifest left in it by an earlier hand-over: from here until
// writeManifest() the folder is "not complete", and a reader waiting for the manifest must
// not find an old one that describes other files. Call before the export starts.
bool prepareFolder(const QString& dir, QString* err);

// The manifest as an object, without touching a disk: `teile` is the exporter's parts report
// (<base>.teile.json, format "mviewer-teile" version 1), `fileBytes` the size of every file
// its parts name. The parts are passed on field by field, unknown fields included, so the
// exporter can say more without this unit having to learn it. Used by writeManifest; public
// for the test and for whoever wants to show the manifest before it is written.
QJsonObject buildManifest(const QJsonObject& teile, const Context& context,
                          const QMap<QString, qint64>& fileBytes, const QDateTime& createdUtc);

// Writes <dir>/uebergabe.json. Refuses -- with a German sentence in *err, no manifest in the
// folder afterwards, not even an older one -- when the report is not a parts report, lists
// no part, or names a file that is not in `dir` as a non-empty regular file. A manifest that
// promises a missing file is worse than none: the reader would import the rest and nobody
// would miss the piece. `datei` entries are reduced to their file name, which may hold no
// colon and start with no dot; a hand-over never points outside its folder. Should an older
// manifest resist being removed, *err says that too. Without an existing `dir` nothing is
// touched at all -- an empty one would mean the working directory. err may be null.
bool writeManifest(const QString& dir, const QJsonObject& teile, const Context& context,
                   QString* err);

// The arguments that make Formwerk's command-line tool read one exported file:
//   import <absolute path> --einheit mm --achse z
// The unit and the up axis are stated although a 3MF carries both: an STL carries neither,
// and Formwerk's default for an OBJ is Y up. The path is absolute (the tool resolves a
// relative one against ITS working directory, and a path can then never be read as an
// option) and in the platform's spelling. One list element per argument, nothing quoted --
// quoting is the business of whoever starts the process.
QStringList cliArgs(const QString& file);

// exitCode when there is none to report.
const int kNoExitCode = -1;         // not started, or the program crashed
const int kStillRunning = -2;       // still at work when the wait ended (see runCli)

struct RunResult
{
  bool started;       // false: the program could not be run at all; stdErr says why (German)
  int exitCode;       // the program's own code (see reportedExitCode), or one of the two
                      // constants above
  QString stdErr;     // the end of what it wrote to stderr, at most 2000 characters
};

// A program's exit code as RunResult carries it. Windows lets a program end with any 32-bit
// value, and exit(-1) or exit(-2) would arrive here looking exactly like the two constants --
// "crashed", or "still at work", which callers count as success. So a negative code becomes
// 255, what a POSIX system makes of exit(-1); every other code is passed on. Used by runCli;
// public for the test, which cannot produce such a code on every platform.
int reportedExitCode(int processCode);

// Runs `program` with `args` and waits up to timeoutMs for it to end. No shell is involved:
// the program must be an absolute path to an existing file, and it receives the arguments
// exactly as given. A .bat/.cmd wrapper is refused when an argument contains a character
// cmd.exe would interpret, because Windows runs batch files through cmd.exe no matter how
// they are started.
//
// The wait keeps the event loop turning (without user input), so a window stays painted
// while Formwerk imports. When the time is up the program is NOT killed: Formwerk aborts an
// import the moment its client disconnects, so killing the tool would undo what the user is
// watching happen. The process is left to finish on its own and the result says
// kStillRunning -- also when MViewer is closed in the meantime: the tool is not tied to the
// application's lifetime, and its stderr goes to a temporary file rather than a pipe, so
// MViewer ending does not end it either. It may be called on a worker thread: a process
// that outlives the wait is handed to the application's thread, whose event loop tidies it
// up (the temporary file, and on Linux the finished child) once it ends.
//
// `env`, when not empty, is the environment the program runs in; empty means MViewer's own.
RunResult runCli(const QString& program, const QStringList& args, int timeoutMs = 20000,
                 const QProcessEnvironment& env = QProcessEnvironment());

// One German sentence for the status line: what the result of runCli means, with Formwerk's
// exit codes (0 done, 1 refused, 2 call not understood, 3 no running Formwerk, 4 timed out)
// spelled out and the tool's own last line appended where it gave one (its first 200
// characters if it is longer).
QString describe(const RunResult& result);

}

#endif
