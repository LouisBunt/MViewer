#ifndef SAFESTART_H
#define SAFESTART_H

// The program's guard against what it did not choose itself: the directory it was started
// from, the configuration file the bundled OpenSSL would go looking for, the address a Wowhead
// import is sent to, and the text some other program left in the clipboard.
//
// Each of these was decided in passing, in the middle of main() or of a menu action, and each
// had a hole. Here they are named, in one place, and checked by tests/safestarttest.
//
// QtCore only: no engine header, no widget, no network.

#include <QString>
#include <QUrl>

namespace safestart {

// First thing after QApplication exists, before the first file is opened or written:
//
//   safestart::pin(QCoreApplication::applicationDirPath());
//
// 1. Makes `appDir` the working directory. Every data path of the program is relative
//    (userSettings, wowdb.sqlite, plugins, games/...), the trace file included -- so nothing
//    may be written before this, or it lands in whatever folder the caller happened to be in.
//
// 2. On Windows, points OpenSSL at the application's own folder (pinOpenSsl, below). On other
//    systems the OpenSSL variables are left alone; a build that bundles its own OpenSSL there
//    has to call pinOpenSsl() itself.
//
// `appDir` must be an absolute path. An empty or relative one -- what applicationDirPath()
// gives when called before QApplication exists -- would resolve to the working directory, the
// very folder this shuts out; pin() then changes nothing and warns.
void pin(const QString& appDir);

// The second half of pin(), on its own so it can be tested on any system. pin() calls it on
// Windows only: there the program ships its own OpenSSL, and the built-in paths of that build
// are the problem. On other systems OpenSSL is the system's, and its configuration file is
// where the system keeps providers and crypto policy -- that one must stay in charge.
//
// The bundled libcrypto was built with OPENSSLDIR "C:\ssl": on its first use it reads
// C:\ssl\openssl.cnf, and that file may name an "engine" -- a DLL -- to load. C:\ssl does not
// exist on a normal Windows, and as a rule any account on the machine may create it; the DLL
// would then run inside MViewer for every user, at the first HTTPS request. OPENSSL_CONF
// replaces that path with <appDir>/openssl.cnf (the empty file the setup installs; a missing
// one is simply skipped), OPENSSL_ENGINES does the same for the folder engines are looked up
// in.
//
// Like pin(), it refuses an empty or relative `appDir` and then sets nothing.
//
// Both variables are set whatever they held before: an inherited value is exactly the kind of
// surrounding this is meant to shut out. Qt loads OpenSSL lazily, on the first HTTPS request,
// so being early in main() is early enough.
void pinOpenSsl(const QString& appDir);

// True for an address a Wowhead import may be sent to: https, and a host that IS wowhead.com
// or ends in ".wowhead.com" -- not one that merely contains the name
// (wowhead.com.evil.tld, evil.tld/wowhead.com, wowhead.com@evil.tld). No user name, no port
// other than 443. Check the QUrl that goes into the request, not the text it was made from,
// and check the reply's final address again when redirects are followed.
bool isWowheadUrl(const QUrl& url);

// The address to fetch for what someone pasted into the Wowhead import, or an invalid QUrl
// when it is not Wowhead's. Takes what people really paste: "http://..." from an old bookmark
// (asked for over https -- Wowhead redirects there anyway) and "www.wowhead.com/..." without
// a scheme. Longer than 2,048 characters is no link.
QUrl wowheadUrlFromInput(const QString& pasted);

// The clipboard is how the MVLink addon hands over a look, so the program reads it unasked --
// and it is also where every other program and every web page puts its text. Returns the code
// to apply, trimmed, or an empty string for anything that is not one: the text has to be at
// most kMaxClipboardCode characters and start with "MVM1:" (a full set of nineteen slots is
// under 300 characters; nothing the addon writes comes near the limit).
extern const int kMaxClipboardCode;
QString acceptClipboardCode(const QString& clipboardText);

}  // namespace safestart

#endif  // SAFESTART_H
