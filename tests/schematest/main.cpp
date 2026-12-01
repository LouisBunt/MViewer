// Tests for the table definitions the set browser depends on (engine/bin_support/wow/12.0/
// database.xml and the WoWDBDefs files next to it). The tables themselves only exist once the
// game's data has been read, which no test here can do -- but each rule below is one whose
// breach loads without an error and then quietly returns wrong rows, so the definition is
// what gets checked:
//
//   * a column the catalogue selects is missing or renamed -> its query fails, the set list
//     falls back to the old item sets;
//   * a relation column marked relationshipData -> every base set reads '' as its parent;
//   * ChrClasses.ID declared as the key -> class ids come out as four bytes of a one-byte
//     field (1531665665 instead of 1) and no class name can be joined;
//   * Item.IconFileDataID declared -> a column whose position moved between 12.0 and 12.1.
//
// Reads the shipped files, no game data.
//
//   schematest <path to engine/bin_support>
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <cstdio>

#include <QFile>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QXmlStreamReader>

namespace {

int failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                \
      failures++;                                                                \
    }                                                                            \
  } while (0)

struct Field
{
  QString name, type;
  int pos = -1;                 // -1: no pos attribute
  bool primary = false;
  bool relationshipData = false;
};

typedef QList<Field> Table;

// The reader only tests whether these attributes are present, not what they say
// (GameDatabase.cpp, WoWDatabase.cpp), so primary="no" still makes a key. Same rule here.
QMap<QString, Table> readTables(const QString & path, bool * ok)
{
  QMap<QString, Table> tables;
  *ok = false;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return tables;

  QXmlStreamReader xml(&file);
  QString current;
  while (!xml.atEnd())
  {
    xml.readNext();
    if (!xml.isStartElement())
      continue;
    const QXmlStreamAttributes a = xml.attributes();
    if (xml.name() == QLatin1String("table"))
    {
      current = a.value(QLatin1String("name")).toString();
      tables[current];          // a table without fields still counts as declared
    }
    else if (xml.name() == QLatin1String("field") && !current.isEmpty())
    {
      Field f;
      f.name = a.value(QLatin1String("name")).toString();
      f.type = a.value(QLatin1String("type")).toString();
      if (a.hasAttribute(QLatin1String("pos")))
        f.pos = a.value(QLatin1String("pos")).toString().toInt();
      f.primary = a.hasAttribute(QLatin1String("primary"));
      f.relationshipData = a.hasAttribute(QLatin1String("relationshipData"));
      tables[current].append(f);
    }
  }
  *ok = !xml.hasError();
  return tables;
}

const Field * find(const Table & table, const char * name)
{
  for (int i = 0; i < table.size(); i++)
    if (table[i].name == QLatin1String(name))
      return &table[i];
  return nullptr;
}

// Column order is part of the contract too: it is the order of SELECT *.
QString columns(const Table & table)
{
  QStringList names;
  for (int i = 0; i < table.size(); i++)
    names << table[i].name;
  return names.join(QLatin1Char(','));
}

int keys(const Table & table)
{
  int n = 0;
  for (int i = 0; i < table.size(); i++)
    if (table[i].primary)
      n++;
  return n;
}

bool anyRelationshipData(const Table & table)
{
  for (int i = 0; i < table.size(); i++)
    if (table[i].relationshipData)
      return true;
  return false;
}

// Every stored non-key column needs a record position: without one the field keeps the
// reader's default and reads whatever sits at that index.
bool everyValueHasAPosition(const Table & table)
{
  for (int i = 0; i < table.size(); i++)
    if (!table[i].primary && table[i].pos < 0)
      return false;
  return true;
}

void setTables(const QMap<QString, Table> & t)
{
  // The names Catalog.cpp selects, in the order the tables are created with.
  CHECK(columns(t.value("TransmogSet")) == QLatin1String(
    "Name_Lang,ID,ClassMask,Flags,TransmogSetGroupID,ItemNameDescriptionID,"
    "ParentTransmogSetID,ExpansionID,PatchIntroduced,UiOrder"));
  CHECK(columns(t.value("TransmogSetItem")) == QLatin1String("ID,TransmogSetID,ItemModifiedAppearanceID,Flags"));
  CHECK(columns(t.value("TransmogSetGroup")) == QLatin1String("ID,Name_Lang"));
  CHECK(columns(t.value("ItemNameDescription")) == QLatin1String("ID,Description_Lang"));

  const char * const names[] = { "TransmogSet", "TransmogSetItem", "TransmogSetGroup", "ItemNameDescription" };
  for (const char * name : names)
  {
    const Table table = t.value(name);
    CHECK(keys(table) == 1);
    CHECK(find(table, "ID") && find(table, "ID")->primary);
    CHECK(everyValueHasAPosition(table));
    // TransmogSetID and ParentTransmogSetID are relations, but stored inline. The
    // relationship map lists only rows that have a parent, so a base set (parent 0) and
    // every copy-table row would read ''.
    CHECK(!anyRelationshipData(table));
  }

  // A text column the name search runs LIKE on must be text, or the INSERT stores numbers.
  CHECK(find(t.value("TransmogSet"), "Name_Lang") && find(t.value("TransmogSet"), "Name_Lang")->type == QLatin1String("text"));
  CHECK(find(t.value("TransmogSetGroup"), "Name_Lang") && find(t.value("TransmogSetGroup"), "Name_Lang")->type == QLatin1String("text"));
  CHECK(find(t.value("ItemNameDescription"), "Description_Lang") && find(t.value("ItemNameDescription"), "Description_Lang")->type == QLatin1String("text"));
}

void iconColumn(const QMap<QString, Table> & t)
{
  const Table appearance = t.value("ItemAppearance");
  CHECK(columns(appearance) == QLatin1String("ID,ItemDisplayInfoID,DefaultIconFileDataID"));
  CHECK(find(appearance, "DefaultIconFileDataID") && find(appearance, "DefaultIconFileDataID")->pos >= 0);

  // The icon comes from ItemAppearance only. Item.IconFileDataID is 0 for recent set pieces
  // and sits at a different record position in 12.0 and 12.1.
  CHECK(t.contains("Item"));
  CHECK(find(t.value("Item"), "IconFileDataID") == nullptr);
}

void classTable(const QMap<QString, Table> & t)
{
  const Table classes = t.value("ChrClasses");
  CHECK(columns(classes) == QLatin1String("Name_Lang,Filename,ID"));
  CHECK(find(classes, "Name_Lang") && find(classes, "Name_Lang")->type == QLatin1String("text"));

  // The id of this table is one byte inside the record. Declared as the key it is fetched
  // through the reader's id path, which takes four bytes; declared as a plain field of its
  // real width it is masked to that width. So: no key, a position, and a one-byte type.
  const Field * id = find(classes, "ID");
  CHECK(id != nullptr);
  if (id)
  {
    CHECK(!id->primary);
    CHECK(id->pos >= 0);
    CHECK(id->type == QLatin1String("uint8"));
  }
  CHECK(keys(classes) == 0);
}

// Positions in the XML are only the fallback; for the installed build they are taken from
// these files, matched by column name. A new table without its file would stay on the
// positions of the day it was written.
void definitionsShipped(const QString & support)
{
  const char * const names[] = { "TransmogSet", "TransmogSetItem", "TransmogSetGroup",
                                 "ItemNameDescription", "ItemAppearance", "ChrClasses" };
  for (const char * name : names)
  {
    QFile dbd(support + QLatin1String("/dbd/") + QLatin1String(name) + QLatin1String(".dbd"));
    const bool opened = dbd.open(QIODevice::ReadOnly);
    CHECK(opened);
    if (!opened)
    {
      std::printf("     missing: dbd/%s.dbd\n", name);
      continue;
    }
    const QByteArray text = dbd.readAll();
    CHECK(text.startsWith("COLUMNS"));
    CHECK(text.contains("\nLAYOUT "));
  }
}

}  // namespace

int main(int argc, char ** argv)
{
  if (argc < 2)
  {
    std::printf("usage: schematest <path to engine/bin_support>\n");
    return 1;
  }
  const QString support = QString::fromLocal8Bit(argv[1]);

  bool ok = false;
  const QMap<QString, Table> tables = readTables(support + QLatin1String("/wow/12.0/database.xml"), &ok);
  CHECK(ok);
  CHECK(!tables.isEmpty());

  setTables(tables);
  iconColumn(tables);
  classTable(tables);
  definitionsShipped(support);

  std::printf("%s (%d failing checks)\n", failures ? "FAILED" : "ok", failures);
  return failures;
}
