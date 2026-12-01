#ifndef DATABASE_H
#define DATABASE_H

// Combined the previous 5 various "db" files into one.
// trying to cut down on excess files.
// Also instead of declaring the db objects inside various classes
// may aswell declare them as globals since pretty much most the
// different objects need to access them at one point or another.

// STL
#include <cstddef>
#include <vector>
#include <map>


#include <QString>

// wmv database
class ItemDatabase;
struct NPCRecord;

#ifdef _WIN32
#    ifdef BUILDING_WOW_DLL
#        define _DATABASE_API_ __declspec(dllexport)
#    else
#        define _DATABASE_API_ __declspec(dllimport)
#    endif
#else
#    define _DATABASE_API_
#endif

class ItemDatabase;

_DATABASE_API_ extern ItemDatabase items;
_DATABASE_API_ extern std::vector<NPCRecord> npcs;

// ==============================================

// -----------------------------------
// Item Stuff
// -----------------------------------

struct _DATABASE_API_ ItemRecord {
  QString name;
  int id, itemclass, subclass, type, model, sheath, quality;

  ItemRecord(const std::vector<QString> &);
  ItemRecord():id(0), itemclass(-1), subclass(-1), type(0), model(0), sheath(0), quality(0)
  {}

  int slot();
};

class _DATABASE_API_ ItemDatabase {
public:
  ItemDatabase();

  // Meant to be append-only: filled once at startup with push_back, never edited in place.
  std::vector<ItemRecord> items;
  // Item id -> index into `items`. Maintained by getById(), which indexes whatever has been
  // appended since its last call; nothing else needs to write it.
  std::map<int, int> itemLookup;

  // The record with this id (the first one, should an id occur twice), or items[0], the
  // "None" entry, when there is none.
  // A list that was shortened or cleared and refilled, and a map changed by other code, are
  // noticed and indexed afresh. The one thing not noticed is the id of an already indexed
  // record being changed in place: the record is then not found under its new id until some
  // other change triggers a fresh index. Clear itemLookup after such an edit.
  const ItemRecord& getById(int id);

private:
  // What getById() left behind on its last call, to tell whether list and map are still the
  // ones it indexed: the number of leading entries of `items` that are in itemLookup, the id
  // of the last of them, and the size of the map.
  std::size_t indexed_ = 0;
  std::size_t mapped_ = 0;
  int tailId_ = 0;
};

// ============/////////////////=================/////////////////


// ------------------------------
// NPC Stuff
// -------------------------------
struct _DATABASE_API_ NPCRecord
{
  QString name;
  int id, model, type;

  NPCRecord(QString line);
  NPCRecord(const std::vector<QString> &);
  NPCRecord(): id(0), model(0), type(0) {}
  NPCRecord(const NPCRecord &r): name(r.name), id(r.id), model(r.model), type(r.type) {}

};
#endif

