// Differential test for the Wowhead dressing-room decoder.
//
// The corpus was not written by hand: every case was encoded by Wowhead's OWN hash
// engine in the live page (WH.calc.encode) and the expected values are what Wowhead's
// own decoder (getCharacterForHash) returned for it. Passing therefore means
// "byte-identical to Wowhead", not "matches our reading of the format".
//
//   whtest <path/to/corpus.json>
//
// Exit code = number of failing cases, so a plain shell/CI check works.
//
// After the corpus come the cases Wowhead would never produce: the link is pasted text,
// and what is pasted is not always a link. Those are built here, with an encoder of
// the test's own, and say what the decoder must refuse and how quickly.
#include <climits>
#include <cstdio>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "WowheadDressingRoom.h"

namespace {

QString itemsAsText(const std::vector<WowheadCharacter::Item>& items)
{
  QString out;
  for (const auto& it : items)
    out += QString("[%1,%2,%3]").arg(it.wowheadSlot).arg(it.itemId).arg(it.bonusId);
  return out;
}

QString expectedItemsAsText(const QJsonArray& items)
{
  QString out;
  for (const auto& v : items) {
    const QJsonArray it = v.toArray();
    out += QString("[%1,%2,%3]")
             .arg(it.at(0).toInt()).arg(it.at(1).toInt()).arg(it.at(2).toInt());
  }
  return out;
}

QString choicesAsText(const std::vector<unsigned int>& choices)
{
  QString out;
  for (unsigned int c : choices)
    out += QString("%1,").arg(c);
  return out;
}

QString expectedChoicesAsText(const QJsonArray& choices)
{
  QString out;
  for (const auto& v : choices)
    out += QString("%1,").arg(v.toInt());
  return out;
}

// --- hostile and oversized links -------------------------------------------------------

int boundsFailures = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
      boundsFailures++;                                                    \
    }                                                                      \
  } while (0)

const QString kAddress = QStringLiteral("https://www.wowhead.com/dressing-room#");

// Wowhead's alphabet; the first 58 characters are the digits.
const char* const kAlphabet =
  "0zMcmVokRsaqbdrfwihuGINALpTjnyxtgevElBCDFHJKOPQSUWXYZ123456789";

QString enc(qulonglong value)
{
  QString out;
  do {
    out.prepend(QLatin1Char(kAlphabet[value % 58]));
    value /= 58;
  } while (value != 0);
  return out;
}

// The 136 fields of a v15 hash, every one of them zero. Written without the run-length
// escapes, which are optional: the decoder reads both forms.
QStringList blankFields()
{
  QStringList fields;
  for (int i = 0; i < 136; ++i)
    fields << QStringLiteral("0");
  fields[0] = enc(1);                              // race: human
  fields[1] = QStringLiteral("0z0") + enc(70);     // male, warrior, no spec, level 70
  return fields;
}

const int kHeadItemField = 103;                    // slot 1: item, then bonus

QString linkFor(const QStringList& fields)
{
  return kAddress + QLatin1Char(kAlphabet[15]) + fields.join(QLatin1Char('8'));
}

// The fastest of three runs: the bound is about the algorithm, not about a machine
// that is busy with something else for a moment.
qint64 decodeMs(const QString& link, bool* ok, QString* error = nullptr)
{
  qint64 best = -1;
  for (int run = 0; run < 3; ++run) {
    WowheadCharacter c;
    QString err;
    QElapsedTimer t;
    t.start();
    *ok = wowhead_parse_dressing_room(link, &c, &err);
    const qint64 ms = t.elapsed();
    if (best < 0 || ms < best)
      best = ms;
    if (error)
      *error = err;
  }
  return best;
}

int itemInSlot(const WowheadCharacter& c, int wowheadSlot)
{
  for (const auto& it : c.equipment)
    if (it.wowheadSlot == wowheadSlot)
      return it.itemId;
  return 0;
}

void testBounds()
{
  bool ok = false;
  QString err;
  WowheadCharacter c;

  // The encoder above and the decoder agree on an ordinary character -- otherwise
  // nothing below would mean anything.
  QStringList f = blankFields();
  f[4] = enc(8251);                                // first customization pair: the choice
  f[kHeadItemField] = enc(19019);
  f[kHeadItemField + 1] = enc(6606);
  CHECK(wowhead_parse_dressing_room(linkFor(f), &c, &err));
  CHECK(c.version == 15 && c.race == 1 && c.gender == 0 && c.classId == 1);
  CHECK(c.level == 70);
  CHECK(c.customizationChoices == std::vector<unsigned int>{8251u});
  CHECK(c.equipment.size() == 1 && itemInSlot(c, 1) == 19019);
  CHECK(c.equipment.size() == 1 && c.equipment[0].bonusId == 6606);

  // 2,042 characters: 2,000 '9' escapes stand for 115,943 zeros in one field. The old
  // decoder raised 58 to every power by repeated multiplication, a quadratic walk over
  // that field: 3.6 seconds with the window frozen. It is refused now, and at once.
  const QString zeros = kAddress + "f" + QString(2000, QChar('9')) + "z8z";
  CHECK(zeros.length() == 2042);
  qint64 ms = decodeMs(zeros, &ok, &err);
  CHECK(!ok);
  CHECK(!err.isEmpty());
  CHECK(ms < 50);
  // The same with the other escape: 2,000 '7' would be 115,943 empty fields.
  ms = decodeMs(kAddress + "f" + QString(2000, QChar('7')) + "z", &ok);
  CHECK(!ok);
  CHECK(ms < 50);

  // Anything longer than 2,048 characters is not looked at, whatever it holds.
  ms = decodeMs(kAddress + "f" + QString(32000, QChar('9')) + "z8z", &ok, &err);
  CHECK(!ok);
  CHECK(!err.isEmpty());
  CHECK(ms < 10);
  ms = decodeMs(QString(4 * 1024 * 1024, QChar('9')), &ok);
  CHECK(!ok);
  CHECK(ms < 50);
  // The limit is exact, and a link that reaches it is still read: a valid character
  // behind an address padded to 2,048 characters decodes, one character more does not.
  const QString valid = linkFor(blankFields());
  const QString hash = valid.mid(valid.indexOf('#') + 1);
  const QString front = QStringLiteral("https://www.wowhead.com/");
  const QString back = QStringLiteral("/dressing-room#") + hash;
  QString atLimit =
    front + QString(2048 - front.length() - back.length(), QChar('x')) + back;
  CHECK(atLimit.length() == 2048);
  CHECK(wowhead_parse_dressing_room(atLimit, &c, &err) && c.race == 1);
  atLimit.insert(front.length(), QChar('x'));
  CHECK(!wowhead_parse_dressing_room(atLimit, &c, &err));
  // Whitespace around a pasted link does not count.
  CHECK(wowhead_parse_dressing_room(QString(5000, QChar(' ')) + valid + "\n", &c, &err));

  // A long run that IS within bounds still decodes: 50 '9' and '0' are 49 * 58 = 2,842
  // zeros in front of the race, and leading zeros do not change a number.
  f = blankFields();
  f[0] = QString(50, QChar('9')) + "0" + enc(1);
  ms = decodeMs(linkFor(f), &ok, &err);
  CHECK(ok);
  CHECK(ms < 50);
  CHECK(wowhead_parse_dressing_room(linkFor(f), &c, &err) && c.race == 1);
  CHECK(c.level == 70);
  // ... and one that expands past 4,096 characters does not, rather than being cut
  // short into a different character.
  f[0] = QString(80, QChar('9')) + "0" + enc(1);   // 79 * 58 = 4,582 zeros
  CHECK(!wowhead_parse_dressing_room(linkFor(f), &c, &err));
  // The same with the run at the very end, where no character follows it. The check on
  // the characters in between never sees such a run; only the one on the run itself does.
  // Both escapes: zeros in the last field, and empty fields after it.
  f = blankFields();
  f[135] = QString(80, QChar('9')) + "0";
  CHECK(linkFor(f).endsWith(QString(10, QChar('9')) + "0"));
  err.clear();
  CHECK(!wowhead_parse_dressing_room(linkFor(f), &c, &err));
  CHECK(!err.isEmpty());
  f[135] = QString(80, QChar('7')) + "0";
  err.clear();
  CHECK(!wowhead_parse_dressing_room(linkFor(f), &c, &err));
  CHECK(!err.isEmpty());
  // A run at the end that fits is read like any other.
  f[135] = QString(3, QChar('9')) + "0";           // 2 * 58 = 116 zeros
  CHECK(wowhead_parse_dressing_room(linkFor(f), &c, &err) && c.race == 1);

  // Numbers. The largest int is read exactly ...
  f = blankFields();
  f[kHeadItemField] = enc((qulonglong)INT_MAX);
  CHECK(wowhead_parse_dressing_room(linkFor(f), &c, &err));
  CHECK(itemInSlot(c, 1) == INT_MAX);
  // ... one more is no item at all (it used to be whatever the overflow left behind:
  // 2^32 + 19019 was item 19019) ...
  f[kHeadItemField] = enc((qulonglong)INT_MAX + 1u);
  CHECK(wowhead_parse_dressing_room(linkFor(f), &c, &err));
  CHECK(c.equipment.empty());
  f[kHeadItemField] = enc(4294967296ull + 19019u);
  CHECK(wowhead_parse_dressing_room(linkFor(f), &c, &err));
  CHECK(c.equipment.empty());
  f[kHeadItemField] = QString(40, QChar('z'));     // 40 digits: beyond 64 bits as well
  CHECK(wowhead_parse_dressing_room(linkFor(f), &c, &err));
  CHECK(c.equipment.empty());
  // ... and a race that overflows is no race: the link is refused, not imported as
  // race 7.
  f = blankFields();
  f[0] = enc(4294967296ull + 7u);
  CHECK(!wowhead_parse_dressing_room(linkFor(f), &c, &err));

  // No hash, an empty one, and text that is no link: an error each, never a crash.
  CHECK(!wowhead_parse_dressing_room(kAddress, &c, &err));
  CHECK(!wowhead_parse_dressing_room(QStringLiteral("dressing-room#f"), &c, &err));
  CHECK(!wowhead_parse_dressing_room(QStringLiteral("dressing-room#f7"), &c, &err));
  CHECK(!wowhead_parse_dressing_room(QStringLiteral("dressing-room#f9999"), &c, &err));
  CHECK(!wowhead_parse_dressing_room(QStringLiteral("dressing-room#!!!!"), &c, &err));
  CHECK(!wowhead_parse_dressing_room(QString(), &c, &err));
}

}  // namespace

int main(int argc, char** argv)
{
  QCoreApplication app(argc, argv);

  if (argc < 2) {
    std::fprintf(stderr, "usage: whtest <corpus.json>\n");
    return 1;
  }

  QFile file(QString::fromLocal8Bit(argv[1]));
  if (!file.open(QIODevice::ReadOnly)) {
    std::fprintf(stderr, "cannot open %s\n", argv[1]);
    return 1;
  }

  const QJsonArray corpus = QJsonDocument::fromJson(file.readAll()).array();
  if (corpus.isEmpty()) {
    std::fprintf(stderr, "corpus is empty or not a JSON array\n");
    return 1;
  }

  int failures = 0;
  int index = 0;
  for (const auto& value : corpus) {
    const QJsonObject c = value.toObject();
    const QString url =
      "https://www.wowhead.com/dressing-room#" + c.value("h").toString();

    WowheadCharacter got;
    QString error;
    if (!wowhead_parse_dressing_room(url, &got, &error)) {
      std::printf("FAIL case %d: decode error: %s\n", index, qPrintable(error));
      ++failures;
      ++index;
      continue;
    }

    struct { const char* name; int want; int have; } scalars[] = {
      { "race",   c.value("race").toInt(),   got.race },
      { "gender", c.value("gender").toInt(), got.gender },
      { "cls",    c.value("cls").toInt(),    got.classId },
      { "lvl",    c.value("lvl").toInt(),    got.level },
    };

    bool ok = true;
    for (const auto& s : scalars) {
      if (s.want != s.have) {
        std::printf("FAIL case %d: %s want %d got %d\n", index, s.name, s.want, s.have);
        ok = false;
      }
    }

    const QString wantItems = expectedItemsAsText(c.value("items").toArray());
    const QString haveItems = itemsAsText(got.equipment);
    if (wantItems != haveItems) {
      std::printf("FAIL case %d: items\n  want %s\n  got  %s\n",
                  index, qPrintable(wantItems), qPrintable(haveItems));
      ok = false;
    }

    const QString wantChoices = expectedChoicesAsText(c.value("choices").toArray());
    const QString haveChoices = choicesAsText(got.customizationChoices);
    if (wantChoices != haveChoices) {
      std::printf("FAIL case %d: choices\n  want %s\n  got  %s\n",
                  index, qPrintable(wantChoices), qPrintable(haveChoices));
      ok = false;
    }

    // Optional expectations, present only on cases that carry them (added with the
    // slot-14 fix). Absent keys compare against the struct defaults, so old cases
    // implicitly assert "no separate shoulders" -- which is correct for them.
    if (c.value("separateShoulders").toInt(0) != (got.separateShoulders ? 1 : 0)) {
      std::printf("FAIL case %d: separateShoulders want %d got %d\n",
                  index, c.value("separateShoulders").toInt(0),
                  got.separateShoulders ? 1 : 0);
      ok = false;
    }
    if (c.value("shoulder2Item").toInt(0) != got.shoulder2ItemId ||
        c.value("shoulder2Bonus").toInt(0) != got.shoulder2Bonus) {
      std::printf("FAIL case %d: shoulder2 want %d/%d got %d/%d\n",
                  index, c.value("shoulder2Item").toInt(0),
                  c.value("shoulder2Bonus").toInt(0),
                  got.shoulder2ItemId, got.shoulder2Bonus);
      ok = false;
    }

    if (!ok)
      ++failures;
    ++index;
  }

  std::printf("%d/%d cases pass\n", index - failures, index);

  testBounds();
  if (boundsFailures > 0)
    std::printf("%d bounds check(s) FAILED\n", boundsFailures);
  else
    std::printf("bounds checks pass\n");
  return failures + boundsFailures;
}
