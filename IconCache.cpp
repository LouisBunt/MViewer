#include "IconCache.h"

#include <utility>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QSize>
#include <QTimer>

#include "BlpImage.h"

namespace {

// A 64 px PNG is a few kilobytes. Whatever is larger than this in the cache folder was not
// written by this class and is not handed to the PNG reader.
const qint64 kMaxCacheFileBytes = 256 * 1024;

}

IconCache::IconCache(Loader loader, QString cacheDir, QObject* parent)
  : QObject(parent), loader_(std::move(loader)), cacheDir_(std::move(cacheDir)), memory_(kMemoryCap)
{
  // Interval 0: fires whenever the event loop has nothing more urgent, so input and painting
  // always come first.
  timer_ = new QTimer(this);
  timer_->setInterval(0);
  connect(timer_, &QTimer::timeout, this, &IconCache::work);
}

QString IconCache::defaultCacheDir()
{
  return QStringLiteral("userSettings/icon-cache");
}

QString IconCache::pathFor(int fileId) const
{
  if (cacheDir_.isEmpty())
    return QString();
  return QDir(cacheDir_).filePath(QString::number(fileId) + QStringLiteral(".png"));
}

int IconCache::pending() const
{
  // A wish repeated while it waits is in both lists; for "is there anything left" that does
  // not matter.
  return wishes_.size() + queue_.size() + (current_ != 0 ? 1 : 0);
}

QPixmap IconCache::pixmap(int fileId)
{
  if (fileId <= 0)
    return QPixmap();
  if (QPixmap* hit = memory_.object(fileId))
    return *hit;
  if (failed_.contains(fileId) || fileId == current_)
    return QPixmap();

  if (!wishSet_.contains(fileId)) {
    wishSet_.insert(fileId);
    wishes_.append(fileId);
  }
  if (!timer_->isActive())
    timer_->start();
  return QPixmap();
}

// What was asked for since the last look goes to the front, in the order it was asked: one
// repaint asks top row first, and the newest repaint is the one the user is looking at. What
// that pushes past the limit falls off the far end.
void IconCache::takeWishes()
{
  if (wishes_.isEmpty())
    return;
  QVector<int> next = wishes_;
  next.reserve(wishes_.size() + queue_.size());
  for (int id : qAsConst(queue_)) {
    if (!wishSet_.contains(id))
      next.append(id);
  }
  if (next.size() > kMaxPending)
    next.resize(kMaxPending);
  queue_ = next;
  wishes_.clear();
  wishSet_.clear();
}

void IconCache::work()
{
  // A loader that waits for a download may run an event loop of its own. Qt's dispatchers do
  // not fire a timer from inside its own handler, but that is their habit, not a promise --
  // and the outer call is still in the middle of an icon.
  if (working_)
    return;
  working_ = true;

  QElapsedTimer clock;
  clock.start();
  do {
    takeWishes();
    if (queue_.isEmpty())
      break;
    current_ = queue_.takeFirst();
    const int id = current_;
    const bool made = produce(id);
    current_ = 0;
    if (made)
      emit ready(id);
  } while (clock.elapsed() < kSliceMs);

  working_ = false;
  if (queue_.isEmpty() && wishes_.isEmpty())
    timer_->stop();
}

bool IconCache::produce(int fileId)
{
  QImage image = fromDisk(fileId);
  if (image.isNull()) {
    const QByteArray bytes = loader_ ? loader_(fileId) : QByteArray();
    if (!bytes.isEmpty())
      image = blp::decode(bytes);
    if (image.isNull()) {
      // Remembered, or every repaint of the row would fetch the file again.
      failed_.insert(fileId);
      return false;
    }
    if (image.width() > kIconEdge || image.height() > kIconEdge)
      image = image.scaled(kIconEdge, kIconEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    toDisk(fileId, image);
  }
  memory_.insert(fileId, new QPixmap(QPixmap::fromImage(image)));
  return true;
}

QImage IconCache::fromDisk(int fileId) const
{
  const QString path = pathFor(fileId);
  if (path.isEmpty())
    return QImage();
  const QFileInfo info(path);
  if (!info.isFile() || info.size() <= 0 || info.size() > kMaxCacheFileBytes)
    return QImage();
  // The format is named so that the content cannot pick another reader.
  QImageReader reader(path, "PNG");
  // The header before the pixels: the limit above bounds the file, not the picture, and a few
  // kilobytes of PNG can unpack to hundreds of megabytes. Larger than an icon is not one of
  // ours: fetch the icon and write the file anew.
  if (!reader.canRead())
    return QImage();
  const QSize size = reader.size();
  if (size.isEmpty() || size.width() > kIconEdge || size.height() > kIconEdge)
    return QImage();
  return reader.read();
}

void IconCache::toDisk(int fileId, const QImage& image)
{
  const QString path = pathFor(fileId);
  if (path.isEmpty() || diskFailed_)
    return;
  if (!QDir().mkpath(cacheDir_)) {
    diskFailed_ = true;
    return;
  }
  // Written beside and renamed, so that a start closed mid-write leaves no half PNG under the
  // real name. Deliberately not QSaveFile: that flushes every file to the disk before the
  // rename, which here would buy durability for something the game data can give again at any
  // time, at the price of a disk flush per icon on the thread that draws the window. A file
  // that does come out empty or broken is caught when it is read. A failure costs only the
  // next start's decode, so it is not reported.
  const QString part = path + QStringLiteral(".part");
  QFile file(part);
  if (!file.open(QIODevice::WriteOnly))
    return;
  const bool written = image.save(&file, "PNG") && file.error() == QFile::NoError;
  file.close();
  if (!written) {
    QFile::remove(part);
    return;
  }
  QFile::remove(path);                      // on Windows a rename does not replace
  if (!QFile::rename(part, path))
    QFile::remove(part);
}
