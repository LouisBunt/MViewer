// Tests for the catalogue (Catalog.cpp): what a search line means, as SQL.
//
// The queries run for real, against the SQLite the application ships (the in-tree
// engine/Source/core/sqlite3.c, 3.8.7.1), so every statement is proven to parse and to behave
// on that version -- including the two things it does differently from what one would hope:
// LIKE folds ASCII only, and there is no bind interface on the engine's query call, so the
// text typed into the search box travels inside the SQL string.
//
// The tables are built here by hand, in the shape the cache has (database.xml's names and
// types). Every name and id in them is invented; nothing is game data.
//
// Each case is a search that used to fail or a rule the wardrobe follows:
//   an apostrophe ("Gladiator's", "Dal'Test"), an umlaut in the other case ("ÜBER"/"über"),
//   words in any order ("helm judgment"), the LIKE wildcards typed literally, a quote meant to
//   break out of the statement, the class mask with its 0 = everyone, the game's own order,
//   one primary piece per slot with its tint, and the fall-back to ItemSet.
// The later ones come from a review of the first version: the backslash, a backtick standing
// in for the apostrophe, a lone "ü" in a table too big to check row by row, a variant of a
// variant, the 0 an unused ItemSet slot holds, and the ItemSparse of the older definitions.
//
//   catalogtest
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <string>

#include <QString>
#include <QStringList>
#include <QVector>

#include "Catalog.h"
#include "sqlite3.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                \
      failures++;                                                                \
    }                                                                            \
  } while (0)

QString U(const char* utf8) { return QString::fromUtf8(utf8); }

// An in-memory database behaving like GameDatabase::sqlQuery: one statement in, rows of
// strings out, an empty result when the statement fails. Failures are counted, because the
// catalogue promises never to cause one -- the engine logs each as an error.
class Db
{
public:
  Db() { sqlite3_open(":memory:", &db_); }
  ~Db() { sqlite3_close(db_); }

  catalog::Rows query(const QString& sql)
  {
    catalog::Rows rows;
    char* err = nullptr;
    const std::string utf8 = sql.toStdString();
    if (sqlite3_exec(db_, utf8.c_str(), &Db::collect, &rows, &err) != SQLITE_OK) {
      ++errors;
      lastError = QString::fromUtf8(err ? err : "?") + QStringLiteral(" in: ") + sql;
      sqlite3_free(err);
      return catalog::Rows();
    }
    ++statements;
    return rows;
  }

  void exec(const char* sql)
  {
    const int before = errors;
    query(U(sql));
    if (errors != before) {
      std::printf("fixture: %s\n", lastError.toUtf8().constData());
      failures++;
      errors = before;
    }
  }

  catalog::Runner runner()
  {
    return [this](const QString& sql) { return query(sql); };
  }

  int count(const char* table)
  {
    const catalog::Rows r = query(QStringLiteral("SELECT COUNT(*) FROM ") + U(table));
    return r.isEmpty() ? -1 : r.first().first().toInt();
  }

  int errors = 0;
  int statements = 0;
  QString lastError;

private:
  static int collect(void* out, int n, char** vals, char**)
  {
    QStringList row;
    for (int i = 0; i < n; ++i)
      row << QString::fromUtf8(vals[i]);       // NULL becomes an empty string, as in the engine
    static_cast<catalog::Rows*>(out)->push_back(row);
    return 0;
  }
  sqlite3* db_ = nullptr;
};

// --- the fixture -------------------------------------------------------------------------------

// Tables every game definition has. oldSparse: ItemSparse as the 9.2 and 10.x definitions
// declare it -- the names, and nothing about quality, level or expansion.
void createItemTables(Db& db, bool withIconColumn, bool oldSparse = false)
{
  db.exec(withIconColumn
    ? "CREATE TABLE ItemAppearance (ID int32 PRIMARY KEY NOT NULL, ItemDisplayInfoID int32,"
      " DefaultIconFileDataID int32)"
    : "CREATE TABLE ItemAppearance (ID int32 PRIMARY KEY NOT NULL, ItemDisplayInfoID int32)");
  db.exec("CREATE TABLE ItemModifiedAppearance (ID int32 PRIMARY KEY NOT NULL, ItemID int32,"
          " ItemAppearanceModifierID int32, ItemAppearanceID int32, OrderIndex int32)");
  db.exec("CREATE INDEX idx_ima_itemid ON ItemModifiedAppearance(ItemID)");
  db.exec("CREATE TABLE Item (ID int32 PRIMARY KEY NOT NULL, ClassID uint8, SubclassID uint8,"
          " InventoryType int8, SheathType uint8)");
  db.exec(oldSparse
    ? "CREATE TABLE ItemSparse (ID int32 PRIMARY KEY NOT NULL, AllowableRace uint64,"
      " Description_lang text, Display3_Lang text, Display2_Lang text, Display1_Lang text,"
      " Display_Lang text)"
    : "CREATE TABLE ItemSparse (ID int32 PRIMARY KEY NOT NULL, Display_Lang text,"
      " ExpansionID int32, OverallQualityID int32, ItemLevel int32)");
  db.exec("CREATE TABLE ItemSet (ID int32 PRIMARY KEY NOT NULL, Name_Lang text,"
          " ItemID1 uint32, ItemID2 uint32, ItemID3 uint32, ItemID4 uint32, ItemID5 uint32,"
          " ItemID6 uint32, ItemID7 uint32, ItemID8 uint32, ItemID9 uint32, ItemID10 uint32,"
          " ItemID11 uint32, ItemID12 uint32, ItemID13 uint32, ItemID14 uint32, ItemID15 uint32,"
          " ItemID16 uint32, ItemID17 uint32)");
}

// The wardrobe tables, as the 12.0 definition declares them from schema 14 on.
void createWardrobeTables(Db& db)
{
  db.exec("CREATE TABLE TransmogSet (Name_Lang text, ID int32 PRIMARY KEY NOT NULL,"
          " ClassMask int32, Flags int32, TransmogSetGroupID int32, ItemNameDescriptionID int32,"
          " ParentTransmogSetID int32, ExpansionID int32, PatchIntroduced int32, UiOrder int32)");
  db.exec("CREATE TABLE TransmogSetItem (ID int32 PRIMARY KEY NOT NULL, TransmogSetID int32,"
          " ItemModifiedAppearanceID int32, Flags int32)");
  db.exec("CREATE TABLE TransmogSetGroup (ID int32 PRIMARY KEY NOT NULL, Name_Lang text)");
  db.exec("CREATE TABLE ItemNameDescription (ID int32 PRIMARY KEY NOT NULL,"
          " Description_Lang text)");
  db.exec("CREATE TABLE ChrClasses (Name_Lang text, Filename text, ID int32 PRIMARY KEY NOT NULL)");
  db.exec("CREATE INDEX idx_tsi_set ON TransmogSetItem(TransmogSetID)");
  db.exec("CREATE INDEX idx_ts_parent ON TransmogSet(ParentTransmogSetID)");
}

// An item with its default look. Appearance a -> display a+1000, icon a+5000.
void addItem(Db& db, int id, const char* name, int invType, int appearance, int quality = 4,
             int level = 60, int expansion = 0, int armourClass = 4, bool withIcon = true)
{
  db.query(QStringLiteral("INSERT INTO Item VALUES (%1, 4, %2, %3, 0)")
             .arg(id).arg(armourClass).arg(invType));
  if (name)
    db.query(QStringLiteral("INSERT INTO ItemSparse VALUES (%1, %2, %3, %4, %5)")
               .arg(id).arg(catalog::literal(U(name))).arg(expansion).arg(quality).arg(level));
  if (appearance != 0) {
    db.query(withIcon
      ? QStringLiteral("INSERT OR IGNORE INTO ItemAppearance VALUES (%1, %2, %3)")
          .arg(appearance).arg(appearance + 1000).arg(appearance + 5000)
      : QStringLiteral("INSERT OR IGNORE INTO ItemAppearance VALUES (%1, %2)")
          .arg(appearance).arg(appearance + 1000));
    // The row id is derived, so a test can name it: item * 10 + order index.
    db.query(QStringLiteral("INSERT INTO ItemModifiedAppearance VALUES (%1, %2, 0, %3, 0)")
               .arg(id * 10).arg(id).arg(appearance));
  }
}

// The same for a cache of the older shape: no icon column, and a name is all ItemSparse has.
void addOldItem(Db& db, int id, const char* name, int invType, int appearance)
{
  db.query(QStringLiteral("INSERT INTO Item VALUES (%1, 4, 4, %2, 0)").arg(id).arg(invType));
  db.query(QStringLiteral("INSERT INTO ItemSparse (ID, Display_Lang) VALUES (%1, %2)")
             .arg(id).arg(catalog::literal(U(name))));
  db.query(QStringLiteral("INSERT OR IGNORE INTO ItemAppearance VALUES (%1, %2)")
             .arg(appearance).arg(appearance + 1000));
  db.query(QStringLiteral("INSERT INTO ItemModifiedAppearance VALUES (%1, %2, 0, %3, 0)")
             .arg(id * 10).arg(id).arg(appearance));
}

// An ItemSet row the way the cache stores it: all seventeen item columns, the unused ones 0
// (not NULL -- with NULL, "0 IN (ItemID1, ...)" is never true and a whole bug stays hidden).
void addLegacySet(Db& db, int id, const char* name, std::initializer_list<int> items)
{
  QString sql = QStringLiteral("INSERT INTO ItemSet VALUES (%1, %2").arg(id)
                  .arg(catalog::literal(U(name)));
  int written = 0;
  for (int item : items) {
    sql += QStringLiteral(", %1").arg(item);
    ++written;
  }
  for (; written < 17; ++written)
    sql += QStringLiteral(", 0");
  db.query(sql + QLatin1Char(')'));
}

// A further look of an item: the tint a variant of a set wears.
void addLook(Db& db, int item, int order, int modifier, int appearance)
{
  db.query(QStringLiteral("INSERT OR IGNORE INTO ItemAppearance VALUES (%1, %2, %3)")
             .arg(appearance).arg(appearance + 1000).arg(appearance + 5000));
  db.query(QStringLiteral("INSERT INTO ItemModifiedAppearance VALUES (%1, %2, %3, %4, %5)")
             .arg(item * 10 + order).arg(item).arg(modifier).arg(appearance).arg(order));
}

void addSet(Db& db, int id, const char* name, int classMask, int flags, int group, int label,
            int parent, int expansion, int patch, int uiOrder)
{
  db.query(QStringLiteral("INSERT INTO TransmogSet VALUES (%1, %2, %3, %4, %5, %6, %7, %8, %9, %10)")
             .arg(catalog::literal(U(name))).arg(id).arg(classMask).arg(flags).arg(group)
             .arg(label).arg(parent).arg(expansion).arg(patch).arg(uiOrder));
}

int nextSetItemId = 1;
void addSetItem(Db& db, int set, int modifiedAppearance, bool primary)
{
  db.query(QStringLiteral("INSERT INTO TransmogSetItem VALUES (%1, %2, %3, %4)")
             .arg(nextSetItemId++).arg(set).arg(modifiedAppearance).arg(primary ? 1 : 0));
}

enum {
  // classes, as ClassMask bits
  kWarrior = 1, kPaladin = 2, kHunter = 4, kSeer = 16,   // class 5 carries a made-up name below
  // set flags
  kHidden = 1, kPvp = 16
};

void fill(Db& db)
{
  createItemTables(db, true);
  createWardrobeTables(db);

  db.exec("INSERT INTO TransmogSetGroup VALUES (1, 'Proving Vault')");
  db.exec("INSERT INTO TransmogSetGroup VALUES (2, 'Mock Season 1')");
  db.exec("INSERT INTO TransmogSetGroup VALUES (3, 'Prüfstand der Übung')");
  db.exec("INSERT INTO ItemNameDescription VALUES (1, 'Normal')");
  db.exec("INSERT INTO ItemNameDescription VALUES (2, 'Heroic')");
  db.exec("INSERT INTO ItemNameDescription VALUES (3, 'Mythic')");
  db.exec("INSERT INTO ItemNameDescription VALUES (4, 'Raid Finder')");
  db.exec("INSERT INTO ItemNameDescription VALUES (5, 'Gladiator')");
  db.exec("INSERT INTO ItemNameDescription VALUES (6, 'Elite')");
  // The client's own class names. "Seher" is in no built-in list: finding a set by it proves
  // the names are read from the database.
  db.exec("INSERT INTO ChrClasses VALUES ('Krieger', 'WARRIOR', 1)");
  db.exec("INSERT INTO ChrClasses VALUES ('Paladin', 'PALADIN', 2)");
  db.exec("INSERT INTO ChrClasses VALUES ('Seher', 'SEER', 5)");

  // --- items. 9001xx: a raid set in four tints.
  addItem(db, 900101, "Mock Judgment Crown", 1, 11, 4, 76);
  addItem(db, 900102, "Mock Judgment Spaulders", 3, 12);
  addItem(db, 900103, "Mock Judgment Breastplate", 5, 13);
  addItem(db, 900104, "Mock Judgment Robe", 20, 14);            // same slot as the breastplate
  addItem(db, 900105, "Helm of Mock Judgment", 1, 11);          // second source, same look
  addItem(db, 900106, "Judgment Replica Helm", 1, 11, 3, 40);   // same look, in no set
  addItem(db, 900107, "Mock Judgment Greaves", 8, 15);
  for (int item = 900101; item <= 900103; ++item) {
    addLook(db, item, 1, 4, (item - 900100) + 110);              // Raid Finder
    addLook(db, item, 2, 1, (item - 900100) + 120);              // Heroic
    addLook(db, item, 3, 3, (item - 900100) + 130);              // Mythic
  }
  // 9002xx: a PvP set whose only look IS a modified one (no modifier-0 row at all).
  db.exec("INSERT INTO Item VALUES (900201, 4, 4, 1, 0)");
  db.exec("INSERT INTO ItemSparse VALUES (900201, 'Ember Gladiator''s Plate Helm', 11, 4, 700)");
  db.exec("INSERT INTO Item VALUES (900202, 4, 4, 7, 0)");
  db.exec("INSERT INTO ItemSparse VALUES (900202, 'Ember Gladiator''s Plate Legguards', 11, 4, 700)");
  addLook(db, 900201, 0, 159, 21);
  addLook(db, 900201, 1, 160, 31);
  addLook(db, 900202, 0, 159, 22);
  addLook(db, 900202, 1, 160, 32);
  // 9003xx: names for the text rules.
  addItem(db, 900301, "ÜBERHELM DER PRÜFUNG", 1, 41, 3, 50, 5, 1);
  addItem(db, 900302, "Überwurf des Testers", 16, 42, 2, 50, 5, 1);
  addItem(db, 900303, "Zauberhut", 1, 43, 2, 20, 5, 1);          // "_ber" fits "uber": a decoy
  addItem(db, 900304, "Dal'Test Blade", 13, 44, 4, 63);
  addItem(db, 900305, "50% Off Helm", 1, 45, 1, 5);
  addItem(db, 900306, "Under_score Helm", 1, 46, 1, 5);
  addItem(db, 900307, "Plain Helm", 1, 47, 1, 5);
  addItem(db, 900308, "Grand Helmet of Wrath", 1, 48, 4, 66);
  addItem(db, 900309, "Wrathful Test Girdle", 6, 49, 4, 66);
  addItem(db, 900311, "Back\\slash Test Blade", 13, 51, 1, 5);   // one backslash in the name
  addItem(db, 900312, "Lore`Test Bracers", 9, 52, 1, 5);         // a backtick for the apostrophe
  addItem(db, 900313, "Mar\xC2\xB4Te\xE2\x80\x98st Sash", 6, 53, 1, 5);   // an acute and a left quote
  addItem(db, 900315, "Spür[*?]sinn Band", 9, 54, 1, 5);         // GLOB's signs beside an umlaut
  addItem(db, 900316, "Jäger's Testkappe", 1, 55, 1, 5);         // plain apostrophe, name not ASCII
  addItem(db, 900390, "Mock Signet", 11, 0);                    // a ring: nothing to show
  addItem(db, 900391, nullptr, 1, 50);                           // no name
  addItem(db, 900392, "Lookless Test Cloak", 16, 0);             // no appearance row

  // --- sets.
  addSet(db, 100, "Mock Judgment Armor", kPaladin, 0, 1, 1, 0, 0, 10100, 20);
  addSet(db, 101, "Mock Judgment Armor", kPaladin, 0, 1, 4, 100, 0, 10100, 10);
  addSet(db, 102, "Mock Judgment Armor", kPaladin, 0, 1, 2, 100, 0, 10100, 30);
  addSet(db, 103, "Mock Judgment Armor", kPaladin, 0, 1, 3, 100, 0, 10100, 40);
  addSet(db, 104, "Mock Judgment Armor", kPaladin, kHidden, 1, 2, 100, 0, 10100, 35);
  for (int v = 0; v < 4; ++v) {
    // order index 0 = Normal (set 100), 1 = Raid Finder (101), 2 = Heroic (102), 3 = Mythic (103)
    const int set = 100 + v;
    // The second source comes FIRST in the table: only the flag may decide which is worn.
    if (v == 0) {
      addSetItem(db, set, 9001050, false);
      addSetItem(db, set, 9001040, false);                       // the robe, an alternative chest
      addSetItem(db, set, 9001070, false);                       // feet: no row flagged primary
    }
    // Chest, shoulder, head: the reverse of how a character is dressed. The table promises no
    // order, so pieces() has to make one.
    addSetItem(db, set, 9001030 + v, true);
    addSetItem(db, set, 9001020 + v, true);
    addSetItem(db, set, 9001010 + v, true);
  }
  addSetItem(db, 104, 9001010, true);

  addSet(db, 110, "Ember Gladiator's Plate", kWarrior, kPvp, 2, 5, 0, 11, 120100, 6000);
  addSet(db, 111, "Ember Gladiator's Plate", kWarrior, kPvp, 2, 6, 110, 11, 120100, 6001);
  addSetItem(db, 110, 9002010, true);
  addSetItem(db, 110, 9002020, true);
  addSetItem(db, 111, 9002011, true);
  addSetItem(db, 111, 9002021, true);

  addSet(db, 120, "ÜBERWURF DER PRÜFUNG", 0, 0, 3, 0, 0, 5, 60000, 5);
  addSetItem(db, 120, 9003020, true);
  addSet(db, 121, "Überzug des Testers", 0, 0, 0, 0, 0, 5, 60000, 6);
  addSetItem(db, 121, 9003020, true);
  addSet(db, 122, "Zauberhut-Ensemble", 0, 0, 0, 0, 0, 5, 60000, 7);
  addSetItem(db, 122, 9003030, true);

  addSet(db, 130, "Dal'Test Battlegear", kWarrior, 0, 1, 0, 0, 0, 10100, 30);
  addSetItem(db, 130, 9003040, true);

  addSet(db, 140, "Hidden Fragment", 0, kHidden, 0, 0, 0, 5, 60000, 1);
  addSetItem(db, 140, 9003070, true);
  addSet(db, 141, "", 0, 0, 0, 0, 0, 5, 60000, 2);              // an encrypted row reads like this
  addSetItem(db, 141, 9003070, true);
  addSet(db, 142, "Empty Shell", 0, 0, 0, 0, 0, 5, 60000, 3);
  addSet(db, 143, "Broken Links", 0, 0, 0, 0, 0, 5, 60000, 4);
  addSetItem(db, 143, 7777777, true);                            // no such appearance row

  addSet(db, 150, "100% Pure_Set", 0, 0, 0, 0, 0, 3, 40000, 1);
  addSetItem(db, 150, 9003050, true);

  // Three names for the ranking: starts with the word, a later word starts with it, mid-word.
  // The game's order alone would list them the other way round.
  addSet(db, 160, "Wrath of Testing", kWarrior, 0, 1, 0, 0, 0, 10100, 10);
  addSetItem(db, 160, 9003080, true);
  addSet(db, 161, "Testing Wrathguard", kPaladin, 0, 0, 0, 0, 2, 30000, 1);
  addSetItem(db, 161, 9003090, true);
  addSet(db, 162, "Bewrathed Mail", kSeer, 0, 0, 0, 0, 9, 100000, 1);
  addSetItem(db, 162, 9003090, true);

  // A family three levels deep: 182 hangs off the variant 181, not off the base. The game
  // has a few of these.
  addSet(db, 180, "Tiered Proving Garb", kHunter, 0, 0, 1, 0, 1, 20000, 3);
  addSet(db, 181, "Tiered Proving Garb", kHunter, 0, 0, 2, 180, 1, 20000, 1);
  addSet(db, 182, "Tiered Proving Garb", kHunter, 0, 0, 3, 181, 1, 20000, 2);
  for (int set = 180; set <= 182; ++set)
    addSetItem(db, set, 9003090, true);

  addLegacySet(db, 50, "Legacy Test Regalia", {900101, 900102, 0, 900103});
  addLegacySet(db, 51, "Legacy Dal'Test Kit", {900304});
  addLegacySet(db, 52, "Legacy Nothing", {});
}

// --- helpers over results ---------------------------------------------------------------------

QVector<int> ids(const QVector<catalog::SetHit>& hits)
{
  QVector<int> out;
  for (const catalog::SetHit& h : hits)
    out.push_back(h.id);
  return out;
}

QVector<int> ids(const QVector<catalog::ItemHit>& hits)
{
  QVector<int> out;
  for (const catalog::ItemHit& h : hits)
    out.push_back(h.itemId);
  return out;
}

QVector<int> setIds(Db& db, const char* text, int* total = nullptr)
{
  catalog::Query q;
  q.text = U(text);
  return ids(catalog::findSets(db.runner(), q, total));
}

QVector<int> itemIds(Db& db, const char* text, int* total = nullptr)
{
  catalog::Query q;
  q.text = U(text);
  return ids(catalog::findItems(db.runner(), q, total));
}

template <typename T>
bool has(const QVector<T>& v, const T& x) { return v.contains(x); }

QVector<int> sorted(QVector<int> v)
{
  std::sort(v.begin(), v.end());
  return v;
}

// --- literal(), parseInput() ---------------------------------------------------------------------
void testLiteral()
{
  CHECK(catalog::literal(QStringLiteral("abc")) == QStringLiteral("'abc'"));
  CHECK(catalog::literal(QStringLiteral("Gladiator's")) == QStringLiteral("'Gladiator''s'"));
  CHECK(catalog::literal(QStringLiteral("'; DROP TABLE Item; --"))
        == QStringLiteral("'''; DROP TABLE Item; --'"));
  CHECK(catalog::literal(QString()) == QStringLiteral("''"));
  // A NUL would end the statement in SQLite's C interface, in the middle of an open literal.
  QString nul = QStringLiteral("ab");
  nul.insert(1, QChar(0));
  CHECK(catalog::literal(nul) == QStringLiteral("'ab'"));

  // The proof that matters: whatever goes in comes back out of SQLite unchanged.
  Db db;
  for (const char* s : {"it's", "''", "'; DROP TABLE x; --", "a\"b", "100%", "back\\slash", "ÄÖÜ ß"}) {
    const catalog::Rows r = db.query(QStringLiteral("SELECT ") + catalog::literal(U(s)));
    CHECK(r.size() == 1 && r.first().first() == U(s));
  }
  CHECK(db.errors == 0);
}

void testParseInput()
{
  using catalog::Parsed;
  Parsed p = catalog::parseInput(QStringLiteral("  helm   judgment "));
  CHECK(p.kind == Parsed::Text && p.text == QStringLiteral("helm judgment"));

  p = catalog::parseInput(QStringLiteral(" 16963 "));
  CHECK(p.kind == Parsed::ItemId && p.id == 16963);
  // Too long for an id: text, not an overflowed number.
  CHECK(catalog::parseInput(QStringLiteral("12345678901234")).kind == Parsed::Text);

  p = catalog::parseInput(QStringLiteral("https://www.wowhead.com/de/item=900101/mock-judgment-crown?bonus=1"));
  CHECK(p.kind == Parsed::WowheadItem && p.id == 900101);
  p = catalog::parseInput(QStringLiteral("wowhead.com/item-set=50/legacy"));
  CHECK(p.kind == Parsed::WowheadItemSet && p.id == 50);
  p = catalog::parseInput(QStringLiteral("https://www.wowhead.com/transmog-set=110/ember"));
  CHECK(p.kind == Parsed::WowheadTransmogSet && p.id == 110);
  p = catalog::parseInput(QStringLiteral("HTTPS://WWW.WOWHEAD.COM/ITEM=7"));
  CHECK(p.kind == Parsed::WowheadItem && p.id == 7);
  p = catalog::parseInput(QStringLiteral("item=900101"));
  CHECK(p.kind == Parsed::WowheadItem && p.id == 900101);
  p = catalog::parseInput(QStringLiteral("transmog-set:110"));
  CHECK(p.kind == Parsed::WowheadTransmogSet && p.id == 110);
  // A link far past the cap is still a link.
  p = catalog::parseInput(QStringLiteral("https://www.wowhead.com/de/") + QString(200, QLatin1Char('x'))
                          + QStringLiteral("/item=42"));
  CHECK(p.kind == Parsed::WowheadItem && p.id == 42);

  // Text is capped, and a NUL never survives.
  p = catalog::parseInput(QString(300, QLatin1Char('a')));
  CHECK(p.kind == Parsed::Text && p.text.size() == 80);
  QString nul = QStringLiteral("ab");
  nul.insert(1, QChar(0));
  CHECK(catalog::parseInput(nul).text == QStringLiteral("ab"));
  // Wowhead's own negative set ids name nothing in the game's tables.
  CHECK(catalog::parseInput(QStringLiteral("wowhead.com/item-set=-12")).kind == Parsed::Text);
  CHECK(catalog::parseInput(QString()).kind == Parsed::Text);
}

// --- the sets list ---------------------------------------------------------------------------------
void testSetList(Db& db)
{
  int total = -1;
  const QVector<int> all = setIds(db, "", &total);
  // Base sets only, without the hidden (140), the unnamed (141), the empty (142) and the one
  // whose rows point nowhere (143). Variants (101-104, 111) hang off their base.
  CHECK(all == (QVector<int>() << 110 << 162 << 122 << 121 << 120 << 150 << 161 << 180 << 130
                               << 100 << 160));
  CHECK(total == all.size());

  catalog::Query q;
  const QVector<catalog::SetHit> hits = catalog::findSets(db.runner(), q, nullptr);
  for (const catalog::SetHit& h : hits) {
    CHECK(!h.legacy);
    if (h.id == 100) {
      CHECK(h.name == QStringLiteral("Mock Judgment Armor"));
      CHECK(h.group == QStringLiteral("Proving Vault"));
      CHECK(h.variant == QStringLiteral("Normal"));
      CHECK(h.classMask == kPaladin);
      CHECK(h.variantCount == 4);          // the hidden fifth does not count
      CHECK(h.pieceCount == 4);            // head, shoulder, chest (robe = same slot), feet
      CHECK(h.iconFileId == 5011);         // the PRIMARY head piece's icon
    }
    if (h.id == 110) {
      CHECK(h.variantCount == 2 && h.pieceCount == 2 && h.expansion == 11);
      CHECK(h.variant == QStringLiteral("Gladiator"));
      CHECK(h.iconFileId == 5021);
    }
    if (h.id == 120)
      CHECK(h.variant.isEmpty() && h.variantCount == 1 && h.classMask == 0);
    if (h.id == 180)
      CHECK(h.variantCount == 3);          // its variant, and that variant's variant
  }

  // The limit cuts the list, not the count. (12, not 11: the set whose rows point nowhere is
  // only found out when the page that would show it is filled in, and it is not on this one.)
  q.limit = 3;
  total = -1;
  CHECK(ids(catalog::findSets(db.runner(), q, &total)) == (QVector<int>() << 110 << 162 << 122));
  CHECK(total == 12);
}

void testSetText(Db& db)
{
  // The apostrophe: typed, left out, or the typographic one a web page gives.
  CHECK(setIds(db, "Gladiator's") == (QVector<int>() << 110));
  CHECK(setIds(db, "gladiators") == (QVector<int>() << 110));
  CHECK(setIds(db, "Gladiator\xE2\x80\x99s") == (QVector<int>() << 110));
  CHECK(setIds(db, "dal'test") == (QVector<int>() << 130));
  CHECK(setIds(db, "DALTEST") == (QVector<int>() << 130));

  // Umlauts in either case. "Zauberhut" fits the SQL pattern "_ber" and has to be thrown out
  // by the exact check.
  CHECK(setIds(db, "über") == (QVector<int>() << 121 << 120));
  CHECK(setIds(db, "ÜBER") == (QVector<int>() << 121 << 120));
  CHECK(setIds(db, "prüfung") == (QVector<int>() << 120));
  CHECK(setIds(db, "uberw") == QVector<int>());                  // u is not ü
  CHECK(setIds(db, "uber") == (QVector<int>() << 122));           // ... but it is in "Zauberhut"

  // Words in any order, each of them required; the raid and the variant count as text.
  CHECK(setIds(db, "armor judgment") == (QVector<int>() << 100));
  CHECK(setIds(db, "judgment nonsense") == QVector<int>());
  CHECK(setIds(db, "vault mock") == (QVector<int>() << 100));
  CHECK(setIds(db, "übung") == (QVector<int>() << 120));         // found by its group's name
  CHECK(setIds(db, "ember gladiator") == (QVector<int>() << 110));

  // A class name is a word like any other: built-in German and English, and the client's own.
  CHECK(setIds(db, "wrath krieger") == (QVector<int>() << 160));
  CHECK(setIds(db, "wrath warrior") == (QVector<int>() << 160));
  CHECK(setIds(db, "wrath paladin") == (QVector<int>() << 161));
  CHECK(setIds(db, "seher") == (QVector<int>() << 162));
  CHECK(setIds(db, "wrath mage") == QVector<int>());

  // Prefix hits first, whatever the game's order says: 162 is the newest and comes last.
  CHECK(setIds(db, "wrath") == (QVector<int>() << 160 << 161 << 162));

  // LIKE's wildcards are characters here.
  CHECK(setIds(db, "%") == (QVector<int>() << 150));
  CHECK(setIds(db, "_") == (QVector<int>() << 150));
  CHECK(setIds(db, "100%") == (QVector<int>() << 150));
  CHECK(setIds(db, "pure_set") == (QVector<int>() << 150));
  CHECK(setIds(db, "pure%set") == QVector<int>());
  CHECK(setIds(db, "\\") == QVector<int>());
  // Placeholders of the string builder are characters too.
  CHECK(setIds(db, "%1 %2") == QVector<int>());

  // A quote that tries to leave the literal changes nothing and breaks nothing.
  const int before = db.count("TransmogSet");
  CHECK(setIds(db, "'; DROP TABLE TransmogSet; --") == QVector<int>());
  CHECK(setIds(db, "x' OR '1'='1") == QVector<int>());
  CHECK(setIds(db, "\" OR 1=1 --") == QVector<int>());
  CHECK(db.count("TransmogSet") == before);
}

void testSetFilters(Db& db)
{
  catalog::Query q;
  // ClassMask 0 means every class: those sets belong in each class's list.
  q.classId = 2;
  CHECK(ids(catalog::findSets(db.runner(), q, nullptr))
        == (QVector<int>() << 122 << 121 << 120 << 150 << 161 << 100));
  q.classId = 1;
  CHECK(ids(catalog::findSets(db.runner(), q, nullptr))
        == (QVector<int>() << 110 << 122 << 121 << 120 << 150 << 130 << 160));
  q.classId = 9;                                // nobody's own: only the sets for everyone
  CHECK(ids(catalog::findSets(db.runner(), q, nullptr))
        == (QVector<int>() << 122 << 121 << 120 << 150));

  q = catalog::Query();
  q.pvpOnly = true;
  CHECK(ids(catalog::findSets(db.runner(), q, nullptr)) == (QVector<int>() << 110));

  q = catalog::Query();
  q.expansions << 0 << 11;
  CHECK(ids(catalog::findSets(db.runner(), q, nullptr))
        == (QVector<int>() << 110 << 130 << 100 << 160));
  q.text = QStringLiteral("judgment");
  q.classId = 2;
  CHECK(ids(catalog::findSets(db.runner(), q, nullptr)) == (QVector<int>() << 100));
  q.classId = 1;
  CHECK(ids(catalog::findSets(db.runner(), q, nullptr)) == QVector<int>());
}

void testSetIdsAndLinks(Db& db)
{
  // A number: the set with that id, the sets an item with that id belongs to.
  CHECK(setIds(db, "110") == (QVector<int>() << 110));
  const QVector<int> ofItem = setIds(db, "900101");
  CHECK(ofItem == (QVector<int>() << 103 << 102 << 100 << 101));
  CHECK(setIds(db, "https://www.wowhead.com/item=900201") == (QVector<int>() << 111 << 110));
  // A link to a variant gives that variant, and to a hidden set that set: it was asked for.
  CHECK(setIds(db, "https://www.wowhead.com/transmog-set=103/x") == (QVector<int>() << 103));
  CHECK(setIds(db, "transmog-set=140") == (QVector<int>() << 140));
  CHECK(setIds(db, "transmog-set=424242") == QVector<int>());
  // An item-set link names the old table, even when the wardrobe is there.
  catalog::Query q;
  q.text = QStringLiteral("wowhead.com/item-set=50");
  const QVector<catalog::SetHit> legacy = catalog::findSets(db.runner(), q, nullptr);
  CHECK(legacy.size() == 1 && legacy.first().legacy && legacy.first().id == 50);

  const QVector<catalog::SetHit> sets = catalog::setsContaining(db.runner(), 900105);
  CHECK(ids(sets) == (QVector<int>() << 100));                  // the second source is in Normal only
  CHECK(ids(catalog::setsContaining(db.runner(), 900106)) == QVector<int>());
  CHECK(ids(catalog::setsContaining(db.runner(), 900307)) == QVector<int>());   // hidden set only

  // A set two levels below its base, reached by its id, still knows the size of its family.
  q.text = QStringLiteral("transmog-set=182");
  const QVector<catalog::SetHit> deep = catalog::findSets(db.runner(), q, nullptr);
  CHECK(deep.size() == 1 && deep.first().id == 182 && deep.first().variantCount == 3);
}

void testVariants(Db& db)
{
  // The game's order within a family is rising UiOrder: Raid Finder, Normal, Heroic, Mythic.
  const QVector<catalog::SetHit> v = catalog::variants(db.runner(), 100);
  CHECK(ids(v) == (QVector<int>() << 101 << 100 << 102 << 103));
  if (v.size() == 4) {
    CHECK(v[0].variant == QStringLiteral("Raid Finder"));
    CHECK(v[1].variant == QStringLiteral("Normal"));
    CHECK(v[2].variant == QStringLiteral("Heroic"));
    CHECK(v[3].variant == QStringLiteral("Mythic"));
    CHECK(v[3].variantCount == 4 && v[3].pieceCount == 3);
    CHECK(v[3].iconFileId == 5131);       // the Mythic tint's own icon, not the Normal one
  }
  // Asked with a variant's id, the answer is the same family.
  CHECK(ids(catalog::variants(db.runner(), 103)) == (QVector<int>() << 101 << 100 << 102 << 103));
  CHECK(ids(catalog::variants(db.runner(), 120)) == (QVector<int>() << 120));
  CHECK(catalog::variants(db.runner(), 424242).isEmpty());

  // A variant of a variant is part of the family all the same, whichever member is asked:
  // listed only under its direct parent it could not be reached from the list at all.
  const QVector<int> tiers = QVector<int>() << 181 << 182 << 180;   // UiOrder 1, 2, 3
  CHECK(ids(catalog::variants(db.runner(), 180)) == tiers);
  CHECK(ids(catalog::variants(db.runner(), 181)) == tiers);
  CHECK(ids(catalog::variants(db.runner(), 182)) == tiers);
  for (const catalog::SetHit& h : catalog::variants(db.runner(), 182))
    CHECK(h.variantCount == 3);
}

void testPieces(Db& db)
{
  // Normal: one piece per slot, the flagged one where a slot has two sources, head to foot --
  // the table lists them chest, shoulder, head.
  QVector<catalog::Piece> p = catalog::pieces(db.runner(), 100, false);
  CHECK(p.size() == 4);
  if (p.size() == 4) {
    CHECK(p[0].invType == 1 && p[0].itemId == 900101);   // not 900105, which comes first in the table
    CHECK(p[0].modifierId == 0 && p[0].displayInfoId == 1011 && p[0].iconFileId == 5011);
    CHECK(p[0].name == QStringLiteral("Mock Judgment Crown"));
    CHECK(p[1].invType == 3 && p[1].itemId == 900102);
    CHECK(p[2].invType == 5 && p[2].itemId == 900103);   // the breastplate, not the robe
    CHECK(p[3].invType == 8 && p[3].itemId == 900107);   // no primary flagged: first row wins
  }
  // Mythic: the SAME items, with the modifier that selects the tint.
  p = catalog::pieces(db.runner(), 103, false);
  CHECK(p.size() == 3);
  if (p.size() == 3) {
    CHECK(p[0].itemId == 900101 && p[0].modifierId == 3);
    CHECK(p[0].displayInfoId == 1131 && p[0].iconFileId == 5131);
    CHECK(p[1].itemId == 900102 && p[1].modifierId == 3);
    CHECK(p[2].itemId == 900103 && p[2].modifierId == 3);
  }
  p = catalog::pieces(db.runner(), 111, false);
  CHECK(p.size() == 2 && p[0].modifierId == 160 && p[1].modifierId == 160);
  CHECK(p.size() == 2 && p[0].name == QStringLiteral("Ember Gladiator's Plate Helm"));
  CHECK(catalog::pieces(db.runner(), 142, false).isEmpty());
  CHECK(catalog::pieces(db.runner(), 143, false).isEmpty());
  CHECK(catalog::pieces(db.runner(), 424242, false).isEmpty());

  // ItemSet: table order, gaps skipped, no modifier.
  p = catalog::pieces(db.runner(), 50, true);
  CHECK(p.size() == 3);
  if (p.size() == 3) {
    CHECK(p[0].itemId == 900101 && p[1].itemId == 900102 && p[2].itemId == 900103);
    CHECK(p[0].modifierId == 0 && p[0].invType == 1 && p[0].iconFileId == 5011);
    CHECK(p[2].name == QStringLiteral("Mock Judgment Breastplate"));
  }
  CHECK(catalog::pieces(db.runner(), 52, true).isEmpty());
}

// --- the item list ---------------------------------------------------------------------------------
void testItems(Db& db)
{
  int total = -1;
  const QVector<int> all = itemIds(db, "", &total);
  // By name. Without the ring and without the unnamed item.
  CHECK(all.size() == 24 && total == 24);
  CHECK(!has(all, 900390) && !has(all, 900391));
  CHECK(all.first() == 900305);                 // "50% Off Helm"
  // SQLite compares bytes: every Ü name sorts behind "Zauberhut", capitals before small letters.
  CHECK(all.last() == 900302);

  // Words in any order.
  CHECK(itemIds(db, "helm judgment") == (QVector<int>() << 900105 << 900106));
  // The same two, ranked by the word typed first: "Judgment Replica Helm" now starts with it.
  CHECK(itemIds(db, "judgment helm") == (QVector<int>() << 900106 << 900105));
  CHECK(itemIds(db, "judgment helm crown") == QVector<int>());
  // Prefix first ("Helm of ..."), then a word that starts with it, then the rest by name.
  const QVector<int> helm = itemIds(db, "helm");
  CHECK(helm.size() == 8);
  CHECK(helm.value(0) == 900105);               // Helm of Mock Judgment
  CHECK(helm.last() == 900301);                 // ÜBERHELM: mid-word

  // Apostrophes.
  CHECK(itemIds(db, "gladiator's helm") == (QVector<int>() << 900201));
  CHECK(itemIds(db, "gladiators helm") == (QVector<int>() << 900201));
  CHECK(itemIds(db, "Dal'Test") == (QVector<int>() << 900304));
  CHECK(itemIds(db, "daltest") == (QVector<int>() << 900304));
  // The characters typed -- or stored -- in the apostrophe's place go the same way, on both
  // sides: the name with the backtick is found with it, without it and with an acute.
  CHECK(itemIds(db, "lore`test") == (QVector<int>() << 900312));
  CHECK(itemIds(db, "loretest") == (QVector<int>() << 900312));
  CHECK(itemIds(db, "lore\xC2\xB4test") == (QVector<int>() << 900312));
  CHECK(itemIds(db, "lore'test bracers") == (QVector<int>() << 900312));
  CHECK(itemIds(db, "martest") == (QVector<int>() << 900313));
  CHECK(itemIds(db, "mar'te\xE2\x80\x99st") == (QVector<int>() << 900313));
  // SQL strips a plain-ASCII name the short way and any other name the long way; the plain
  // apostrophe has to go on both.
  CHECK(itemIds(db, "gers testkappe") == (QVector<int>() << 900316));
  CHECK(itemIds(db, "jägers") == (QVector<int>() << 900316));
  CHECK(itemIds(db, "JÄGER'S") == (QVector<int>() << 900316));

  // Umlauts, both cases, with the count taken after the exact check.
  total = -1;
  CHECK(itemIds(db, "über", &total) == (QVector<int>() << 900301 << 900302));
  CHECK(total == 2);
  CHECK(itemIds(db, "ÜBERW") == (QVector<int>() << 900302));
  CHECK(itemIds(db, "prüfung helm") == (QVector<int>() << 900301));   // a word may sit inside one
  CHECK(itemIds(db, "prüfung überhelm") == (QVector<int>() << 900301));
  CHECK(itemIds(db, "prüfung crown") == QVector<int>());
  CHECK(itemIds(db, "uberw") == QVector<int>());                 // u is not ü
  CHECK(itemIds(db, "zauber") == (QVector<int>() << 900303));
  // A word with an umlaut also goes to SQL as a GLOB, and GLOB has signs of its own. Typed
  // next to an umlaut they are characters: found where the name has them, nowhere else.
  CHECK(itemIds(db, "ür[*?]s") == (QVector<int>() << 900315));
  CHECK(itemIds(db, "SPÜR[*?]SINN") == (QVector<int>() << 900315));
  CHECK(itemIds(db, "ü*") == QVector<int>());
  CHECK(itemIds(db, "ü?") == QVector<int>());
  CHECK(itemIds(db, "ü[") == QVector<int>());
  CHECK(itemIds(db, "[ü]") == QVector<int>());
  // A character SQL cannot spell out at all (outside the BMP) is "any one character" there:
  // "Zauberhut" and both Ü names fit "?ber", and only the exact check throws them out.
  CHECK(itemIds(db, "\xF0\x9F\x98\x80" "ber") == QVector<int>());

  // Wildcards and quotes are characters.
  CHECK(itemIds(db, "%") == (QVector<int>() << 900305));
  CHECK(itemIds(db, "_") == (QVector<int>() << 900306));
  CHECK(itemIds(db, "50% off") == (QVector<int>() << 900305));
  CHECK(itemIds(db, "%1") == QVector<int>());
  // So is the escape character. Left unescaped, a lone backslash turns the pattern's closing
  // "%" into a literal one, and a backslash before "_" means "a backslash, then anything".
  CHECK(itemIds(db, "\\") == (QVector<int>() << 900311));
  CHECK(itemIds(db, "back\\slash") == (QVector<int>() << 900311));
  CHECK(itemIds(db, "\\_") == QVector<int>());
  CHECK(itemIds(db, "\\%") == QVector<int>());
  const int before = db.count("Item");
  CHECK(itemIds(db, "'; DROP TABLE Item; --") == QVector<int>());
  CHECK(itemIds(db, "helm' OR '1'='1") == QVector<int>());
  CHECK(itemIds(db, "ü'; DROP TABLE Item; --") == QVector<int>());   // the C++-checked path too
  CHECK(db.count("Item") == before);

  // Ids and links.
  CHECK(itemIds(db, "900304") == (QVector<int>() << 900304));
  CHECK(itemIds(db, "https://www.wowhead.com/de/item=900101/x") == (QVector<int>() << 900101));
  CHECK(itemIds(db, "50") == (QVector<int>() << 900305));        // a number inside a name still counts
  CHECK(itemIds(db, "900390") == QVector<int>());                // the ring stays out
  // A set link lists what the set is made of.
  CHECK(itemIds(db, "transmog-set=111") == (QVector<int>() << 900201 << 900202));
  CHECK(itemIds(db, "item-set=50").size() == 3);
}

void testItemFilters(Db& db)
{
  catalog::Query q;
  q.slotTypes << 16;
  CHECK(ids(catalog::findItems(db.runner(), q, nullptr)) == (QVector<int>() << 900392 << 900302));
  q = catalog::Query();
  q.slotTypes << 5 << 20;
  CHECK(ids(catalog::findItems(db.runner(), q, nullptr)) == (QVector<int>() << 900103 << 900104));
  q = catalog::Query();
  q.qualities << 3;
  CHECK(ids(catalog::findItems(db.runner(), q, nullptr)) == (QVector<int>() << 900106 << 900301));
  q = catalog::Query();
  q.armor << 1;                                 // cloth
  CHECK(ids(catalog::findItems(db.runner(), q, nullptr)).size() == 3);
  q = catalog::Query();
  q.expansions << 11;
  CHECK(ids(catalog::findItems(db.runner(), q, nullptr)) == (QVector<int>() << 900201 << 900202));
  q.text = QStringLiteral("helm");
  int total = -1;
  CHECK(ids(catalog::findItems(db.runner(), q, &total)) == (QVector<int>() << 900201));
  CHECK(total == 1);

  // The limit cuts the list and leaves the count.
  q = catalog::Query();
  q.limit = 2;
  total = -1;
  CHECK(catalog::findItems(db.runner(), q, &total).size() == 2);
  CHECK(total == 24);
}

void testLooks(Db& db)
{
  catalog::Query q;
  q.text = QStringLiteral("judgment");
  QVector<catalog::ItemHit> hits = catalog::findItems(db.runner(), q, nullptr);
  CHECK(hits.size() == 7);
  for (const catalog::ItemHit& h : hits) {
    if (h.itemId == 900101) {
      // Three helmets share appearance 11.
      CHECK(h.sameLookCount == 3 && h.iconFileId == 5011);
      CHECK(h.quality == 4 && h.itemLevel == 76 && h.invType == 1);
      CHECK(h.name == QStringLiteral("Mock Judgment Crown"));
    }
    if (h.itemId == 900102)
      CHECK(h.sameLookCount == 1 && h.iconFileId == 5012);
  }
  // The icon is the DEFAULT look's (lowest order index), also when that look is a modified one.
  q.text = QStringLiteral("ember helm");
  hits = catalog::findItems(db.runner(), q, nullptr);
  CHECK(hits.size() == 1 && hits.first().iconFileId == 5021);
  // No appearance row: listed, without icon, alone with its look.
  q.text = QStringLiteral("lookless");
  hits = catalog::findItems(db.runner(), q, nullptr);
  CHECK(hits.size() == 1 && hits.first().iconFileId == 0 && hits.first().sameLookCount == 1);

  // One row per look: the three helmets collapse into the one with the lowest id.
  q = catalog::Query();
  q.text = QStringLiteral("judgment");
  q.groupLooks = true;
  int total = -1;
  hits = catalog::findItems(db.runner(), q, &total);
  CHECK(ids(hits) == (QVector<int>() << 900103 << 900101 << 900107 << 900104 << 900102));
  CHECK(total == 5);
  for (const catalog::ItemHit& h : hits)
    if (h.itemId == 900101)
      CHECK(h.sameLookCount == 3 && h.name == QStringLiteral("Mock Judgment Crown"));
  // The same through the C++-checked path.
  addItem(db, 900310, "Überwurf des Prüfers", 16, 42);
  q.text = U("überwurf");
  total = -1;
  hits = catalog::findItems(db.runner(), q, &total);
  CHECK(ids(hits) == (QVector<int>() << 900302) && total == 1);   // the lower id, as in SQL
  q.groupLooks = false;
  CHECK(catalog::findItems(db.runner(), q, &total).size() == 2 && total == 2);
  db.query(QStringLiteral("DELETE FROM Item WHERE ID = 900310"));
  db.query(QStringLiteral("DELETE FROM ItemSparse WHERE ID = 900310"));
  db.query(QStringLiteral("DELETE FROM ItemModifiedAppearance WHERE ItemID = 900310"));

  // The list behind "Gleiches Aussehen (3)".
  hits = catalog::sameLook(db.runner(), 900106);
  CHECK(ids(hits) == (QVector<int>() << 900105 << 900106 << 900101));
  CHECK(hits.size() == 3 && hits.first().sameLookCount == 3);
  CHECK(catalog::sameLook(db.runner(), 900392).isEmpty());
  CHECK(catalog::sameLook(db.runner(), 424242).isEmpty());
}

// --- a table too big to check row by row -----------------------------------------------------------
void testManyRows()
{
  // The catalogue confirms an umlaut search in C++, on at most 20,000 candidate rows. Here
  // are 25,000 names that fit the patterns such a search is turned into -- "_" for a lone
  // "ü", "h_" for "hü", "_b" for "üb" -- and that all sort in front of the two real hits.
  // SQL therefore has to narrow by the letter itself, or the hits are never looked at.
  Db db;
  createItemTables(db, true);
  db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 25000)"
          " INSERT INTO Item SELECT 700000 + i, 4, 4, 10, 0 FROM n");
  db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 25000)"
          " INSERT INTO ItemSparse SELECT 700000 + i, 'Hobelbank Nummer ' || i, 0, 2, 10 FROM n");
  addItem(db, 900302, "Überwurf des Testers", 16, 42);
  addItem(db, 900314, "Zauberhüte", 1, 43);
  CHECK(db.count("ItemSparse") == 25002);

  int total = -1;
  CHECK(sorted(itemIds(db, "ü", &total)) == (QVector<int>() << 900302 << 900314));
  CHECK(total == 2);
  CHECK(sorted(itemIds(db, "Ü")) == (QVector<int>() << 900302 << 900314));
  CHECK(itemIds(db, "hü") == (QVector<int>() << 900314));
  CHECK(itemIds(db, "üb") == (QVector<int>() << 900302));
  CHECK(itemIds(db, "ÜB") == (QVector<int>() << 900302));
  CHECK(itemIds(db, "hobel ü") == QVector<int>());
  // The plain words still see the whole table.
  total = -1;
  CHECK(itemIds(db, "hobelbank", &total).size() == 500 && total == 25000);
  CHECK(db.errors == 0);
  if (db.errors != 0)
    std::printf("  %s\n", db.lastError.toUtf8().constData());
}

// --- without the wardrobe tables ---------------------------------------------------------------------
void testFallback()
{
  // A cache built from the 9.2 or 10.x definitions: no wardrobe tables, no icon column, and an
  // ItemSparse that holds the names and nothing else the item list would like to show.
  Db db;
  createItemTables(db, false, true);
  addOldItem(db, 900101, "Mock Judgment Crown", 1, 11);
  addOldItem(db, 900102, "Mock Judgment Spaulders", 3, 12);
  addOldItem(db, 900103, "Mock Judgment Breastplate", 5, 13);
  addOldItem(db, 900304, "Dal'Test Blade", 13, 44);
  addLegacySet(db, 50, "Legacy Test Regalia", {900101, 900102, 0, 900103});
  addLegacySet(db, 51, "Legacy Dal'Test Kit", {900304});
  addLegacySet(db, 52, "Legacy Nothing", {});
  addLegacySet(db, 53, "ÜBER-Kit", {900304});

  CHECK(!catalog::hasTransmogTables(db.runner()));

  catalog::Query q;
  int total = -1;
  QVector<catalog::SetHit> hits = catalog::findSets(db.runner(), q, &total);
  CHECK(ids(hits) == (QVector<int>() << 51 << 50 << 53));       // by name; the empty set is dropped
  CHECK(total == 3);
  for (const catalog::SetHit& h : hits) {
    CHECK(h.legacy && h.variantCount == 1 && h.iconFileId == 0);
    if (h.id == 50)
      CHECK(h.pieceCount == 3 && h.name == QStringLiteral("Legacy Test Regalia"));
  }
  CHECK(setIds(db, "dal'test") == (QVector<int>() << 51));
  CHECK(setIds(db, "daltest kit") == (QVector<int>() << 51));
  CHECK(setIds(db, "über") == (QVector<int>() << 53));
  CHECK(setIds(db, "regalia legacy") == (QVector<int>() << 50));
  CHECK(setIds(db, "50") == (QVector<int>() << 50));
  CHECK(setIds(db, "900304") == (QVector<int>() << 51 << 53));
  CHECK(setIds(db, "wowhead.com/item=900102") == (QVector<int>() << 50));
  CHECK(setIds(db, "transmog-set=100") == QVector<int>());
  // 0 is what an unused slot holds, not an item: every set has one, and none is "the set
  // of item 0".
  CHECK(setIds(db, "0") == QVector<int>());
  CHECK(setIds(db, "item=0") == QVector<int>());
  CHECK(catalog::setsContaining(db.runner(), 0).isEmpty());
  CHECK(setIds(db, "'; DROP TABLE ItemSet; --") == QVector<int>());
  CHECK(db.count("ItemSet") == 4);

  CHECK(catalog::variants(db.runner(), 50).isEmpty());
  CHECK(catalog::pieces(db.runner(), 50, false).isEmpty());      // not a wardrobe set here
  const QVector<catalog::Piece> p = catalog::pieces(db.runner(), 50, true);
  CHECK(p.size() == 3);
  if (p.size() == 3) {
    CHECK(p[0].itemId == 900101 && p[0].displayInfoId == 1011 && p[0].iconFileId == 0);
    CHECK(p[2].itemId == 900103 && p[2].invType == 5);
  }
  CHECK(ids(catalog::setsContaining(db.runner(), 900101)) == (QVector<int>() << 50));

  // Items still list, just without pictures -- and without quality and level, which this
  // ItemSparse does not have. Naming the missing columns would fail every item query.
  QVector<catalog::ItemHit> items = catalog::findItems(db.runner(), q, &total);
  CHECK(items.size() == 4 && total == 4);
  for (const catalog::ItemHit& h : items) {
    CHECK(h.iconFileId == 0 && h.sameLookCount == 1);
    // -1, not 0: 0 is the quality "poor", and every name would be drawn in its grey.
    CHECK(h.quality == -1 && h.itemLevel == 0 && h.invType != 0);
  }
  CHECK(itemIds(db, "judgment crown") == (QVector<int>() << 900101));
  CHECK(itemIds(db, "900304") == (QVector<int>() << 900304));
  // A filter on a column that is not there cannot narrow; it must not empty the list either.
  catalog::Query narrow;
  narrow.qualities << 4;
  narrow.expansions << 0;
  narrow.slotTypes << 1;
  items = catalog::findItems(db.runner(), narrow, &total);
  CHECK(ids(items) == (QVector<int>() << 900101) && total == 1);   // the slot filter still works
  CHECK(ids(catalog::sameLook(db.runner(), 900102)) == (QVector<int>() << 900102));

  // The promise that keeps the engine's log clean: no statement failed on the way.
  CHECK(db.errors == 0);
  if (db.errors != 0)
    std::printf("  %s\n", db.lastError.toUtf8().constData());

  // Tables that exist but are empty -- a DB2 that could not be read -- count as absent.
  Db hollow;
  createItemTables(hollow, true);
  createWardrobeTables(hollow);
  addLegacySet(hollow, 51, "Legacy Kit", {900304});
  CHECK(!catalog::hasTransmogTables(hollow.runner()));
  hits = catalog::findSets(hollow.runner(), q, nullptr);
  CHECK(hits.size() == 1 && hits.first().legacy);
  CHECK(hollow.errors == 0);

  // No runner at all: empty answers, no crash.
  CHECK(catalog::findSets(catalog::Runner(), q, &total).isEmpty() && total == 0);
  CHECK(catalog::findItems(catalog::Runner(), q, &total).isEmpty() && total == 0);
  CHECK(catalog::pieces(catalog::Runner(), 1, false).isEmpty());
  CHECK(!catalog::hasTransmogTables(catalog::Runner()));
}

}  // namespace

int main()
{
  testLiteral();
  testParseInput();

  Db db;
  fill(db);
  CHECK(catalog::hasTransmogTables(db.runner()));
  testSetList(db);
  testSetText(db);
  testSetFilters(db);
  testSetIdsAndLinks(db);
  testVariants(db);
  testPieces(db);
  testItems(db);
  testItemFilters(db);
  testLooks(db);
  // Nothing the catalogue sent failed to run -- not the quotes, not the wildcards, not a probe.
  CHECK(db.errors == 0);
  if (db.errors != 0)
    std::printf("  %s\n", db.lastError.toUtf8().constData());

  testManyRows();
  testFallback();

  if (failures == 0)
    std::printf("catalogtest: all checks passed\n");
  else
    std::printf("catalogtest: %d check(s) FAILED\n", failures);
  return failures;
}
