#ifndef ICONCACHE_H
#define ICONCACHE_H

#include <functional>

#include <QByteArray>
#include <QCache>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QString>
#include <QVector>

class QImage;
class QTimer;

// The item browser's icons: game file id in, pixmap out.
//
// An icon is a 64 px BLP inside the game data. Reading one is cheap from a local installation
// and a download in online mode, and neither may hold up a list that is being typed into or
// scrolled. So pixmap() never reads anything: it answers from memory or returns a null pixmap
// and remembers the wish. A zero timer then works the wishes off in slices of a few
// milliseconds between the window's own events and announces each finished icon with ready().
//
// Three layers, nearest first: pixmaps in memory, a PNG per icon on disk (in online mode that
// spares the download on every later start), and the loader that fetches the BLP from the
// game. Icons come from the game data only; nothing here opens a network address.
//
// Everything runs on the thread that owns the object. The game's file access has no locking,
// so the loader has to be called from the main thread anyway.
//
// QtGui only, no engine header: the loader is handed in, and tests/icontest hands in its own.
class IconCache : public QObject
{
  Q_OBJECT

public:
  // file id -> the bytes of that BLP; empty if the game has no such file.
  using Loader = std::function<QByteArray(int)>;

  enum {
    kSliceMs = 4,        // work done in one go before the event loop gets its turn again
    kMemoryCap = 2000,   // pixmaps held; the least recently shown goes first
    kMaxPending = 256,   // wishes that may wait, see pixmap()
    kIconEdge = 64       // icons are stored at the game's own size; larger art is shrunk to it
  };

  // cacheDir may be empty: then nothing is read from or written to disk. The folder is created
  // when the first icon is stored.
  IconCache(Loader loader, QString cacheDir, QObject* parent = nullptr);

  // Where the application keeps the PNGs. Relative on purpose, like every path under
  // userSettings: main() pins the working directory to the executable.
  static QString defaultCacheDir();

  // The icon, or a null pixmap if it is not in memory -- in which case it is now wanted and
  // ready(fileId) follows once it can be drawn. Made to be called from paint code: asking again
  // costs a hash lookup, and what was asked for most recently is made first.
  //
  // A file the game does not have, or one that does not decode, stays null and is not asked for
  // again. So does anything overtaken by kMaxPending newer wishes: rows scrolled past long ago
  // are not worth a download, and a row still on screen asks again with its next repaint.
  //
  // A null answer is therefore a wish, not a promise of ready(). A caller that asks once for
  // many icons and then only waits for the signal gets at most kMaxPending of them; it has to
  // ask again for what is still missing, as a repaint does.
  QPixmap pixmap(int fileId);

  // --- public for the tests ----------------------------------------------------------------------
  // Wishes not yet worked off; 0 when the cache is idle.
  int pending() const;
  // The PNG of one icon; empty without a cache folder.
  QString pathFor(int fileId) const;

signals:
  void ready(int fileId);

private slots:
  void work();

private:
  void takeWishes();
  bool produce(int fileId);
  QImage fromDisk(int fileId) const;
  void toDisk(int fileId, const QImage& image);

  Loader loader_;
  QString cacheDir_;
  bool diskFailed_ = false;        // the folder could not be created: stop trying

  QCache<int, QPixmap> memory_;
  QSet<int> failed_;               // no such file, or not a picture: never asked for twice

  QVector<int> wishes_;            // asked for since the last look, in the order asked
  QSet<int> wishSet_;
  QVector<int> queue_;             // what is worked off, front first
  int current_ = 0;                // being loaded right now
  bool working_ = false;

  QTimer* timer_ = nullptr;
};

#endif
