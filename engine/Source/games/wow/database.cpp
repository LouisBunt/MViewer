#include "database.h"

#include <cstddef>
#include <utility>

#include <QMutex>
#include <QMutexLocker>

#include "wow_enums.h"
#include "logger/Logger.h"


_DATABASE_API_ ItemDatabase    items;
_DATABASE_API_ std::vector<NPCRecord> npcs;


// --
// ITEMDB.H
//

////////////////////
ItemRecord::ItemRecord(const std::vector<QString> & vals)
  : id(0), itemclass(0), subclass(0), type(0), model(0), sheath(0), quality(0)
{
  if(vals.size() < 6)
      return;

  id = vals[0].toInt();
  type = vals[2].toInt();
  itemclass = vals[3].toInt();
  subclass = vals[4].toInt();
  model = 1;
  // Was hardcoded to 0, so every item read as "poor" and anything colouring by quality
  // showed one flat colour. ItemSparse.OverallQualityID only became readable once the
  // sparse-record walk could reach past the leading strings; callers whose query does not
  // select it keep the old default.
  quality = (vals.size() > 6) ? vals[6].toInt() : 0;
  switch(vals[5].toInt())
  {
    case SHEATHETYPE_MAINHAND: sheath = ATT_LEFT_BACK_SHEATH; break;
    case SHEATHETYPE_LARGEWEAPON: sheath = ATT_LEFT_BACK; break;
    case SHEATHETYPE_HIPWEAPON: sheath = ATT_LEFT_HIP_SHEATH; break;
    case SHEATHETYPE_SHIELD: sheath = ATT_MIDDLE_BACK_SHEATH; break;
    default: sheath = SHEATHETYPE_NONE;
  }
  name = vals[1];
}

int ItemRecord::slot()
{
  switch (type)
  {
    case IT_HEAD:
      return CS_HEAD;
    case IT_SHOULDER:
      return CS_SHOULDER;
    case IT_SHIRT:
      return CS_SHIRT;
    case IT_CHEST:
    case IT_ROBE:
      return CS_CHEST;
    case IT_BELT:
      return CS_BELT;
    case IT_PANTS:
      return CS_PANTS;
    case IT_BOOTS:
      return CS_BOOTS;
    case IT_BRACERS:
      return CS_BRACERS;
    case IT_GLOVES:
      return CS_GLOVES;
    case IT_DAGGER:
    case IT_RIGHTHANDED:
    case IT_GUN:
    case IT_THROWN:
    case IT_2HANDED:
    case IT_BOW:
      return CS_HAND_RIGHT;
    case IT_SHIELD:
    case IT_LEFTHANDED:
    case IT_OFFHAND:
      return CS_HAND_LEFT;
    case IT_CAPE:
      return CS_CAPE;
    case IT_TABARD:
      return CS_TABARD;
    case IT_RINGS:
    case IT_ACCESSORY:
    case IT_QUIVER:
    case IT_AMMO:
    case IT_UNUSED:
    case IT_RELIC:
    case IT_NECK:
    default:
      return -1;
  }
}

// Alfred. prevent null items bug.
ItemDatabase::ItemDatabase()
{
  ItemRecord all;
  all.name= "---- None ----";
  all.type=IT_ALL;

  items.push_back(all);
}

// Was a linear scan of the whole vector (well over 100k records) on every call, and dressing
// one set asks several times per piece. The id -> index map makes it a tree lookup while
// keeping the scan's answers: the first record of an id wins, an unknown id yields items[0].
const ItemRecord& ItemDatabase::getById(int id)
{
  // The map is filled on demand, so a lookup writes. Model loading and the interface both
  // end up here; the lock keeps a first call from one of them out of the other's fill.
  static QMutex guard;
  QMutexLocker lock(&guard);

  // At most two passes: the second one only after a hit turned out not to be one.
  for (int pass = 0; pass < 2; ++pass)
  {
    // Both containers are public and filled from outside, so the index cannot assume it still
    // describes the list. Three signs that it does not, each a single comparison: the list
    // got shorter, the last record indexed is no longer the one that was indexed (the list
    // was cleared and filled again -- comparing sizes alone misses that as soon as the new
    // list is the longer one), or the map has a size this function did not leave it with.
    const bool stale = pass > 0
                    || indexed_ > items.size()
                    || (indexed_ > 0 && items[indexed_ - 1].id != tailId_)
                    || itemLookup.size() != mapped_;
    if (stale)
    {
      itemLookup.clear();
      indexed_ = 0;
    }
    for (; indexed_ < items.size(); ++indexed_)
      itemLookup.insert(std::make_pair(items[indexed_].id, static_cast<int>(indexed_))); // insert() keeps the earlier entry
    tailId_ = indexed_ > 0 ? items[indexed_ - 1].id : 0;
    mapped_ = itemLookup.size();

    std::map<int, int>::const_iterator it = itemLookup.find(id);
    if (it == itemLookup.end())
      return items[0];

    // A hit only counts if it leads to a record that carries the id. An entry that outlived
    // its record, or one written into the map by other code, would otherwise hand back a
    // different item or read past the end of the vector. Rebuild once and ask again.
    if (it->second >= 0)
    {
      const std::size_t at = static_cast<std::size_t>(it->second);
      if (at < items.size() && items[at].id == id)
        return items[at];
    }
  }
  return items[0]; // not reached: a freshly built index only holds entries that pass the check
}

// ============================================================
// =============================================================

NPCRecord::NPCRecord(QString line)
    : id(0), model(0), type(0)
{
  QStringList values = line.split(',');

  if (values.size() <= 3)
      return;

  id = values[0].toInt();
  model = values[1].toInt();
  type = values[2].toInt();
  name = values[3];
}


NPCRecord::NPCRecord(const std::vector<QString> & vals)
    : id(0), model(0), type(0)
{
  if(vals.size() < 4)
    return;

  id = vals[0].toInt();
  model = vals[1].toInt();
  type = vals[2].toInt();
  name = vals[3];
}
