// Tests for the start-up guard (SafeStart.h): where the program stands and where OpenSSL
// looks before the first file is touched, which addresses count as Wowhead's, and what the
// program takes from the clipboard without being asked.
//
// All three are checks on things other people control -- the caller's directory and
// environment, a pasted address, another program's clipboard text -- and all three fail
// silently when they are wrong: nothing looks different until someone makes use of it.
//
// QtCore only: no network, no OpenSSL, no display. That the bundled OpenSSL honours the two
// variables is a property of that library and of Windows, and is not tested here. Setting
// them is tested everywhere (pinOpenSsl); that pin() does so is checked on Windows only,
// because only there it does.
//
//   safestarttest
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <cstdio>

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <QTemporaryDir>
#include <QUrl>

#include "SafeStart.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
      failures++;                                                          \
    }                                                                      \
  } while (0)

// A temporary folder is often reached through a link (/tmp on macOS, a short 8.3 name on
// Windows); compared by what the paths resolve to.
QString canonical(const QString& path)
{
  return QFileInfo(path).canonicalFilePath();
}

QString env(const char* name)
{
  return QDir::fromNativeSeparators(QString::fromLocal8Bit(qgetenv(name)));
}

// --- the working directory and OpenSSL's paths ------------------------------------------------
void testPin()
{
  QTemporaryDir caller, install;
  const QString app = install.path() + "/MViewer";
  QDir().mkpath(app);

  // The situation the guard exists for: started from somebody else's folder, with an
  // environment somebody else prepared.
  QDir::setCurrent(caller.path());
  qputenv("OPENSSL_CONF", "C:\\ssl\\openssl.cnf");
  qputenv("OPENSSL_ENGINES", "C:\\ssl\\engines");

  safestart::pin(app);

  CHECK(canonical(QDir::currentPath()) == canonical(app));
#ifdef Q_OS_WIN
  // The program's own OpenSSL is pointed into the program's folder ...
  CHECK(env("OPENSSL_CONF") == QDir(app).absolutePath() + "/openssl.cnf");
  CHECK(env("OPENSSL_ENGINES") == QDir(app).absolutePath());
#else
  // ... and the system's OpenSSL keeps the configuration it was given: redirected to a file
  // that does not exist, it would lose its providers and its crypto policy.
  CHECK(qgetenv("OPENSSL_CONF") == "C:\\ssl\\openssl.cnf");
  CHECK(qgetenv("OPENSSL_ENGINES") == "C:\\ssl\\engines");
#endif

  // What the program writes next -- its trace file is the first -- lands in its own folder
  // and not in the caller's.
  QDir().mkpath("userSettings");
  {
    QFile f("userSettings/trace.txt");
    CHECK(f.open(QIODevice::WriteOnly));
    f.write("x");
  }
  CHECK(QFile::exists(app + "/userSettings/trace.txt"));
  CHECK(!QDir(caller.path() + "/userSettings").exists());

  // An absolute path with ".." in it is cleaned up before the move.
  QDir::setCurrent(caller.path());
  safestart::pin(app + "/../MViewer");
  CHECK(canonical(QDir::currentPath()) == canonical(app));

  // No folder, or one that only means something relative to where the program happens to
  // stand, is no application folder: pin() stays put and touches nothing. An empty string is
  // what applicationDirPath() returns when pin() is called before QApplication exists.
  QDir::setCurrent(caller.path());
  qputenv("OPENSSL_CONF", "C:\\ssl\\openssl.cnf");
  qputenv("OPENSSL_ENGINES", "C:\\ssl\\engines");
  // The caller's folder has an "MViewer" of its own, so a relative path would lead somewhere.
  QDir(caller.path()).mkpath("MViewer");
  const QStringList notAnAppDir = { QString(), "", "MViewer", ".", "./MViewer" };
  for (const QString& bad : notAnAppDir) {
    safestart::pin(bad);
    CHECK(canonical(QDir::currentPath()) == canonical(caller.path()));
    CHECK(qgetenv("OPENSSL_CONF") == "C:\\ssl\\openssl.cnf");
    CHECK(qgetenv("OPENSSL_ENGINES") == "C:\\ssl\\engines");
  }

  // Leave the temporary folders before they are removed.
  QDir::setCurrent(QDir::rootPath());
}

// What pin() does to OpenSSL on Windows, checked on every system: the call is the same,
// only who makes it differs.
void testPinOpenSsl()
{
  QTemporaryDir caller, install;
  const QString app = install.path() + "/MViewer";
  QDir().mkpath(app);

  QDir::setCurrent(caller.path());
  qputenv("OPENSSL_CONF", "C:\\ssl\\openssl.cnf");
  qputenv("OPENSSL_ENGINES", "C:\\ssl\\engines");

  safestart::pinOpenSsl(app);

  // OpenSSL is pointed into the application's folder, by absolute path: a relative one would
  // follow the working directory around, and an inherited one is not kept.
  CHECK(env("OPENSSL_CONF") == QDir(app).absolutePath() + "/openssl.cnf");
  CHECK(env("OPENSSL_ENGINES") == QDir(app).absolutePath());
  CHECK(QDir::isAbsolutePath(env("OPENSSL_CONF")));
  CHECK(QDir::isAbsolutePath(env("OPENSSL_ENGINES")));
  CHECK(!qgetenv("OPENSSL_CONF").contains("ssl\\openssl.cnf"));
  // In the form the C library hands to OpenSSL: native separators.
  CHECK(qgetenv("OPENSSL_CONF")
          == QDir::toNativeSeparators(QDir(app).absolutePath() + "/openssl.cnf").toLocal8Bit());
  // Only the environment: where the program stands is pin()'s business.
  CHECK(canonical(QDir::currentPath()) == canonical(caller.path()));

  // An empty or relative folder would resolve against where the program stands -- the
  // caller's folder, which is exactly where OpenSSL must not look. Nothing is set then, and a
  // value set before stays (on Windows: the one pin() would otherwise have replaced).
  QDir::setCurrent(install.path());
  qputenv("OPENSSL_CONF", "C:\\ssl\\openssl.cnf");
  qputenv("OPENSSL_ENGINES", "C:\\ssl\\engines");
  const QStringList notAnAppDir = { QString(), "", "MViewer", ".", "./MViewer" };
  for (const QString& bad : notAnAppDir) {
    safestart::pinOpenSsl(bad);
    CHECK(qgetenv("OPENSSL_CONF") == "C:\\ssl\\openssl.cnf");
    CHECK(qgetenv("OPENSSL_ENGINES") == "C:\\ssl\\engines");
  }
  qunsetenv("OPENSSL_CONF");
  qunsetenv("OPENSSL_ENGINES");
  safestart::pinOpenSsl(QString());
  CHECK(qgetenv("OPENSSL_CONF").isEmpty());
  CHECK(qgetenv("OPENSSL_ENGINES").isEmpty());

  // An absolute path with ".." in it is cleaned up.
  safestart::pinOpenSsl(app + "/../MViewer");
  CHECK(canonical(QFileInfo(env("OPENSSL_CONF")).path()) == canonical(app));
  CHECK(QFileInfo(env("OPENSSL_CONF")).fileName() == "openssl.cnf");
  CHECK(canonical(env("OPENSSL_ENGINES")) == canonical(app));
  CHECK(!env("OPENSSL_CONF").contains(".."));

  // The file does not have to exist for the variable to be set: a missing configuration is
  // skipped by OpenSSL, an unset variable sends it to its built-in path.
  CHECK(!QFile::exists(app + "/openssl.cnf"));
  CHECK(!qgetenv("OPENSSL_CONF").isEmpty());

  // Leave the temporary folders before they are removed.
  QDir::setCurrent(QDir::rootPath());
}

// --- Wowhead addresses ------------------------------------------------------------------------
void testWowheadUrl()
{
  using safestart::isWowheadUrl;

  // Wowhead's own: the site, its language and classic subdomains, any path.
  CHECK(isWowheadUrl(QUrl("https://www.wowhead.com/item=19019")));
  CHECK(isWowheadUrl(QUrl("https://wowhead.com/item=19019")));
  CHECK(isWowheadUrl(QUrl("https://de.wowhead.com/transmog-set=123")));
  CHECK(isWowheadUrl(QUrl("https://www.wowhead.com/de/outfit=456/name")));
  CHECK(isWowheadUrl(QUrl("https://www.wowhead.com/classic/dressing-room#fz80o")));
  CHECK(isWowheadUrl(QUrl("https://WWW.WOWHEAD.COM/item=1")));
  CHECK(isWowheadUrl(QUrl("HTTPS://www.wowhead.com/item=1")));
  CHECK(isWowheadUrl(QUrl("https://www.wowhead.com:443/item=1")));
  CHECK(isWowheadUrl(QUrl("https://nether.wowhead.com/tooltip/item/19019")));

  // The name somewhere in the address is not the host. Each of these passed the old test,
  // which was "the text contains wowhead" (or no test at all).
  CHECK(!isWowheadUrl(QUrl("https://wowhead.com.evil.tld/item=1")));
  CHECK(!isWowheadUrl(QUrl("https://www.wowhead.com.evil.tld/")));
  CHECK(!isWowheadUrl(QUrl("https://evil.tld/wowhead.com/item=1")));
  CHECK(!isWowheadUrl(QUrl("https://evil.tld/?next=https://www.wowhead.com/")));
  CHECK(!isWowheadUrl(QUrl("https://evil.tld/#www.wowhead.com")));
  CHECK(!isWowheadUrl(QUrl("https://www.wowhead.com@evil.tld/item=1")));
  CHECK(!isWowheadUrl(QUrl("https://www.wowhead.com:443@evil.tld/")));
  CHECK(!isWowheadUrl(QUrl("https://notwowhead.com/item=1")));
  CHECK(!isWowheadUrl(QUrl("https://wowhead.com.")));
  CHECK(!isWowheadUrl(QUrl("https://wowhead.community/")));
  CHECK(!isWowheadUrl(QUrl("https://wowhead.com%2eevil.tld/")));
  CHECK(!isWowheadUrl(QUrl("https://www.wowhead.com%40evil.tld/")));
  CHECK(!isWowheadUrl(QUrl("https://www.wowhead.com\\@evil.tld/")));
  CHECK(!isWowheadUrl(QUrl("https://evil.tld\\www.wowhead.com/")));
  // A look-alike: the first 'o' is Cyrillic.
  CHECK(!isWowheadUrl(QUrl(QString::fromUtf8("https://www.w\xd0\xbewhead.com/item=1"))));

  // Only https, only the standard port, nobody's credentials.
  CHECK(!isWowheadUrl(QUrl("http://www.wowhead.com/item=1")));
  CHECK(!isWowheadUrl(QUrl("ftp://www.wowhead.com/item=1")));
  CHECK(!isWowheadUrl(QUrl("file:///C:/www.wowhead.com/item=1")));
  CHECK(!isWowheadUrl(QUrl("file://www.wowhead.com/share/x")));
  CHECK(!isWowheadUrl(QUrl("https://www.wowhead.com:8443/item=1")));
  CHECK(!isWowheadUrl(QUrl("https://user:secret@www.wowhead.com/item=1")));
  CHECK(!isWowheadUrl(QUrl("www.wowhead.com/item=1")));          // no scheme: a relative path
  CHECK(!isWowheadUrl(QUrl("//www.wowhead.com/item=1")));
  CHECK(!isWowheadUrl(QUrl("javascript:alert('https://www.wowhead.com/')")));
  CHECK(!isWowheadUrl(QUrl("https://")));
  CHECK(!isWowheadUrl(QUrl()));

  // What people paste, turned into the address to ask for.
  using safestart::wowheadUrlFromInput;
  CHECK(wowheadUrlFromInput("https://www.wowhead.com/de/transmog-set=123")
          == QUrl("https://www.wowhead.com/de/transmog-set=123"));
  CHECK(wowheadUrlFromInput("  http://www.wowhead.com/outfit=1\n")
          == QUrl("https://www.wowhead.com/outfit=1"));
  CHECK(wowheadUrlFromInput("HTTP://WWW.WOWHEAD.COM/outfit=1").scheme() == "https");
  CHECK(wowheadUrlFromInput("www.wowhead.com/item=19019")
          == QUrl("https://www.wowhead.com/item=19019"));
  CHECK(wowheadUrlFromInput("wowhead.com/item=19019").host() == "wowhead.com");
  // "://" later in the text is no scheme: the paste still gets https:// in front.
  CHECK(wowheadUrlFromInput("www.wowhead.com/item=1?ref=http://x")
          == QUrl("https://www.wowhead.com/item=1?ref=http://x"));
  CHECK(wowheadUrlFromInput("www.wowhead.com/dressing-room#a://b").fragment() == "a://b");
  CHECK(wowheadUrlFromInput("www.wowhead.com:443/item=1").host() == "www.wowhead.com");
  // ... and a scheme at the start is still one, and still has to be https.
  CHECK(!wowheadUrlFromInput("ftp://www.wowhead.com/item=1?ref=https://x").isValid());
  CHECK(!wowheadUrlFromInput("evil.tld/?u=https://www.wowhead.com/").isValid());
  // The fragment stays: a dressing-room address is nothing without it.
  CHECK(wowheadUrlFromInput("https://www.wowhead.com/dressing-room#fz80o").fragment() == "fz80o");
  CHECK(!wowheadUrlFromInput("http://wowhead.com.evil.tld/outfit=1").isValid());
  CHECK(!wowheadUrlFromInput("evil.tld/www.wowhead.com").isValid());
  CHECK(!wowheadUrlFromInput("ftp://www.wowhead.com/outfit=1").isValid());
  CHECK(!wowheadUrlFromInput("19019, 19364 0 16965").isValid());   // an id list is not a link
  CHECK(!wowheadUrlFromInput("19019").isValid());
  CHECK(!wowheadUrlFromInput(QString()).isValid());
  CHECK(!wowheadUrlFromInput("   ").isValid());
  CHECK(!wowheadUrlFromInput("https://www.wowhead.com/" + QString(3000, QChar('a'))).isValid());
  // Whatever it returns as valid is an address the first test accepts.
  CHECK(safestart::isWowheadUrl(wowheadUrlFromInput("http://de.wowhead.com/item=1")));
}

// --- the clipboard ----------------------------------------------------------------------------
void testClipboard()
{
  using safestart::acceptClipboardCode;
  const QString code = "MVM1:R=6:S=1:0=207200.4:1=202459.1:9=186410.3";

  CHECK(acceptClipboardCode(code) == code);
  // As it comes out of a copy: with a line end, or with spaces around it.
  CHECK(acceptClipboardCode(code + "\r\n") == code);
  CHECK(acceptClipboardCode("  " + code + " ") == code);

  // Everything else the clipboard holds all day is left alone.
  CHECK(acceptClipboardCode(QString()).isEmpty());
  CHECK(acceptClipboardCode("https://www.wowhead.com/item=19019").isEmpty());
  CHECK(acceptClipboardCode("Der Code ist " + code).isEmpty());
  CHECK(acceptClipboardCode("MVM2:R=6").isEmpty());
  CHECK(acceptClipboardCode("MVM1").isEmpty());
  CHECK(acceptClipboardCode("mvm1:R=6:0=1").isEmpty());   // the addon writes capitals

  // The limit, exactly: 4,096 characters are read, 4,097 are not -- however valid the start.
  CHECK(safestart::kMaxClipboardCode == 4096);
  const QString head = "MVM1:R=6:";
  const QString full = head + QString(4096 - head.length(), QChar('1'));
  CHECK(full.length() == 4096);
  CHECK(acceptClipboardCode(full) == full);
  CHECK(acceptClipboardCode(full + "1").isEmpty());
  CHECK(acceptClipboardCode(code + QString(5000, QChar(' '))).isEmpty());

  // A clipboard full of something large costs nothing.
  const QString huge = head + QString(32 * 1024 * 1024, QChar('1'));
  QElapsedTimer t;
  t.start();
  CHECK(acceptClipboardCode(huge).isEmpty());
  CHECK(t.elapsed() < 20);
}

}  // namespace

int main(int argc, char** argv)
{
  QCoreApplication app(argc, argv);

  testWowheadUrl();
  testClipboard();
  testPin();          // last: these two move the working directory
  testPinOpenSsl();

  if (failures == 0)
    std::printf("safestarttest: all checks passed\n");
  else
    std::printf("safestarttest: %d check(s) FAILED\n", failures);
  return failures;
}
