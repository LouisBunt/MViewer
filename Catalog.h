#ifndef CATALOG_H
#define CATALOG_H

// The catalogue: what a line typed into the item browser MEANS, turned into queries against
// the game database -- and the part of the answer SQL cannot give.
//
// It exists apart from the browser for two reasons. The search used to live inside a widget,
// where nothing could test it, and it was wrong in ways nobody saw: an apostrophe was replaced
// by a space, so "Gladiator's" and "Dal'Rend" (four names in ten carry one) never matched;
// SQLite's LIKE folds ASCII only, so "über" missed "ÜBER"; and the Sets list read ItemSet, the
// set-BONUS table, which knows no class, no expansion, no raid and no difficulty. The sets a
// player knows from the wardrobe are TransmogSet rows, and their Heroic or Elite tints are the
// same items with a different appearance modifier.
//
// Nothing here includes the engine. Every query goes through a Runner the caller supplies
// (the application wraps GAMEDATABASE.sqlQuery, the tests wrap the in-tree sqlite3.c), so the
// whole unit is Qt Core and runs anywhere.
//
// Text reaches SQL only through literal(): there is no bind interface on the engine's query
// call, so the quoting has to be right here, once.

#include <functional>

#include <QString>
#include <QStringList>
#include <QVector>

namespace catalog {

// One result row per entry, one string per column -- the shape sqlite3_exec hands out. A
// failed statement is an empty Rows; the catalogue never needs to tell the two apart, because
// it asks sqlite_master before it touches a table that may not exist.
using Rows = QVector<QStringList>;
using Runner = std::function<Rows(const QString& sql)>;

// Every statement the catalogue issues starts with a comment of the form
//   /* catalog:<name> */
// so a line in the engine's slow-query log says which query it was, and a stub runner in a
// test can answer by name instead of by guessing at the SQL text.

// `s` as a complete SQL string literal, enclosing quotes included: quotes doubled, NUL removed
// (SQLite's C interface would end the statement there).
QString literal(const QString& s);

struct Query {
  QString text;                  // the search box, as typed; see parseInput()
  int classId = 0;               // ChrClasses.ID, 0 = any. Sets only: items carry no class here.
  // ExpansionID values, empty = any. For items this and `qualities` filter on ItemSparse
  // columns the older game definitions do not have; there they are left out of the query.
  QVector<int> expansions;
  // Item.InventoryType values, empty = every slot that carries an appearance. The plan calls
  // this field `slots`, which cannot compile: Qt defines `slots` as a macro.
  QVector<int> slotTypes;
  QVector<int> qualities;        // ItemSparse.OverallQualityID, empty = any
  QVector<int> armor;            // Item.SubclassID of armour (1 cloth .. 4 plate), empty = any
  bool pvpOnly = false;          // sets only: TransmogSet.Flags & 0x10
  bool groupLooks = false;       // items only: one row per appearance instead of one per item
  int limit = 500;
};

struct SetHit {
  int id = 0;                    // TransmogSet.ID, or ItemSet.ID when legacy
  bool legacy = false;           // true: an ItemSet row (no class, no variants, no tint)
  QString name;
  QString group;                 // the raid or season, e.g. "Saison 2 von Midnight"
  QString variant;               // "Heroisch", "Elite", a colour ... may be empty
  int classMask = 0;             // bit (ChrClasses.ID - 1); 0 = every class
  int expansion = 0;
  int variantCount = 0;          // sets in this one's family, itself included (1 = no choice)
  int pieceCount = 0;            // slots it fills
  int iconFileId = 0;            // its head piece's icon, or the next best; 0 = none
};

struct Piece {
  int invType = 0;               // Item.InventoryType
  int itemId = 0;
  int modifierId = 0;            // ItemAppearanceModifierID: what makes Mythic differ from Normal
  int displayInfoId = 0;
  int iconFileId = 0;
  QString name;
};

struct ItemHit {
  int itemId = 0;
  QString name;
  int quality = 0;               // ItemSparse.OverallQualityID; -1 where the cache does not hold it
  int itemLevel = 0;             // 0 where the cache does not hold it
  int invType = 0;
  int iconFileId = 0;
  int sameLookCount = 0;         // items sharing this one's appearance, itself included
};

struct Parsed {
  enum Kind { Text, ItemId, WowheadItem, WowheadItemSet, WowheadTransmogSet };
  Kind kind = Text;
  int id = 0;
  QString text;                  // trimmed, inner whitespace collapsed, capped at 80 characters
};

// Sorts out what was typed or pasted: only digits is an item id, a Wowhead link (or the bare
// "item=16963" out of one) names an item, an item set or a transmog set, anything else is text.
// Purely local -- nothing is fetched, so the host is not what makes a link trustworthy here.
Parsed parseInput(const QString& input);

// True when the wardrobe tables are in the cache AND hold rows. The older game definitions
// (9.2, 10.x) do not declare them, and a table whose load failed exists but is empty; in both
// cases the set functions fall back to ItemSet.
bool hasTransmogTables(const Runner& run);

// The sets list. Base sets only -- the variants of one hang off it, see variants(). Hidden,
// unnamed and empty sets are left out. Words are AND-ed in any order and may hit the name, the
// raid or season, the variant label or a class ("zorn krieger"); prefix hits come first, then
// the game's own order (newest first). `total` receives the number of hits before `limit`.
// An id or a link is answered directly: the set itself, or the sets an item belongs to.
// Without the wardrobe tables the rows come from ItemSet, marked legacy.
QVector<SetHit> findSets(const Runner& run, const Query& query, int* total);

// The family of a set in the game's order (UiOrder): the base and everything under it, also
// the few sets that hang off a variant instead of the base. Accepts the id of any member.
// Empty when the wardrobe tables are missing.
QVector<SetHit> variants(const Runner& run, int baseSetId);

// What to put on, head to foot: one piece per slot (the set's primary source item, the others
// are alternative drops of the same look) with the modifier that gives this variant its tint.
// legacy reads ItemSet.ItemID1..17 instead, in table order and with modifier 0.
QVector<Piece> pieces(const Runner& run, int setId, bool legacy);

// The item list, same text rules as the sets. Prefix hits first, then by name. The 9.2 and
// 10.x definitions give ItemSparse no quality and no level; see ItemHit for how that reads.
QVector<ItemHit> findItems(const Runner& run, const Query& query, int* total);

// Reverse lookup for "Ganzes Set anlegen": every visible set (variants included) that lists
// this item as a source, newest first.
QVector<SetHit> setsContaining(const Runner& run, int itemId);

// Not in the 2.0 plan's interface; added because "Gleiches Aussehen (n)" needs the list that
// ItemHit::sameLookCount counts. Every named, wearable item with the look `itemId` has by default.
QVector<ItemHit> sameLook(const Runner& run, int itemId, int limit = 500);

}  // namespace catalog

#endif  // CATALOG_H
