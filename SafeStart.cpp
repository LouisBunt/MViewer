#include "SafeStart.h"

#include <QByteArray>
#include <QDir>
#include <QRegularExpression>
#include <QtGlobal>

namespace safestart {

const int kMaxClipboardCode = 4096;

namespace {

const int kMaxUrlChars = 2048;

// For getenv() in the OpenSSL DLLs, which is the narrow one: the path in the code page of the
// system. A character that code page lacks becomes '?', the file is then "missing" and OpenSSL
// goes on without a configuration -- which is still not C:\ssl. Never empty: on Windows an
// empty value deletes the variable, and OpenSSL would be back at its built-in path.
void putPath(const char* name, const QString& path)
{
  qputenv(name, QDir::toNativeSeparators(path).toLocal8Bit());
}

// Only a full path names the application's folder. An empty one is what
// QCoreApplication::applicationDirPath() returns before the application object exists, and
// QDir resolves both an empty and a relative path against the working directory -- the very
// folder the guard is meant to shut out. Doing nothing then leaves OpenSSL where it was
// rather than pointing it into the caller's folder (a Downloads folder, say).
bool isAppDir(const QString& appDir)
{
  if (!appDir.isEmpty() && QDir::isAbsolutePath(appDir))
    return true;
  qWarning("safestart: no absolute application folder given, nothing pinned");
  return false;
}

}  // namespace

void pinOpenSsl(const QString& appDir)
{
  if (!isAppDir(appDir))
    return;
  const QString dir = QDir(appDir).absolutePath();
  putPath("OPENSSL_CONF", dir + QStringLiteral("/openssl.cnf"));
  putPath("OPENSSL_ENGINES", dir);
}

void pin(const QString& appDir)
{
  if (!isAppDir(appDir))
    return;
  // Cleaned up ("..", separators) before the working directory moves.
  const QString dir = QDir(appDir).absolutePath();
  QDir::setCurrent(dir);

  // Only where the program brings its own OpenSSL. Anywhere else the library is the system's
  // and so is its configuration (providers, crypto policy): pointed at a file that is not
  // there, it would run without it.
#ifdef Q_OS_WIN
  pinOpenSsl(dir);
#endif
}

bool isWowheadUrl(const QUrl& url)
{
  if (!url.isValid() || url.scheme() != QLatin1String("https"))
    return false;
  if (!url.userInfo().isEmpty() || url.port(443) != 443)
    return false;
  // An exact name or a real subdomain. endsWith("wowhead.com") alone would take
  // "notwowhead.com", and contains() -- what the import used to test -- takes anything.
  const QString host = url.host().toLower();
  return host == QLatin1String("wowhead.com") || host.endsWith(QLatin1String(".wowhead.com"));
}

QUrl wowheadUrlFromInput(const QString& pasted)
{
  QString text = pasted.trimmed();
  if (text.isEmpty() || text.length() > kMaxUrlChars)
    return QUrl();
  // A scheme only counts at the very start: "www.wowhead.com/item=1?ref=http://x" has none.
  static const QRegularExpression kScheme(QStringLiteral("^[A-Za-z][A-Za-z0-9+.-]*://"));
  if (text.startsWith(QLatin1String("http://"), Qt::CaseInsensitive))
    text = QStringLiteral("https://") + text.mid(7);
  else if (!kScheme.match(text).hasMatch())
    text = QStringLiteral("https://") + text;
  const QUrl url(text);
  return isWowheadUrl(url) ? url : QUrl();
}

QString acceptClipboardCode(const QString& clipboardText)
{
  // The length first, and of the text as it came: whatever is in the clipboard, megabytes of
  // it are never trimmed, compared or kept.
  if (clipboardText.length() > kMaxClipboardCode)
    return QString();
  const QString code = clipboardText.trimmed();
  return code.startsWith(QLatin1String("MVM1:")) ? code : QString();
}

}  // namespace safestart
