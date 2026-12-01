#include "Catalog.h"

#include <algorithm>

#include <QChar>
#include <QHash>
#include <QPair>
#include <QRegularExpression>
#include <QSet>

namespace catalog {
namespace {

// A search line longer than this is a paste accident, not a name; links are recognised
// before the cap, because a Wowhead address is routinely longer.
const int kMaxInput = 80;
// Each word costs one LIKE per row and column. Eight is more than any set name has.
const int kMaxWords = 8;
const int kMaxLimit = 2000;
// How many candidate rows are checked in C++ when SQL alone cannot decide (see Word::ascii).
// SQL narrows them as far as it can (see narrowing()); what is left can still be every name
// with an "ü" in it, and this keeps that from loading the table.
const int kVerifyCap = 20000;

// Item.InventoryType values that carry an appearance, in the order a character is dressed:
// head to foot, then weapons. Rings, trinkets and bags have nothing to show and are not listed.
// 20 is a robe, which fills the chest slot (5).
const int kLookTypes[] = {1, 3, 16, 5, 20, 4, 19, 9, 10, 6, 7, 8, 21, 13, 17, 22, 14, 23, 15, 25, 26};
const int kLookTypeCount = (int)(sizeof(kLookTypes) / sizeof(kLookTypes[0]));

// ChrClasses.ID -> the names a class goes by in the two languages this program meets most.
// The database's own names (ChrClasses.Name_Lang, whatever the client's language) are added
// at run time; these make "krieger" work on an English client and "warrior" on a German one.
const struct { int id; const char* names; } kClassNames[] = {
  {  1, "Krieger Warrior" },
  {  2, "Paladin" },
  {  3, "Jäger Hunter" },
  {  4, "Schurke Rogue" },
  {  5, "Priester Priest" },
  {  6, "Todesritter Death Knight" },
  {  7, "Schamane Shaman" },
  {  8, "Magier Mage" },
  {  9, "Hexenmeister Warlock" },
  { 10, "Mönch Monk" },
  { 11, "Druide Druid" },
  { 12, "Dämonenjäger Demon Hunter" },
  { 13, "Rufer Evoker" }
};

QString cell(const QStringList& row, int i)
{
  return i < row.size() ? row.at(i) : QString();
}

int num(const QStringList& row, int i)
{
  return cell(row, i).toInt();
}

QString tagged(const char* name, const QString& sql)
{
  return QStringLiteral("/* catalog:%1 */ ").arg(QLatin1String(name)) + sql;
}

QString idList(const QVector<int>& ids)
{
  QStringList out;
  out.reserve(ids.size());
  for (int id : ids)
    out << QString::number(id);
  return out.join(QLatin1Char(','));
}

// The slot a piece occupies. A robe and a chest piece are the same slot; everything else is
// its own.
int slotOf(int invType)
{
  return invType == 20 ? 5 : invType;
}

int dressRank(int invType)
{
  for (int i = 0; i < kLookTypeCount; ++i)
    if (kLookTypes[i] == invType)
      return i;
  return kLookTypeCount;
}

// --- text ---------------------------------------------------------------------------------------

// Apostrophes are dropped on both sides of every comparison. Stripping them from the needle
// alone is the old bug; keeping them makes "dalrend" miss "Dal'Rend" and a typographic quote
// from a web page miss the plain one in the data.
//
// ' and the typographic pair, plus the two accents that sit next to the apostrophe on a German
// keyboard and get typed in its place. One table for both sides: while SQL stripped fewer of
// them than the needle did, "lore`nial" could not find the one name spelt with a backtick.
const ushort kApostrophes[] = {0x27, 0x2019, 0x2018, 0x60, 0xB4};

bool isApostrophe(QChar c)
{
  for (ushort a : kApostrophes)
    if (c.unicode() == a)
      return true;
  return false;
}

QString stripApostrophes(const QString& s)
{
  QString out;
  out.reserve(s.size());
  for (const QChar c : s)
    if (!isApostrophe(c))
      out.append(c);
  return out;
}

// The form two strings are compared in: Unicode case folding, which SQLite's LIKE does not do
// beyond ASCII.
QString fold(const QString& s)
{
  return stripApostrophes(s).toCaseFolded();
}

// The same stripping on the SQL side, around a column.
//
// replace() copies the name each time, and five of them around every name on every row made a
// search as one types half again as slow. Nearly every name needs one at most: of the five
// only the plain apostrophe and the backtick are ASCII, so a name that is as long in bytes as
// in characters, and has no backtick, can hold none but the plain one. The others go the
// long way.
QString hay(const QString& column)
{
  QString all = column;
  for (ushort a : kApostrophes)
    all = QStringLiteral("replace(") + all + QLatin1Char(',') + literal(QString(QChar(a)))
          + QStringLiteral(",'')");
  return QStringLiteral("CASE WHEN length(") + column + QStringLiteral(") = length(CAST(")
         + column + QStringLiteral(" AS BLOB)) AND ") + column
         + QStringLiteral(" NOT LIKE '%`%' THEN replace(") + column
         + QStringLiteral(",'''','') ELSE ") + all + QStringLiteral(" END");
}

struct Word {
  QString folded;     // for the exact check in C++
  QString like;       // LIKE pattern body: wildcards escaped, non-ASCII as "_"
  bool ascii = true;  // false: SQL only narrows, C++ has to confirm
  int classBits = 0;  // classes this word names, as a ClassMask
  QString glob;       // only when !ascii: the word for GLOB, see globBody()
};

// Every way `c` is spelt, itself included: "üÜ" for "ü", "bB" for "b", the character alone
// when it has no case. Empty for half of a surrogate pair. An ASCII letter is given its two
// forms and no more -- the Kelvin sign folds to "k" as well, but LIKE, which decides about
// ASCII, does not know that either.
QString spellingsOf(QChar c)
{
  if (c.isSurrogate())
    return QString();
  if (c.unicode() < 128) {
    const QChar lower = c.toLower();
    const QChar upper = c.toUpper();
    return lower == upper ? QString(c) : QString(lower) + upper;
  }
  const uint target = QChar::toCaseFolded(uint(c.unicode()));
  QString out;
  for (uint u = 128; u < 0x10000; ++u)
    if (!QChar::isSurrogate(u) && QChar::toCaseFolded(u) == target)
      out.append(QChar(ushort(u)));
  return out;
}

// The word as the body of a GLOB pattern. GLOB compares exactly, non-ASCII included, and
// knows sets: each letter becomes the set of its spellings ("[üÜ][bB][eE][rR]"), which says
// in SQL what the exact check will ask in C++. A character that cannot be put that way is
// "?", any one character. See narrowing() for why this exists beside the LIKE pattern.
QString globBody(const QString& word)
{
  // No letter has more spellings than a handful; a set longer than this is not a letter's.
  const int kMaxSpellings = 6;
  QString out;
  for (int i = 0; i < word.size(); ++i) {
    const QChar c = word.at(i);
    const QString all = spellingsOf(c);
    if (all.isEmpty() || all.size() > kMaxSpellings) {
      out.append(QLatin1Char('?'));
      // A character outside the BMP is two QChars but one "?" to SQLite.
      if (c.isHighSurrogate() && i + 1 < word.size() && word.at(i + 1).isLowSurrogate())
        ++i;
    } else if (all.size() > 1) {
      out.append(QLatin1Char('[') + all + QLatin1Char(']'));
    } else if (c == QLatin1Char('*') || c == QLatin1Char('?') || c == QLatin1Char('[')) {
      // GLOB has no escape character; a set of one is how its own signs are taken literally.
      out.append(QLatin1Char('[') + QString(c) + QLatin1Char(']'));
    } else {
      out.append(c);
    }
  }
  return out;
}

// LIKE compares ASCII letters without case and everything else byte for byte, so "über" would
// never find "ÜBER". Each non-ASCII character becomes "_" (any one character) and the caller
// confirms the hit with fold(). % _ and the escape character itself are taken literally.
QString likeBody(const QString& word, bool* ascii)
{
  QString out;
  *ascii = true;
  for (int i = 0; i < word.size(); ++i) {
    const QChar c = word.at(i);
    if (c.unicode() > 127) {
      *ascii = false;
      out.append(QLatin1Char('_'));
      // A character outside the BMP is two QChars but one "_" to SQLite.
      if (c.isHighSurrogate() && i + 1 < word.size() && word.at(i + 1).isLowSurrogate())
        ++i;
    } else if (c == QLatin1Char('%') || c == QLatin1Char('_') || c == QLatin1Char('\\')) {
      out.append(QLatin1Char('\\'));
      out.append(c);
    } else {
      out.append(c);
    }
  }
  return out;
}

QVector<Word> wordsOf(const QString& text)
{
  QVector<Word> out;
  const QStringList parts = text.simplified().split(QLatin1Char(' '));
  for (const QString& raw : parts) {
    const QString bare = stripApostrophes(raw);
    if (bare.isEmpty())
      continue;
    Word w;
    w.folded = bare.toCaseFolded();
    w.like = likeBody(bare, &w.ascii);
    if (!w.ascii)
      w.glob = globBody(bare);
    out.push_back(w);
    if (out.size() >= kMaxWords)
      break;
  }
  return out;
}

bool allAscii(const QVector<Word>& words)
{
  for (const Word& w : words)
    if (!w.ascii)
      return false;
  return true;
}

// expr LIKE '<lead><body>%' with the escape clause every pattern here needs.
QString likeClause(const QString& expr, const QString& lead, const QString& body)
{
  return QStringLiteral("%1 LIKE %2 ESCAPE '\\'")
    .arg(expr, literal(lead + body + QLatin1Char('%')));
}

// "_" fits any character, so a short word lets nearly every row through: "h_" (for "hü") is
// true of any name with an h in it, "_" (for a lone "ü") of every name there is, and on a
// Russian or Korean client every word is nothing but "_". The exact check then sees only the
// first kVerifyCap of those rows, by name -- and the names that do hold an Ü sort behind Z.
// So where a word is not ASCII, SQL is also given it letter by letter in every spelling.
// This only narrows what "_" let through; the exact check still decides.
QStringList narrowing(const QString& expr, const Word& w)
{
  if (w.glob.isEmpty())
    return QStringList();
  return QStringList(QStringLiteral("%1 GLOB %2")
    .arg(expr, literal(QLatin1Char('*') + w.glob + QLatin1Char('*'))));
}

// 0: the name starts with what was typed first. 1: some word of the name starts with a typed
// word. 2: a hit in the middle. "zorn" should list "Zorn der ..." before "Verzorntes ...".
int prefixRank(const QString& foldedName, const QVector<Word>& words)
{
  if (words.isEmpty())
    return 0;
  if (foldedName.startsWith(words.first().folded))
    return 0;
  const QStringList parts = foldedName.split(QRegularExpression(QStringLiteral("[\\s\\-]+")));
  for (const Word& w : words)
    for (const QString& p : parts)
      if (p.startsWith(w.folded))
        return 1;
  return 2;
}

// The same ranking as an ORDER BY term, for the item list where SQL applies the limit.
QString rankSql(const QString& expr, const QVector<Word>& words)
{
  if (words.isEmpty())
    return QString();
  const QString& body = words.first().like;
  return QStringLiteral("CASE WHEN %1 THEN 0 WHEN %2 THEN 1 ELSE 2 END, ")
    .arg(likeClause(expr, QString(), body), likeClause(expr, QStringLiteral("% "), body));
}

// --- what the cache holds -------------------------------------------------------------------------

// Asked of sqlite_master rather than by trying the table: a failed statement is logged as an
// error by the engine, and this runs on every search.
bool hasTables(const Runner& run, const QStringList& names)
{
  QStringList quoted;
  for (const QString& n : names)
    quoted << literal(n.toLower());
  const Rows r = run(tagged("tables", QStringLiteral(
    "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND lower(name) IN (%1)")
    .arg(quoted.join(QLatin1Char(',')))));
  return !r.isEmpty() && num(r.first(), 0) == names.size();
}

// The columns a table has, in lower case; none when the table is missing.
QSet<QString> columnsOf(const Runner& run, const char* table)
{
  QSet<QString> out;
  const Rows r = run(tagged("columns", QStringLiteral("PRAGMA table_info(%1)")
                                         .arg(QLatin1String(table))));
  for (const QStringList& row : r)
    out.insert(cell(row, 1).toLower());
  return out;
}

bool hasColumn(const Runner& run, const char* table, const char* column)
{
  return columnsOf(run, table).contains(QString::fromLatin1(column).toLower());
}

// ItemAppearance.DefaultIconFileDataID arrives with schema 14. A cache or a game definition
// without it still lists everything, only without pictures.
bool hasIcons(const Runner& run)
{
  return hasColumn(run, "ItemAppearance", "DefaultIconFileDataID");
}

// id -> folded names, built-in plus the database's own.
QVector<QPair<int, QStringList>> classNames(const Runner& run)
{
  QHash<int, QStringList> byId;
  for (const auto& c : kClassNames)
    byId[c.id] = fold(QString::fromUtf8(c.names)).split(QLatin1Char(' '));
  if (hasColumn(run, "ChrClasses", "Name_Lang")) {
    const Rows r = run(tagged("classes", QStringLiteral(
      "SELECT ID, Name_Lang FROM ChrClasses WHERE Name_Lang <> ''")));
    for (const QStringList& row : r) {
      const int id = num(row, 0);
      if (id >= 1 && id <= 31)
        byId[id] += fold(cell(row, 1)).split(QLatin1Char(' '));
    }
  }
  QVector<QPair<int, QStringList>> out;
  for (auto it = byId.constBegin(); it != byId.constEnd(); ++it)
    out.push_back(qMakePair(it.key(), it.value()));
  return out;
}

// Three letters at least: "ma" should not turn every search into "mage".
void markClassWords(QVector<Word>& words, const QVector<QPair<int, QStringList>>& classes)
{
  for (Word& w : words) {
    if (w.folded.size() < 3)
      continue;
    for (const auto& c : classes)
      for (const QString& name : c.second)
        if (name.startsWith(w.folded))
          w.classBits |= 1 << (c.first - 1);
  }
}

// --- sets ---------------------------------------------------------------------------------------

const char* const kSetColumns =
  "s.ID, s.Name_Lang, COALESCE(g.Name_Lang,''), COALESCE(d.Description_Lang,''), "
  "s.ClassMask, s.ExpansionID, s.ParentTransmogSetID";
const char* const kSetFrom =
  " FROM TransmogSet s"
  " LEFT JOIN TransmogSetGroup g ON g.ID = s.TransmogSetGroupID"
  " LEFT JOIN ItemNameDescription d ON d.ID = s.ItemNameDescriptionID";
// Flags & 1 is "hidden": mostly loose ensemble fragments the wardrobe does not list either.
// Nine live sets sit in encrypted sections and read back without a name.
const char* const kSetVisible = "s.Name_Lang <> '' AND (s.Flags & 1) = 0";
// Some 180 visible sets list no piece at all. Asked as one uncorrelated subquery, which SQLite
// evaluates once per statement: the same question per row ("EXISTS ... WHERE i.TransmogSetID =
// s.ID") takes seconds on a cache that has not got the index on that column yet.
const char* const kSetHasPieces = "s.ID IN (SELECT i.TransmogSetID FROM TransmogSetItem i)";
// The wardrobe's own order: newest expansion, newest patch, then the order the game gives.
const char* const kSetOrder =
  " ORDER BY s.ExpansionID DESC, s.PatchIntroduced DESC, s.UiOrder DESC, s.ID DESC";

struct RawSet {
  SetHit hit;
  int parent = 0;
};

RawSet rawSet(const QStringList& row)
{
  RawSet r;
  r.hit.id = num(row, 0);
  r.hit.name = cell(row, 1);
  r.hit.group = cell(row, 2);
  r.hit.variant = cell(row, 3);
  r.hit.classMask = num(row, 4);
  r.hit.expansion = num(row, 5);
  r.parent = num(row, 6);
  return r;
}

// Which piece's icon stands for the whole set: the helmet says most, then chest and shoulders.
int iconRank(int invType)
{
  switch (slotOf(invType)) {
    case 1:  return 0;
    case 5:  return 1;
    case 3:  return 2;
    default: return 3 + dressRank(invType);
  }
}

// A family is a base set and everything under it. Nearly always that is one level (the base
// and its tints), but a few sets hang off a variant instead of the base -- and those belong
// with the others, or they could be reached only by pasting their id.
//
// The base of a set's family: its parents followed upwards. Four steps is twice what the data
// has; the bound is there so that rows pointing at each other cannot hold this up.
int familyRoot(const Runner& run, int setId)
{
  int root = setId;
  for (int step = 0; step < 4; ++step) {
    const Rows parent = run(tagged("set-parent", QStringLiteral(
      "SELECT ParentTransmogSetID FROM TransmogSet WHERE ID = %1").arg(root)));
    const int up = parent.isEmpty() ? 0 : num(parent.first(), 0);
    if (up == 0 || up == root)
      break;
    root = up;
  }
  return root;
}

// "s is in the family of `roots`, the base itself aside", for a statement that calls the set s.
QString belowRoots(const QString& roots)
{
  return QStringLiteral("(s.ParentTransmogSetID IN (%1) OR s.ParentTransmogSetID IN"
                        " (SELECT p.ID FROM TransmogSet p WHERE p.ParentTransmogSetID IN (%1)))")
    .arg(roots);
}

// Piece count, icon and family size for the rows that will actually be shown. Done after the
// limit, in three statements over the page, instead of as subqueries on every candidate row.
// Sets that turn out to have no piece are removed: a hundred-odd rows of TransmogSetItem point
// at appearances that do not exist (hence the inner joins), and a set made only of those has
// nothing to put on. No such set is visible in the live data, so finding it this late -- only
// once its page is shown -- costs nothing in practice.
void decorateSets(const Runner& run, QVector<RawSet>& sets)
{
  if (sets.isEmpty())
    return;
  QVector<int> ids, families;
  QHash<int, int> rootOf;                 // a row that is not a base set -> its family's base
  for (const RawSet& s : sets) {
    ids.push_back(s.hit.id);
    // The list is base sets, which are their own root and cost no question; only an id or a
    // link brings a variant here.
    if (s.parent != 0 && !rootOf.contains(s.parent))
      rootOf.insert(s.parent, familyRoot(run, s.parent));
    const int root = s.parent != 0 ? rootOf.value(s.parent) : s.hit.id;
    if (!families.contains(root))
      families.push_back(root);
  }

  const bool icons = hasIcons(run);
  const Rows rows = run(tagged("set-decor", QStringLiteral(
    "SELECT i.TransmogSetID, it.InventoryType, %1"
    " FROM TransmogSetItem i"
    " JOIN ItemModifiedAppearance m ON m.ID = i.ItemModifiedAppearanceID"
    " JOIN Item it ON it.ID = m.ItemID"
    "%2 WHERE i.TransmogSetID IN (%3)"
    " ORDER BY i.TransmogSetID, (i.Flags & 1) DESC, i.ID")
    .arg(icons ? QStringLiteral("COALESCE(a.DefaultIconFileDataID,0)") : QStringLiteral("0"),
         icons ? QStringLiteral(" LEFT JOIN ItemAppearance a ON a.ID = m.ItemAppearanceID")
               : QString(),
         idList(ids))));

  struct Seen { QSet<int> slotsFilled; int icon = 0; int rank = 9999; };
  QHash<int, Seen> bySet;
  for (const QStringList& row : rows) {
    Seen& s = bySet[num(row, 0)];
    const int invType = num(row, 1);
    s.slotsFilled.insert(slotOf(invType));
    const int icon = num(row, 2);
    // Rows arrive primary first, so the first icon of a rank is the primary piece's.
    if (icon != 0 && iconRank(invType) < s.rank) {
      s.icon = icon;
      s.rank = iconRank(invType);
    }
  }

  // Counted per base: a set directly under it reports the base as its parent, one a level
  // further down reports the set in between, whose own parent is the base.
  QHash<int, int> children;
  const Rows fam = run(tagged("set-families", QStringLiteral(
    "SELECT CASE WHEN s.ParentTransmogSetID IN (%1) THEN s.ParentTransmogSetID"
    " ELSE (SELECT p.ParentTransmogSetID FROM TransmogSet p WHERE p.ID = s.ParentTransmogSetID)"
    " END, COUNT(*) FROM TransmogSet s WHERE %2 AND %3 GROUP BY 1")
    .arg(idList(families), belowRoots(idList(families)), QLatin1String(kSetVisible))));
  for (const QStringList& row : fam)
    children[num(row, 0)] = num(row, 1);

  QVector<RawSet> kept;
  kept.reserve(sets.size());
  for (RawSet s : sets) {
    const Seen seen = bySet.value(s.hit.id);
    s.hit.pieceCount = seen.slotsFilled.size();
    s.hit.iconFileId = seen.icon;
    s.hit.variantCount = 1 + children.value(s.parent != 0 ? rootOf.value(s.parent) : s.hit.id);
    if (s.hit.pieceCount > 0)
      kept.push_back(s);
  }
  sets = kept;
}

QVector<SetHit> hitsOf(const QVector<RawSet>& sets)
{
  QVector<SetHit> out;
  out.reserve(sets.size());
  for (const RawSet& s : sets)
    out.push_back(s.hit);
  return out;
}

QVector<RawSet> rawSets(const Rows& rows)
{
  QVector<RawSet> out;
  out.reserve(rows.size());
  for (const QStringList& row : rows)
    out.push_back(rawSet(row));
  return out;
}

bool setMatches(const RawSet& s, const QVector<Word>& words)
{
  if (words.isEmpty())
    return true;
  const QString name = fold(s.hit.name);
  const QString group = fold(s.hit.group);
  const QString variant = fold(s.hit.variant);
  for (const Word& w : words) {
    if (name.contains(w.folded) || group.contains(w.folded) || variant.contains(w.folded))
      continue;
    if ((s.hit.classMask & w.classBits) != 0)
      continue;
    return false;
  }
  return true;
}

// The text search over base sets. Not limited: the caller counts, ranks and cuts.
QVector<RawSet> searchSets(const Runner& run, const Query& q, const QString& text)
{
  QVector<Word> words = wordsOf(text);
  if (!words.isEmpty())
    markClassWords(words, classNames(run));

  QStringList where;
  where << QLatin1String(kSetVisible) << QStringLiteral("s.ParentTransmogSetID = 0")
        << QLatin1String(kSetHasPieces);
  // ClassMask 0 is "every class" and belongs in every class's list.
  if (q.classId >= 1 && q.classId <= 31)
    where << QStringLiteral("(s.ClassMask = 0 OR (s.ClassMask & %1) <> 0)")
               .arg(1 << (q.classId - 1));
  if (!q.expansions.isEmpty())
    where << QStringLiteral("s.ExpansionID IN (%1)").arg(idList(q.expansions));
  if (q.pvpOnly)
    where << QStringLiteral("(s.Flags & 16) <> 0");

  const QString pct = QStringLiteral("%");
  for (const Word& w : words) {
    QStringList any;
    any << likeClause(hay(QStringLiteral("s.Name_Lang")), pct, w.like)
        << likeClause(hay(QStringLiteral("g.Name_Lang")), pct, w.like)
        << likeClause(hay(QStringLiteral("d.Description_Lang")), pct, w.like);
    if (w.classBits != 0)
      any << QStringLiteral("(s.ClassMask & %1) <> 0").arg(w.classBits);
    where << QLatin1Char('(') + any.join(QStringLiteral(" OR ")) + QLatin1Char(')');
  }

  const Rows rows = run(tagged("sets", QStringLiteral("SELECT ") + QLatin1String(kSetColumns)
    + QLatin1String(kSetFrom) + QStringLiteral(" WHERE ") + where.join(QStringLiteral(" AND "))
    + QLatin1String(kSetOrder)));

  // SQL has narrowed with "_" for every non-ASCII character; this is the exact answer. The
  // table has a few thousand rows, so every candidate is checked.
  QVector<RawSet> hits;
  for (const QStringList& row : rows) {
    const RawSet s = rawSet(row);
    if (setMatches(s, words))
      hits.push_back(s);
  }
  if (!words.isEmpty()) {
    QHash<int, int> rank;
    for (const RawSet& s : hits)
      rank[s.hit.id] = prefixRank(fold(s.hit.name), words);
    std::stable_sort(hits.begin(), hits.end(), [&rank](const RawSet& a, const RawSet& b) {
      return rank.value(a.hit.id) < rank.value(b.hit.id);
    });
  }
  return hits;
}

// One set by id, for a pasted id or link. Hidden sets and variants are allowed here: whoever
// pastes the id of one asked for exactly that.
QVector<RawSet> setById(const Runner& run, int id)
{
  return rawSets(run(tagged("set-by-id", QStringLiteral("SELECT ") + QLatin1String(kSetColumns)
    + QLatin1String(kSetFrom)
    + QStringLiteral(" WHERE s.ID = %1 AND s.Name_Lang <> ''").arg(id))));
}

QVector<RawSet> rawSetsContaining(const Runner& run, int itemId)
{
  return rawSets(run(tagged("sets-of-item", QStringLiteral("SELECT ") + QLatin1String(kSetColumns)
    + QLatin1String(kSetFrom) + QStringLiteral(" WHERE ") + QLatin1String(kSetVisible)
    // Nested rather than joined: TransmogSetItem has no index on the appearance column, and
    // this way it is walked once against the item's handful of rows instead of once per row.
    + QStringLiteral(" AND s.ID IN (SELECT i.TransmogSetID FROM TransmogSetItem i"
                     " WHERE i.ItemModifiedAppearanceID IN (SELECT m.ID"
                     " FROM ItemModifiedAppearance m WHERE m.ItemID = %1))").arg(itemId)
    + QLatin1String(kSetOrder))));
}

void appendUnique(QVector<RawSet>& into, const QVector<RawSet>& more)
{
  QSet<int> have;
  for (const RawSet& s : into)
    have.insert(s.hit.id);
  for (const RawSet& s : more) {
    if (have.contains(s.hit.id))
      continue;
    have.insert(s.hit.id);
    into.push_back(s);
  }
}

QVector<SetHit> finishSets(const Runner& run, QVector<RawSet> sets, int limit, int* total)
{
  const int found = sets.size();
  if (sets.size() > limit)
    sets.resize(limit);
  const int page = sets.size();
  decorateSets(run, sets);
  if (total)
    *total = found - (page - sets.size());
  return hitsOf(sets);
}

// --- the default look of an item --------------------------------------------------------------------

// An item's rows in ItemModifiedAppearance are its looks; the engine shows the one with the
// lowest OrderIndex when nothing else is asked for (WoWItem::setId), so that one supplies the
// icon and is what "same look" compares.
struct Look {
  int appearance = 0;
  int display = 0;
  int icon = 0;
};

QHash<int, Look> looksOf(const Runner& run, const QVector<int>& itemIds)
{
  QHash<int, Look> out;
  if (itemIds.isEmpty())
    return out;
  const bool icons = hasIcons(run);
  const Rows rows = run(tagged("item-looks", QStringLiteral(
    "SELECT m.ItemID, m.ItemAppearanceID, COALESCE(a.ItemDisplayInfoID,0), %1"
    " FROM ItemModifiedAppearance m LEFT JOIN ItemAppearance a ON a.ID = m.ItemAppearanceID"
    " WHERE m.ItemID IN (%2) ORDER BY m.ItemID, m.OrderIndex, m.ID")
    .arg(icons ? QStringLiteral("COALESCE(a.DefaultIconFileDataID,0)") : QStringLiteral("0"),
         idList(itemIds))));
  for (const QStringList& row : rows) {
    const int item = num(row, 0);
    if (out.contains(item))
      continue;                       // ordered: the first row of an item is its default look
    Look l;
    l.appearance = num(row, 1);
    l.display = num(row, 2);
    l.icon = num(row, 3);
    out.insert(item, l);
  }
  return out;
}

// --- items --------------------------------------------------------------------------------------

// The 9.2 and 10.x definitions declare ItemSparse with its names only: no quality, no level,
// no expansion. Naming a column that is not there fails the whole statement, and the list
// would be empty with an error in the log for every search. So a level the table lacks reads
// as 0, a quality as -1 (0 is a quality of its own, "poor", and would grey every name), and a
// filter on a missing column is left out.
struct ItemShape {
  bool quality = false;
  bool level = false;
  bool expansion = false;
};

ItemShape itemShape(const Runner& run)
{
  const QSet<QString> cols = columnsOf(run, "ItemSparse");
  ItemShape s;
  s.quality = cols.contains(QStringLiteral("overallqualityid"));
  s.level = cols.contains(QStringLiteral("itemlevel"));
  s.expansion = cols.contains(QStringLiteral("expansionid"));
  return s;
}

// The select list every item query shares; itemHit() reads it. `id` is how the first column is
// written: plain, or MIN(...) when the rows are grouped by look.
QString itemColumns(const ItemShape& shape, const char* id = "Item.ID")
{
  return QLatin1String(id) + QStringLiteral(", ItemSparse.Display_Lang, ")
         + (shape.quality ? QStringLiteral("ItemSparse.OverallQualityID") : QStringLiteral("-1"))
         + QStringLiteral(", ")
         + (shape.level ? QStringLiteral("ItemSparse.ItemLevel") : QStringLiteral("0"))
         + QStringLiteral(", Item.InventoryType");
}
// CROSS JOIN is SQLite's way of fixing the loop order: the names are walked and filtered
// first, and Item is only looked up for the rows that survive. Left to itself the planner
// walks Item and fetches a name for each of its 200,000 rows -- four times slower on a search.
const char* const kItemFrom = " FROM ItemSparse CROSS JOIN Item ON Item.ID = ItemSparse.ID";
// For "one row per look". An item's default look is its row with the lowest OrderIndex, and
// in the data that is 0 for all but a single item; as a join condition that is a plain index
// seek, where "lowest" would be a sorted subquery on every row.
const char* const kItemLookJoin =
  " LEFT JOIN ItemModifiedAppearance m ON m.ItemID = Item.ID AND m.OrderIndex = 0";
const char* const kItemName = "ItemSparse.Display_Lang";

ItemHit itemHit(const QStringList& row)
{
  ItemHit h;
  h.itemId = num(row, 0);
  h.name = cell(row, 1);
  h.quality = num(row, 2);
  h.itemLevel = num(row, 3);
  h.invType = num(row, 4);
  return h;
}

// Icons and the same-look count for the rows that are shown.
void decorateItems(const Runner& run, QVector<ItemHit>& items)
{
  if (items.isEmpty())
    return;
  QVector<int> ids;
  for (const ItemHit& h : items)
    ids.push_back(h.itemId);
  const QHash<int, Look> looks = looksOf(run, ids);

  QSet<int> wanted;
  for (const Look& l : looks)
    if (l.appearance != 0)
      wanted.insert(l.appearance);
  QHash<int, int> shared;
  if (!wanted.isEmpty()) {
    QVector<int> list;
    for (int a : wanted)
      list.push_back(a);
    std::sort(list.begin(), list.end());
    // No index on ItemAppearanceID, so this is one pass over the table for the whole page --
    // which is why it is not a subquery per row.
    const Rows rows = run(tagged("look-counts", QStringLiteral(
      "SELECT m.ItemAppearanceID, COUNT(DISTINCT m.ItemID) FROM ItemModifiedAppearance m"
      " JOIN Item ON Item.ID = m.ItemID JOIN ItemSparse ON ItemSparse.ID = m.ItemID"
      " WHERE m.ItemAppearanceID IN (%1) AND Item.InventoryType <> 0"
      " AND ItemSparse.Display_Lang <> '' GROUP BY m.ItemAppearanceID").arg(idList(list))));
    for (const QStringList& row : rows)
      shared[num(row, 0)] = num(row, 1);
  }

  for (ItemHit& h : items) {
    const Look l = looks.value(h.itemId);
    h.iconFileId = l.icon;
    h.sameLookCount = qMax(1, shared.value(l.appearance));
  }
}

QStringList itemFilters(const Query& q, const ItemShape& shape)
{
  QVector<int> types = q.slotTypes;
  if (types.isEmpty())
    for (int t : kLookTypes)
      types.push_back(t);

  QStringList where;
  where << QStringLiteral("Item.InventoryType IN (%1)").arg(idList(types))
        << QStringLiteral("ItemSparse.Display_Lang <> ''");
  if (!q.expansions.isEmpty() && shape.expansion)
    where << QStringLiteral("ItemSparse.ExpansionID IN (%1)").arg(idList(q.expansions));
  if (!q.qualities.isEmpty() && shape.quality)
    where << QStringLiteral("ItemSparse.OverallQualityID IN (%1)").arg(idList(q.qualities));
  // Item.ClassID 4 is armour; SubclassID then names the material.
  if (!q.armor.isEmpty())
    where << QStringLiteral("Item.ClassID = 4 AND Item.SubclassID IN (%1)").arg(idList(q.armor));
  return where;
}

// The item list for a finished WHERE. `words` drive the ranking and, when one of them is not
// ASCII, the exact check.
QVector<ItemHit> runItems(const Runner& run, const ItemShape& shape, const QStringList& where,
                          const QVector<Word>& words, bool groupLooks, int limit, int* total)
{
  const QString from = QLatin1String(kItemFrom)
                       + (groupLooks ? QLatin1String(kItemLookJoin) : QLatin1String(""))
                       + QStringLiteral(" WHERE ") + where.join(QStringLiteral(" AND "));
  const QString name = QLatin1String(kItemName);
  // The trailing 1 is the id column: the same name twice still has one fixed order.
  const QString order = QStringLiteral(" ORDER BY ") + rankSql(hay(name), words) + name
                        + QStringLiteral(", 1");
  QVector<ItemHit> hits;

  if (allAscii(words)) {
    // SQL can decide alone, so SQL cuts -- and counts, but only when the page overflows: the
    // count is a second walk over the table, and most searches end well below the limit.
    // One row per look: an item without a look row stands for itself, and with a single MIN()
    // SQLite takes the other columns from the row that holds the minimum.
    const QString group = groupLooks
      ? QStringLiteral(" GROUP BY COALESCE(m.ItemAppearanceID, -Item.ID)") : QString();
    const QString columns = itemColumns(shape, groupLooks ? "MIN(Item.ID)" : "Item.ID");
    const Rows rows = run(tagged("items", QStringLiteral("SELECT ") + columns + from + group
      + order + QStringLiteral(" LIMIT %1").arg(limit + 1)));
    for (const QStringList& row : rows)
      hits.push_back(itemHit(row));
    int count = hits.size();
    if (hits.size() > limit) {
      hits.resize(limit);
      const Rows n = run(tagged("items-count", groupLooks
        ? QStringLiteral("SELECT COUNT(*) FROM (SELECT 1") + from + group + QLatin1Char(')')
        : QStringLiteral("SELECT COUNT(*)") + from));
      if (!n.isEmpty())
        count = num(n.first(), 0);
    }
    if (total)
      *total = count;
  } else {
    // "_" let more through than was asked for. Check each candidate, then count and cut here.
    const Rows rows = run(tagged("items", QStringLiteral("SELECT ") + itemColumns(shape)
      + (groupLooks ? QStringLiteral(", COALESCE(m.ItemAppearanceID,0)") : QStringLiteral(", 0"))
      + from + order + QStringLiteral(" LIMIT %1").arg(kVerifyCap)));
    QHash<int, int> lookAt;              // appearance -> its row in hits
    for (const QStringList& row : rows) {
      const QString folded = fold(cell(row, 1));
      bool ok = true;
      for (const Word& w : words)
        if (!folded.contains(w.folded)) {
          ok = false;
          break;
        }
      if (!ok)
        continue;
      const int look = num(row, 5);
      if (look != 0) {
        // The lowest id stands for the look, as MIN(Item.ID) does in the SQL-only path.
        if (lookAt.contains(look)) {
          ItemHit& shown = hits[lookAt.value(look)];
          if (num(row, 0) < shown.itemId)
            shown = itemHit(row);
          continue;
        }
        lookAt.insert(look, hits.size());
      }
      hits.push_back(itemHit(row));
    }
    if (total)
      *total = hits.size();
    if (hits.size() > limit)
      hits.resize(limit);
  }

  decorateItems(run, hits);
  return hits;
}

// --- ItemSet, where the wardrobe tables are missing -------------------------------------------------

QString legacyItemColumns()
{
  QStringList cols;
  for (int i = 1; i <= 17; ++i)
    cols << QStringLiteral("ItemID%1").arg(i);
  return cols.join(QLatin1Char(','));
}

QVector<SetHit> legacySets(const Runner& run, const Parsed& in, int limit, int* total)
{
  QStringList where;
  where << QStringLiteral("Name_Lang <> ''");
  QVector<Word> words;
  const QString name = hay(QStringLiteral("Name_Lang"));
  const QString pct = QStringLiteral("%");
  switch (in.kind) {
    case Parsed::Text:
      words = wordsOf(in.text);
      for (const Word& w : words)
        where << likeClause(name, pct, w.like);
      break;
    case Parsed::ItemId:
      // The number may be a set id, an item of the set, or simply part of a name. Not 0 as an
      // item, though: that is what the table holds in every slot a set does not use.
      where << QStringLiteral("(ID = %1%2 OR %3)")
                 .arg(QString::number(in.id),
                      in.id > 0 ? QStringLiteral(" OR %1 IN (%2)")
                                    .arg(QString::number(in.id), legacyItemColumns())
                                : QString(),
                      likeClause(name, pct, QString::number(in.id)));
      break;
    case Parsed::WowheadItem:
      if (in.id <= 0)
        return QVector<SetHit>();        // as above: 0 would "be in" every set with a free slot
      where << QStringLiteral("%1 IN (%2)").arg(QString::number(in.id), legacyItemColumns());
      break;
    case Parsed::WowheadItemSet:
      where << QStringLiteral("ID = %1").arg(in.id);
      break;
    case Parsed::WowheadTransmogSet:
      return QVector<SetHit>();          // names a table this cache does not have
  }

  const Rows rows = run(tagged("legacy-sets", QStringLiteral("SELECT ID, Name_Lang, ")
    + legacyItemColumns() + QStringLiteral(" FROM ItemSet WHERE ")
    + where.join(QStringLiteral(" AND ")) + QStringLiteral(" ORDER BY Name_Lang, ID")));

  QVector<SetHit> hits;
  QVector<int> firstItems;
  QHash<int, int> rank;
  for (const QStringList& row : rows) {
    const QString folded = fold(cell(row, 1));
    bool ok = true;
    for (const Word& w : words)
      if (!folded.contains(w.folded)) {
        ok = false;
        break;
      }
    if (!ok)
      continue;
    SetHit h;
    h.id = num(row, 0);
    h.legacy = true;
    h.name = cell(row, 1);
    h.variantCount = 1;
    int first = 0;
    for (int i = 2; i < row.size(); ++i) {
      if (num(row, i) <= 0)
        continue;
      ++h.pieceCount;
      if (first == 0)
        first = num(row, i);
    }
    if (h.pieceCount == 0)
      continue;
    h.iconFileId = first;                // the item for now; turned into its icon below
    rank[h.id] = prefixRank(folded, words);
    hits.push_back(h);
  }
  if (!words.isEmpty())
    std::stable_sort(hits.begin(), hits.end(), [&rank](const SetHit& a, const SetHit& b) {
      return rank.value(a.id) < rank.value(b.id);
    });

  if (total)
    *total = hits.size();
  if (hits.size() > limit)
    hits.resize(limit);

  for (const SetHit& h : hits)
    firstItems.push_back(h.iconFileId);
  const QHash<int, Look> looks = looksOf(run, firstItems);
  for (SetHit& h : hits)
    h.iconFileId = looks.value(h.iconFileId).icon;
  return hits;
}

QVector<Piece> legacyPieces(const Runner& run, int setId)
{
  QVector<Piece> out;
  const Rows set = run(tagged("legacy-set", QStringLiteral("SELECT %1 FROM ItemSet WHERE ID = %2")
                                              .arg(legacyItemColumns()).arg(setId)));
  if (set.isEmpty())
    return out;
  QVector<int> ids;
  for (const QString& v : set.first())
    if (v.toInt() > 0)
      ids.push_back(v.toInt());
  if (ids.isEmpty())
    return out;

  const Rows rows = run(tagged("legacy-pieces", QStringLiteral(
    "SELECT Item.ID, Item.InventoryType, COALESCE(ItemSparse.Display_Lang,'') FROM Item"
    " LEFT JOIN ItemSparse ON ItemSparse.ID = Item.ID WHERE Item.ID IN (%1)").arg(idList(ids))));
  QHash<int, QStringList> byId;
  for (const QStringList& row : rows)
    byId.insert(num(row, 0), row);
  const QHash<int, Look> looks = looksOf(run, ids);

  // In the table's order, every entry: that is how these sets were always put on, a later
  // entry replacing an earlier one in the same slot.
  for (int id : ids) {
    if (!byId.contains(id))
      continue;
    const QStringList row = byId.value(id);
    Piece p;
    p.itemId = id;
    p.invType = num(row, 1);
    p.name = cell(row, 2);
    p.displayInfoId = looks.value(id).display;
    p.iconFileId = looks.value(id).icon;
    if (p.invType != 0)
      out.push_back(p);
  }
  return out;
}

}  // namespace

// =================================================================================================

QString literal(const QString& s)
{
  QString t = s;
  t.remove(QChar(0));
  t.replace(QLatin1Char('\''), QStringLiteral("''"));
  return QLatin1Char('\'') + t + QLatin1Char('\'');
}

Parsed parseInput(const QString& input)
{
  Parsed p;
  QString t = input;
  t.remove(QChar(0));
  t = t.simplified();

  // "item-set" before "item": the alternation takes the first that fits.
  static const QRegularExpression link(
    QStringLiteral("(?:^|[/.\\s])wowhead\\.com/\\S*?\\b(item-set|transmog-set|item)=(\\d{1,9})(?!\\d)"),
    QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression bare(
    QStringLiteral("^(item-set|transmog-set|item)[=:](\\d{1,9})$"),
    QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression digits(QStringLiteral("^\\d{1,9}$"));

  QRegularExpressionMatch m = link.match(t);
  if (!m.hasMatch())
    m = bare.match(t);
  p.text = t.left(kMaxInput);
  if (m.hasMatch()) {
    const QString what = m.captured(1).toLower();
    p.kind = what == QLatin1String("item") ? Parsed::WowheadItem
           : what == QLatin1String("item-set") ? Parsed::WowheadItemSet
           : Parsed::WowheadTransmogSet;
    p.id = m.captured(2).toInt();
  } else if (digits.match(t).hasMatch()) {
    p.kind = Parsed::ItemId;
    p.id = t.toInt();
  }
  return p;
}

bool hasTransmogTables(const Runner& run)
{
  if (!run)
    return false;
  if (!hasTables(run, {QStringLiteral("TransmogSet"), QStringLiteral("TransmogSetItem"),
                       QStringLiteral("TransmogSetGroup"), QStringLiteral("ItemNameDescription")}))
    return false;
  // Present is not enough: a table whose DB2 could not be read is created and left empty, and
  // a list built on it would simply be blank.
  const Rows sets = run(tagged("probe-sets", QStringLiteral("SELECT s.ID")
    + QLatin1String(kSetFrom) + QStringLiteral(" WHERE ") + QLatin1String(kSetVisible)
    + QStringLiteral(" AND s.ParentTransmogSetID = 0 LIMIT 1")));
  if (sets.isEmpty())
    return false;
  const Rows items = run(tagged("probe-set-items", QStringLiteral(
    "SELECT i.TransmogSetID FROM TransmogSetItem i WHERE i.ItemModifiedAppearanceID > 0 LIMIT 1")));
  return !items.isEmpty();
}

QVector<SetHit> findSets(const Runner& run, const Query& query, int* total)
{
  if (total)
    *total = 0;
  if (!run)
    return QVector<SetHit>();
  const int limit = qBound(1, query.limit, kMaxLimit);
  const Parsed in = parseInput(query.text);

  // An item-set link names an ItemSet row, whatever else the cache holds.
  if (in.kind == Parsed::WowheadItemSet || !hasTransmogTables(run))
    return legacySets(run, in, limit, total);

  QVector<RawSet> sets;
  switch (in.kind) {
    case Parsed::WowheadTransmogSet:
      sets = setById(run, in.id);
      break;
    case Parsed::WowheadItem:
      sets = rawSetsContaining(run, in.id);
      break;
    case Parsed::ItemId:
      // A bare number can be a set id, an item id or part of a name ("Saison 2"); offered in
      // that order, since the first two are what a pasted number usually is.
      sets = setById(run, in.id);
      appendUnique(sets, rawSetsContaining(run, in.id));
      appendUnique(sets, searchSets(run, query, in.text));
      break;
    default:
      sets = searchSets(run, query, in.text);
      break;
  }
  return finishSets(run, sets, limit, total);
}

QVector<SetHit> variants(const Runner& run, int baseSetId)
{
  if (!run || !hasTransmogTables(run))
    return QVector<SetHit>();
  // Any member of the family may be given.
  const int base = familyRoot(run, baseSetId);

  // The game lists variants in rising UiOrder, the reverse of the main list.
  QVector<RawSet> sets = rawSets(run(tagged("variants", QStringLiteral("SELECT ")
    + QLatin1String(kSetColumns) + QLatin1String(kSetFrom)
    + QStringLiteral(" WHERE (s.ID = %1 OR %2) AND s.Name_Lang <> ''"
                     " AND ((s.Flags & 1) = 0 OR s.ID = %3) ORDER BY s.UiOrder, s.ID")
        .arg(QString::number(base), belowRoots(QString::number(base)),
             QString::number(baseSetId)))));
  decorateSets(run, sets);
  QVector<SetHit> out = hitsOf(sets);
  for (SetHit& h : out)
    h.variantCount = out.size();
  return out;
}

QVector<Piece> pieces(const Runner& run, int setId, bool legacy)
{
  if (!run)
    return QVector<Piece>();
  if (legacy)
    return legacyPieces(run, setId);
  if (!hasTransmogTables(run))
    return QVector<Piece>();

  const bool icons = hasIcons(run);
  // Flags & 1 marks the set's primary source for a slot; the other rows are further items with
  // the same look. Primary first, so the first row of each slot is the one to wear.
  const Rows rows = run(tagged("pieces", QStringLiteral(
    "SELECT it.InventoryType, m.ItemID, m.ItemAppearanceModifierID,"
    " COALESCE(a.ItemDisplayInfoID,0), %1, COALESCE(sp.Display_Lang,'')"
    " FROM TransmogSetItem i"
    " JOIN ItemModifiedAppearance m ON m.ID = i.ItemModifiedAppearanceID"
    " JOIN Item it ON it.ID = m.ItemID"
    " LEFT JOIN ItemAppearance a ON a.ID = m.ItemAppearanceID"
    " LEFT JOIN ItemSparse sp ON sp.ID = m.ItemID"
    " WHERE i.TransmogSetID = %2 ORDER BY (i.Flags & 1) DESC, i.ID")
    .arg(icons ? QStringLiteral("COALESCE(a.DefaultIconFileDataID,0)") : QStringLiteral("0"))
    .arg(setId)));

  QVector<Piece> out;
  QSet<int> filled;
  for (const QStringList& row : rows) {
    Piece p;
    p.invType = num(row, 0);
    if (p.invType == 0 || filled.contains(slotOf(p.invType)))
      continue;
    filled.insert(slotOf(p.invType));
    p.itemId = num(row, 1);
    p.modifierId = num(row, 2);
    p.displayInfoId = num(row, 3);
    p.iconFileId = num(row, 4);
    p.name = cell(row, 5);
    out.push_back(p);
  }
  std::stable_sort(out.begin(), out.end(), [](const Piece& a, const Piece& b) {
    return dressRank(a.invType) < dressRank(b.invType);
  });
  return out;
}

QVector<ItemHit> findItems(const Runner& run, const Query& query, int* total)
{
  if (total)
    *total = 0;
  if (!run)
    return QVector<ItemHit>();
  const int limit = qBound(1, query.limit, kMaxLimit);
  const Parsed in = parseInput(query.text);
  const QString name = hay(QLatin1String(kItemName));
  const QString pct = QStringLiteral("%");

  const ItemShape shape = itemShape(run);
  QStringList where = itemFilters(query, shape);
  QVector<Word> words;
  switch (in.kind) {
    case Parsed::Text:
      words = wordsOf(in.text);
      for (const Word& w : words) {
        where << likeClause(name, pct, w.like);
        where += narrowing(name, w);
      }
      break;
    case Parsed::ItemId:
      // Digits are meant as an id -- that is how one is pasted out of a link or a log. The
      // name stays in the OR so an item with a number in its name is still reachable. The id
      // is ItemSparse's (the same number): a condition on the outer table of the join is
      // decided before Item is looked up at all.
      where << QStringLiteral("(ItemSparse.ID = %1 OR %2)")
                 .arg(QString::number(in.id), likeClause(name, pct, QString::number(in.id)));
      break;
    case Parsed::WowheadItem:
      where << QStringLiteral("ItemSparse.ID = %1").arg(in.id);
      break;
    case Parsed::WowheadItemSet:
    case Parsed::WowheadTransmogSet: {
      // A set link in the item list shows what the set is made of.
      QVector<int> ids;
      for (const Piece& p : pieces(run, in.id, in.kind == Parsed::WowheadItemSet))
        ids.push_back(p.itemId);
      if (ids.isEmpty())
        return QVector<ItemHit>();
      where << QStringLiteral("ItemSparse.ID IN (%1)").arg(idList(ids));
      break;
    }
  }
  return runItems(run, shape, where, words, query.groupLooks, limit, total);
}

QVector<SetHit> setsContaining(const Runner& run, int itemId)
{
  if (!run)
    return QVector<SetHit>();
  if (!hasTransmogTables(run)) {
    Parsed in;
    in.kind = Parsed::WowheadItem;
    in.id = itemId;
    return legacySets(run, in, kMaxLimit, nullptr);
  }
  return finishSets(run, rawSetsContaining(run, itemId), kMaxLimit, nullptr);
}

QVector<ItemHit> sameLook(const Runner& run, int itemId, int limit)
{
  if (!run)
    return QVector<ItemHit>();
  const Look look = looksOf(run, {itemId}).value(itemId);
  if (look.appearance == 0)
    return QVector<ItemHit>();
  const Rows rows = run(tagged("same-look", QStringLiteral("SELECT DISTINCT ")
    + itemColumns(itemShape(run))
    + QStringLiteral(" FROM ItemModifiedAppearance m JOIN Item ON Item.ID = m.ItemID"
                     " JOIN ItemSparse ON ItemSparse.ID = m.ItemID"
                     " WHERE m.ItemAppearanceID = %1 AND Item.InventoryType <> 0"
                     " AND ItemSparse.Display_Lang <> ''"
                     " ORDER BY ItemSparse.Display_Lang, Item.ID LIMIT %2")
        .arg(look.appearance).arg(qBound(1, limit, kMaxLimit))));
  QVector<ItemHit> hits;
  for (const QStringList& row : rows)
    hits.push_back(itemHit(row));
  decorateItems(run, hits);
  return hits;
}

}  // namespace catalog
