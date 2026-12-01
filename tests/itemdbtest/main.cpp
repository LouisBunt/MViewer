// Tests for ItemDatabase::getById (engine/Source/games/wow/database.cpp): the id -> index map
// that replaced a linear scan of the whole item list must give the scan's answers in every
// situation the scan handled -- unknown ids, an id that occurs twice, records appended after
// the first lookup, a list that was emptied and refilled, a map somebody else wrote into --
// because every equip and every set piece goes through it.
//
// Hand-built records only. No game data, no engine build: database.cpp and Qt5Core.
//
//   itemdbtest
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <vector>

#include <QString>

#include "database.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                \
      failures++;                                                                \
    }                                                                            \
  } while (0)

// id, name, inventory type, class, subclass, sheath, quality -- the column order ItemRecord reads.
ItemRecord record(int id, const char * name, int type = 1)
{
  std::vector<QString> vals;
  vals.push_back(QString::number(id));
  vals.push_back(QString::fromLatin1(name));
  vals.push_back(QString::number(type));
  vals.push_back(QStringLiteral("4"));
  vals.push_back(QStringLiteral("1"));
  vals.push_back(QStringLiteral("0"));
  vals.push_back(QStringLiteral("3"));
  return ItemRecord(vals);
}

// What getById did before the map: first match, else the "None" entry.
const ItemRecord & scan(ItemDatabase & db, int id)
{
  for (size_t i = 0; i < db.items.size(); i++)
    if (db.items[i].id == id)
      return db.items[i];
  return db.items[0];
}

// Deterministic, so a failure reproduces.
uint32_t nextRandom(uint32_t & state)
{
  state = state * 1664525u + 1013904223u;
  return state >> 8;
}

void emptyDatabase()
{
  ItemDatabase db;
  CHECK(db.items.size() == 1);                      // the "None" entry the constructor adds
  CHECK(&db.getById(16963) == &db.items[0]);
  CHECK(&db.getById(-1) == &db.items[0]);
  CHECK(&db.getById(0) == &db.items[0]);            // "None" itself has id 0
  CHECK(db.getById(0).name == QStringLiteral("---- None ----"));
}

void findsWhatWasAppended()
{
  ItemDatabase db;
  db.items.push_back(record(16963, "Helm of Wrath"));
  db.items.push_back(record(270811, "Venomous Gladiator's Plate Helm"));
  db.items.push_back(record(17, "Martin Fury", 4));

  CHECK(&db.getById(16963) == &db.items[1]);
  CHECK(&db.getById(270811) == &db.items[2]);
  CHECK(&db.getById(17) == &db.items[3]);
  CHECK(db.getById(270811).name == QStringLiteral("Venomous Gladiator's Plate Helm"));
  CHECK(db.getById(17).type == 4);
  CHECK(&db.getById(16964) == &db.items[0]);        // a neighbour that does not exist

  // The public map is index-into-items, as its name always promised.
  CHECK(db.itemLookup.count(270811) == 1);
  CHECK(db.itemLookup[270811] == 2);
}

// Nothing forces the item list to be complete before the first lookup: the map has to catch
// up with whatever was appended in between.
void appendedAfterTheFirstLookup()
{
  ItemDatabase db;
  db.items.push_back(record(100, "first"));
  CHECK(&db.getById(100) == &db.items[1]);
  CHECK(&db.getById(200) == &db.items[0]);          // not there yet

  db.items.reserve(64);                             // no reallocation between the two checks below
  db.items.push_back(record(200, "second"));
  db.items.push_back(record(300, "third"));
  CHECK(&db.getById(200) == &db.items[2]);
  CHECK(&db.getById(300) == &db.items[3]);
  CHECK(&db.getById(100) == &db.items[1]);
}

void firstOfADuplicateWins()
{
  ItemDatabase db;
  db.items.push_back(record(5, "earlier"));
  db.items.push_back(record(6, "between"));
  db.items.push_back(record(5, "later"));
  CHECK(&db.getById(5) == &db.items[1]);
  CHECK(db.getById(5).name == QStringLiteral("earlier"));

  // Also when the second one arrives after the id was already looked up.
  db.items.reserve(64);
  db.items.push_back(record(6, "later still"));
  CHECK(&db.getById(6) == &db.items[2]);

  // And an id-0 record never displaces "None".
  db.items.push_back(record(0, "zero"));
  CHECK(&db.getById(0) == &db.items[0]);
}

// Not expected in the application, but an index that outlives its record would read past the
// end of the vector.
void survivesAShrunkList()
{
  ItemDatabase db;
  for (int i = 1; i <= 10; i++)
    db.items.push_back(record(1000 + i, "x"));
  CHECK(&db.getById(1010) == &db.items[10]);

  db.items.resize(3);                               // "None", 1001, 1002
  CHECK(&db.getById(1010) == &db.items[0]);
  CHECK(&db.getById(1002) == &db.items[2]);

  db.items.push_back(record(1010, "back again"));
  CHECK(&db.getById(1010) == &db.items[3]);
}

// The list is public, so it can be emptied and filled again without a lookup in between. If
// the new list is the longer one, comparing sizes does not show that anything happened, and
// the old index would then answer for records that are gone.
void refilledWithoutALookupInBetween()
{
  ItemDatabase db;
  for (int i = 1; i <= 5; i++)
    db.items.push_back(record(100 + i, "old"));
  CHECK(&db.getById(103) == &db.items[3]);          // indexes "None" and 101..105

  db.items.resize(1);                               // back to "None" ...
  for (int i = 1; i <= 8; i++)
    db.items.push_back(record(200 + i, "new"));     // ... and longer than before
  CHECK(&db.getById(203) == &db.items[3]);          // was: "None", the index knew only 10x
  CHECK(db.getById(203).name == QStringLiteral("new"));
  CHECK(&db.getById(103) == &db.items[0]);          // was: the record with id 203
  CHECK(&db.getById(208) == &db.items[8]);

  // The same with a new list of exactly the old length.
  ItemDatabase same;
  for (int i = 1; i <= 5; i++)
    same.items.push_back(record(100 + i, "old"));
  CHECK(&same.getById(105) == &same.items[5]);
  same.items.resize(1);
  for (int i = 1; i <= 5; i++)
    same.items.push_back(record(300 + i, "new"));
  CHECK(&same.getById(301) == &same.items[1]);
  CHECK(&same.getById(101) == &same.items[0]);
}

// The map is public as well. Whatever other code leaves in it must not be able to make
// getById return a different item, miss one that exists, or read outside the vector.
void mapWrittenByOtherCode()
{
  {
    ItemDatabase db;                                // planted before the first lookup
    db.items.push_back(record(5, "five"));
    db.itemLookup[5] = 99;                          // far past the end
    db.itemLookup[7] = 1;                           // an id nobody has, pointing at a real record
    CHECK(&db.getById(5) == &db.items[1]);
    CHECK(&db.getById(7) == &db.items[0]);
  }
  {
    ItemDatabase db;                                // overwritten after it was indexed
    db.items.push_back(record(5, "five"));
    db.items.push_back(record(6, "six"));
    CHECK(&db.getById(5) == &db.items[1]);
    db.itemLookup[5] = 2;                           // in range, but the wrong record
    CHECK(&db.getById(5) == &db.items[1]);
    db.itemLookup[6] = -4;                          // not an index at all
    CHECK(&db.getById(6) == &db.items[2]);
    db.itemLookup[6] = 2000000;
    CHECK(&db.getById(6) == &db.items[2]);
  }
  {
    ItemDatabase db;                                // emptied, e.g. to force a fresh index
    db.items.push_back(record(5, "five"));
    db.items.push_back(record(6, "six"));
    CHECK(&db.getById(6) == &db.items[2]);
    db.itemLookup.clear();
    CHECK(&db.getById(5) == &db.items[1]);
    CHECK(&db.getById(6) == &db.items[2]);
  }
}

// An id changed in place: the old id must stop answering with that record, and from then on
// the new id finds it.
void idEditedInPlace()
{
  ItemDatabase db;
  db.items.push_back(record(5, "five"));
  db.items.push_back(record(8, "eight"));
  CHECK(&db.getById(5) == &db.items[1]);
  db.items[1].id = 6;
  CHECK(&db.getById(5) == &db.items[0]);            // was: the record that now has id 6
  CHECK(&db.getById(6) == &db.items[1]);
  CHECK(&db.getById(8) == &db.items[2]);
}

void sameAnswersAsTheScan()
{
  ItemDatabase db;
  uint32_t state = 20260101u;
  for (int i = 0; i < 4000; i++)
    db.items.push_back(record(static_cast<int>(nextRandom(state) % 6000u), "r"));   // plenty of duplicates

  int differing = 0;
  for (int i = 0; i < 20000; i++)
  {
    const int id = static_cast<int>(nextRandom(state) % 7000u) - 500;                // misses and negatives too
    if (&db.getById(id) != &scan(db, id))
      differing++;
    if (i == 10000)                                  // grow in the middle of the run
    {
      db.items.reserve(db.items.size() + 2000);
      for (int k = 0; k < 2000; k++)
        db.items.push_back(record(static_cast<int>(nextRandom(state) % 7000u), "late"));
    }
  }
  CHECK(differing == 0);
}

// The point of the map. A scan needs about 100k x 100k / 2 comparisons for this and takes many
// seconds even optimised; the map needs well under one. The bound is generous on purpose.
void staysFastOnAFullItemList()
{
  ItemDatabase db;
  const int count = 100000;
  db.items.reserve(static_cast<size_t>(count) + 1);
  for (int i = 1; i <= count; i++)
    db.items.push_back(record(i * 3, "bulk"));

  const auto start = std::chrono::steady_clock::now();
  long long found = 0;
  for (int i = 1; i <= count; i++)
    found += db.getById(i * 3).id == i * 3 ? 1 : 0;
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::printf("100000 lookups in 100000 records: %.3f s\n", seconds);
  CHECK(found == count);
  CHECK(seconds < 3.0);
}

}  // namespace

int main()
{
  emptyDatabase();
  findsWhatWasAppended();
  appendedAfterTheFirstLookup();
  firstOfADuplicateWins();
  survivesAShrunkList();
  refilledWithoutALookupInBetween();
  mapWrittenByOtherCode();
  idEditedInPlace();
  sameAnswersAsTheScan();
  staysFastOnAFullItemList();

  std::printf("%s (%d failing checks)\n", failures ? "FAILED" : "ok", failures);
  return failures;
}
