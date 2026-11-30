// Tests for the item browser (ItemBrowser.cpp) as a widget: what the list shows for an answer
// from the catalogue, and what a click, Enter, a chip or a context-menu entry sends out.
//
// Runs offscreen (QT_QPA_PLATFORM=offscreen): no display, no game data, no engine. The
// database is a stub Runner that answers the catalogue's statements by their name tag
// (/* catalog:<name> */) from a handful of invented rows -- the SQL itself is proven against
// a real SQLite in catalogtest; here the question is what the WIDGET does with the rows.
//
// What is guarded is what nobody would notice in a code review: that Sets is where it opens,
// that a variant chip sends the variant's own pieces and modifier, that Enter opens a single
// hit, that a double click dresses once, that an empty answer says what to try instead, that
// 500 of 1200 is said out loud, and that "Zuletzt" survives a restart.
//
//   browsertest
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <cstdio>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPixmap>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QToolButton>

#include "Catalog.h"
#include "ItemBrowser.h"
#include "Theme.h"
#include "UiKit.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
      failures++;                                                          \
    }                                                                      \
  } while (0)

QString U(const char* utf8) { return QString::fromUtf8(utf8); }

// --- the stub database ---------------------------------------------------------------------------
// Invented rows in the shapes the catalogue selects. Long German names on purpose: they are
// what breaks a layout.
struct StubSet { int id; const char* name; const char* group; const char* variant; int mask; int parent; int modifier; };
struct StubItem { int id; const char* name; int quality; int level; int type; int look; };

const StubSet kSets[] = {
  { 100, "Schlachtrüstung des unbeugsamen Prüfsteinwächters", "Gewölbe der Bewährung", "Normal", 1, 0, 0 },
  { 101, "Schlachtrüstung des unbeugsamen Prüfsteinwächters", "Gewölbe der Bewährung", "Schlachtzugsbrowser", 1, 100, 4 },
  { 102, "Schlachtrüstung des unbeugsamen Prüfsteinwächters", "Gewölbe der Bewährung", "Heroisch", 1, 100, 1 },
  { 103, "Schlachtrüstung des unbeugsamen Prüfsteinwächters", "Gewölbe der Bewährung", "Mythisch", 1, 100, 3 },
  { 110, "Glutgladiatorenplatte", "Übungssaison 1", "Gladiator", 1, 0, 159 },
  { 120, "Überwurf der Prüfung", "", "", 0, 0, 0 }
};
const StubItem kItems[] = {
  { 900101, "Krone des unbeugsamen Prüfsteinwächters", 4, 76, 1, 11 },
  { 900102, "Schulterstücke des unbeugsamen Prüfsteinwächters", 4, 76, 3, 12 },
  { 900103, "Brustplatte des unbeugsamen Prüfsteinwächters", 4, 76, 5, 13 },
  { 900105, "Helm der Prüfung", 3, 40, 1, 11 },
  { 900106, "Nachbildung der Wächterkrone", 2, 1, 1, 11 },
  { 900201, "Glutgladiatorenhelm", 4, 700, 1, 21 },
  { 900301, "Dal'Test-Klinge", 4, 63, 13, 44 }
};

class Stub
{
public:
  bool wardrobe = true;
  // Pads the answers to test the cap: that many generated rows on top of the fixed ones.
  int extraSets = 0;
  int extraItems = 0;
  int itemTotal = -1;                 // what COUNT(*) answers; -1 = the rows there are
  QStringList seen;                   // the name tags, in order

  catalog::Runner runner()
  {
    return [this](const QString& sql) { return answer(sql); };
  }

private:
  static QStringList row(std::initializer_list<QString> cells) { return QStringList(cells); }
  static QString n(int v) { return QString::number(v); }

  // The numbers of "... IN (1,2,3)" behind `column`.
  static QSet<int> inList(const QString& sql, const char* column)
  {
    QSet<int> out;
    const QRegularExpressionMatch m = QRegularExpression(
      QRegularExpression::escape(QLatin1String(column)) + QStringLiteral(" IN \\(([0-9,]+)\\)")).match(sql);
    for (const QString& v : m.captured(1).split(QLatin1Char(','), QString::SkipEmptyParts))
      out.insert(v.toInt());
    return out;
  }
  static int after(const QString& sql, const char* text)
  {
    const QRegularExpressionMatch m = QRegularExpression(
      QRegularExpression::escape(QLatin1String(text)) + QStringLiteral("\\s*(\\d+)")).match(sql);
    return m.hasMatch() ? m.captured(1).toInt() : -1;
  }
  // The needles of the name search: each "LIKE '%word%'" on the item name. SQL would apply
  // them; the stub has to, or every search would find everything.
  static QStringList needles(const QString& sql)
  {
    QStringList out;
    // The WHERE only: the ORDER BY ranks with further LIKEs on the same column.
    QRegularExpressionMatchIterator it = QRegularExpression(
      QStringLiteral("Display_Lang[^ ]* LIKE '%([^%']+)%' ESCAPE"))
        .globalMatch(sql.left(sql.indexOf(QLatin1String(" ORDER BY "))));
    while (it.hasNext())
      out << it.next().captured(1).toLower();
    return out;
  }

  QVector<StubSet> allSets() const
  {
    QVector<StubSet> out;
    for (const StubSet& s : kSets)
      out.push_back(s);
    return out;
  }

  QStringList setRow(const StubSet& s) const
  {
    return row({n(s.id), U(s.name), U(s.group), U(s.variant), n(s.mask), n(11), n(s.parent)});
  }
  QStringList itemRow(const StubItem& i) const
  {
    return row({n(i.id), U(i.name), n(i.quality), n(i.level), n(i.type)});
  }

  catalog::Rows answer(const QString& sql)
  {
    const QString tag = QRegularExpression(QStringLiteral("^/\\* catalog:([a-z-]+) \\*/"))
                          .match(sql).captured(1);
    seen << tag;
    catalog::Rows out;

    if (tag == QLatin1String("tables")) {
      out << row({wardrobe ? n(4) : n(0)});
    } else if (tag == QLatin1String("columns")) {
      // PRAGMA table_info: cid, name, type, notnull, default, pk
      if (sql.contains(QLatin1String("ItemAppearance")))
        for (const char* c : {"ID", "ItemDisplayInfoID", "DefaultIconFileDataID"})
          out << row({n(0), U(c), U("int32"), n(0), QString(), n(0)});
    } else if (tag == QLatin1String("probe-sets") || tag == QLatin1String("probe-set-items")) {
      out << row({n(1)});
    } else if (tag == QLatin1String("sets")) {
      // The catalogue checks the words itself; class and PvP filters are SQL's and are not
      // emulated beyond the one case the test uses.
      const bool warriorOnly = sql.contains(QLatin1String("(s.ClassMask & 1) <> 0"));
      for (int i = extraSets; i > 0; --i)
        out << row({n(5000 + i), U("Übungsset Nummer %1").arg(i), U("Serienprüfung"), QString(),
                    n(0), n(11), n(0)});
      for (const StubSet& s : kSets)
        if (s.parent == 0 && !(warriorOnly && s.mask != 1 && s.mask != 0))
          out << setRow(s);
    } else if (tag == QLatin1String("set-by-id")) {
      for (const StubSet& s : kSets)
        if (s.id == after(sql, "s.ID ="))
          out << setRow(s);
    } else if (tag == QLatin1String("sets-of-item")) {
      const int item = after(sql, "m.ItemID =");
      for (const StubSet& s : kSets)
        if ((item >= 900101 && item <= 900103 && s.id >= 100 && s.id <= 103)
            || (item == 900201 && s.id == 110))
          out << setRow(s);
    } else if (tag == QLatin1String("set-decor")) {
      // set, inventory type, icon: three pieces each, the generated ones a single piece.
      for (int id : inList(sql, "i.TransmogSetID")) {
        if (id >= 5000) {
          out << row({n(id), n(5), n(4000 + id % 7)});
          continue;
        }
        for (int type : {1, 3, 5})
          out << row({n(id), n(type), n(id * 10 + type)});
      }
    } else if (tag == QLatin1String("set-families")) {
      if (inList(sql, "s.ParentTransmogSetID").contains(100))
        out << row({n(100), n(3)});
    } else if (tag == QLatin1String("set-parent")) {
      for (const StubSet& s : kSets)
        if (s.id == after(sql, "WHERE ID ="))
          out << row({n(s.parent)});
    } else if (tag == QLatin1String("variants")) {
      const int base = after(sql, "(s.ID =");
      // The game's order within the family: Schlachtzugsbrowser, Normal, Heroisch, Mythisch.
      for (int id : {101, 100, 102, 103, 110, 120})
        for (const StubSet& s : kSets)
          if (s.id == id && (s.id == base || s.parent == base))
            out << setRow(s);
    } else if (tag == QLatin1String("pieces")) {
      const int set = after(sql, "i.TransmogSetID =");
      for (const StubSet& s : kSets) {
        if (s.id != set)
          continue;
        // type, item, modifier, display, icon, name
        out << row({n(1), n(900101), n(s.modifier), n(7000 + s.modifier), n(set * 10 + 1), U(kItems[0].name)});
        out << row({n(3), n(900102), n(s.modifier), n(7100 + s.modifier), n(set * 10 + 3), U(kItems[1].name)});
        out << row({n(5), n(900103), n(s.modifier), n(7200 + s.modifier), n(set * 10 + 5), U(kItems[2].name)});
      }
    } else if (tag == QLatin1String("items") || tag == QLatin1String("items-count")
               || tag == QLatin1String("same-look")) {
      const QStringList words = needles(sql);
      const int onlyId = after(sql, "ItemSparse.ID =");
      const int look = after(sql, "m.ItemAppearanceID =");
      catalog::Rows rows;
      for (const StubItem& i : kItems) {
        const QString name = U(i.name).remove(QLatin1Char('\'')).toLower();
        bool ok = (onlyId < 0 || i.id == onlyId) && (look < 0 || i.look == look);
        for (const QString& w : words)
          ok = ok && name.contains(w);
        if (ok)
          rows << itemRow(i);
      }
      if (words.isEmpty() && onlyId < 0 && look < 0)
        for (int i = 1; i <= extraItems; ++i)
          rows << row({n(800000 + i), U("Übungshandschuhe Nummer %1").arg(i), n(i % 5), n(10 + i % 60), n(10)});
      if (tag == QLatin1String("items-count")) {
        out << row({n(itemTotal >= 0 ? itemTotal : rows.size())});
      } else {
        const int limit = after(sql, "LIMIT");
        out = limit >= 0 ? rows.mid(0, limit) : rows;
      }
    } else if (tag == QLatin1String("item-looks")) {
      // item, appearance, display, icon
      for (int id : inList(sql, "m.ItemID")) {
        int look = 0;
        for (const StubItem& i : kItems)
          if (i.id == id)
            look = i.look;
        if (id >= 800000 && id < 900000)
          look = 600 + id % 9;
        if (look != 0)
          out << row({n(id), n(look), n(look + 1000), n(look + 5000)});
      }
    } else if (tag == QLatin1String("look-counts")) {
      for (int look : inList(sql, "m.ItemAppearanceID")) {
        int count = 0;
        for (const StubItem& i : kItems)
          if (i.look == look)
            ++count;
        out << row({n(look), n(qMax(count, 1))});
      }
    } else if (tag == QLatin1String("legacy-sets")) {
      QStringList r = row({n(50), U("Altes Prüfornat"), n(900101), n(900102), n(0), n(900103)});
      while (r.size() < 19)
        r << n(0);
      out << r;
    } else if (tag == QLatin1String("legacy-set")) {
      QStringList r = row({n(900101), n(900102), n(0), n(900103)});
      while (r.size() < 17)
        r << n(0);
      out << r;
    } else if (tag == QLatin1String("legacy-pieces")) {
      out << row({n(900101), n(1), U(kItems[0].name)}) << row({n(900102), n(3), U(kItems[1].name)})
          << row({n(900103), n(5), U(kItems[2].name)});
    }
    // "classes" and anything unknown: no rows, like a statement that failed.
    return out;
  }
};

// --- what the browser sent -----------------------------------------------------------------------
struct Heard {
  int pieceSignals = 0;
  QVector<catalog::Piece> pieces;
  bool keep = false;
  QString title;
  int itemSignals = 0;
  int itemId = 0;
  bool standalone = false;

  void listen(ItemBrowser& b)
  {
    QObject::connect(&b, &ItemBrowser::piecesActivated,
                     [this](QVector<catalog::Piece> p, bool k, QString t) {
      ++pieceSignals;
      pieces = p;
      keep = k;
      title = t;
    });
    QObject::connect(&b, &ItemBrowser::itemActivated, [this](int id, bool alone) {
      ++itemSignals;
      itemId = id;
      standalone = alone;
    });
  }
};

void press(QWidget* w, int key)
{
  QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier);
  QApplication::sendEvent(w, &down);
  QKeyEvent up(QEvent::KeyRelease, key, Qt::NoModifier);
  QApplication::sendEvent(w, &up);
}

QStringList actionTexts(QMenu* menu)
{
  QStringList out;
  if (menu)
    for (QAction* a : menu->actions())
      if (!a->isSeparator())
        out << a->text();
  return out;
}

QAction* actionStarting(QMenu* menu, const QString& prefix)
{
  if (menu)
    for (QAction* a : menu->actions())
      if (a->text().startsWith(prefix))
        return a;
  return nullptr;
}

const char* const kNothing = "Nichts gefunden – ID oder Wowhead-Link einfügen";

// --- sets: the list, activation, variants ----------------------------------------------------------
void testSets(const QString& ini)
{
  Stub db;
  ItemBrowser b;
  b.setSettingsPath(ini);
  b.resize(272, 720);
  Heard heard;
  heard.listen(b);

  // Before the database is there: no rows, no crash, and a line that says so.
  CHECK(b.rowCount() == 0);
  b.setRunner(db.runner());
  CHECK(b.rowCount() == 0);
  b.initialise();

  // Sets is where it opens.
  CHECK(b.mode() == ItemBrowser::Sets);
  CHECK(b.rowCount() == 3);
  CHECK(b.countText() == U("3 SETS"));
  CHECK(b.emptyText().isEmpty());
  CHECK(b.rowTitle(0) == U("Schlachtrüstung des unbeugsamen Prüfsteinwächters"));
  CHECK(b.rowDetail(0) == U("Gewölbe der Bewährung · Normal · 3 Teile"));
  CHECK(b.rowDetail(2) == U("3 Teile"));              // no raid, no variant: no stray separators
  CHECK(b.variantLabels().isEmpty());                  // nothing selected yet
  CHECK(b.rowTitle(7).isEmpty());                      // out of range is an empty answer

  // One activation: the set's pieces, in order, with the title for the status line.
  b.activateRow(0);
  CHECK(heard.pieceSignals == 1);
  CHECK(heard.pieces.size() == 3);
  CHECK(heard.pieces.size() == 3 && heard.pieces[0].itemId == 900101 && heard.pieces[0].modifierId == 0);
  CHECK(!heard.keep);
  CHECK(heard.title == U("Schlachtrüstung des unbeugsamen Prüfsteinwächters (Normal)"));

  // Its variants appear under it, in the game's order, the base one ticked.
  CHECK(b.variantLabels() == (QStringList() << U("Schlachtzugsbrowser") << U("Normal")
                                            << U("Heroisch") << U("Mythisch")));
  auto* list = b.findChild<QListWidget*>();
  CHECK(list != nullptr);
  QToolButton* mythic = nullptr;
  QToolButton* normal = nullptr;
  for (QToolButton* chip : list->findChildren<QToolButton*>()) {
    if (chip->text() == U("Mythisch"))
      mythic = chip;
    if (chip->text() == U("Normal"))
      normal = chip;
  }
  CHECK(mythic && normal);
  CHECK(normal && normal->isChecked());
  CHECK(mythic && !mythic->isChecked());

  // A chip sends the VARIANT's pieces: same items, the modifier that tints them.
  if (mythic)
    mythic->click();
  CHECK(heard.pieceSignals == 2);
  CHECK(heard.pieces.size() == 3 && heard.pieces[0].itemId == 900101 && heard.pieces[0].modifierId == 3);
  CHECK(heard.pieces.size() == 3 && heard.pieces[2].displayInfoId == 7203);
  CHECK(heard.title == U("Schlachtrüstung des unbeugsamen Prüfsteinwächters (Mythisch)"));
  CHECK(mythic && mythic->isChecked());
  CHECK(normal && !normal->isChecked());
  // Activating the row again keeps the chosen variant instead of falling back to Normal.
  b.activateRow(0);
  CHECK(heard.pieceSignals == 3 && heard.pieces.size() == 3 && heard.pieces[0].modifierId == 3);
  // Left and right in the list walk the chips.
  press(list, Qt::Key_Left);
  CHECK(heard.pieceSignals == 4 && heard.pieces.size() == 3 && heard.pieces[0].modifierId == 1);
  b.activateVariant(0);
  CHECK(heard.pieceSignals == 5 && heard.pieces.size() == 3 && heard.pieces[0].modifierId == 4);
  b.activateVariant(17);                               // no such chip: nothing happens
  CHECK(heard.pieceSignals == 5);

  // "Vorhandene Ausrüstung behalten" travels in the signal.
  QCheckBox* keep = nullptr;
  for (QCheckBox* c : b.findChildren<QCheckBox*>())
    if (c->text().contains(U("behalten")))
      keep = c;
  CHECK(keep != nullptr);
  if (keep)
    keep->setChecked(true);
  b.activateRow(1);
  CHECK(heard.pieceSignals == 6 && heard.keep);
  CHECK(heard.title == U("Glutgladiatorenplatte (Gladiator)"));
  CHECK(b.variantLabels().isEmpty());                  // this set has no variants: the chips are gone
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);   // the view disposes of them lazily
  CHECK(list && list->findChildren<QToolButton*>().isEmpty());
  if (keep)
    keep->setChecked(false);

  // A double click is a click and then an activation of the same row: it dresses once.
  QListWidgetItem* third = nullptr;
  for (int i = 0; list && i < list->count(); ++i)
    if (list->item(i)->text() == U("Überwurf der Prüfung"))
      third = list->item(i);
  CHECK(third != nullptr);
  if (third) {
    emit list->itemClicked(third);
    emit list->itemActivated(third);
  }
  CHECK(heard.pieceSignals == 7);
  CHECK(heard.title == U("Überwurf der Prüfung"));   // no variant: no brackets

  // The context menu of a set.
  QMenu* menu = b.contextMenuFor(1);
  CHECK(actionTexts(menu) == (QStringList() << U("Ganzes Set anlegen") << U("Zur Ausrüstung hinzufügen")));
  if (QAction* add = actionStarting(menu, U("Zur Ausrüstung")))
    add->trigger();
  CHECK(heard.pieceSignals == 8 && heard.keep);
  delete menu;
  CHECK(b.contextMenuFor(99) == nullptr);
}

// --- the search box --------------------------------------------------------------------------------
void testSearch(const QString& ini)
{
  Stub db;
  ItemBrowser b;
  b.setSettingsPath(ini);
  b.setRunner(db.runner());
  b.initialise();
  Heard heard;
  heard.listen(b);
  auto* search = b.findChild<SearchField*>();
  auto* list = b.findChild<QListWidget*>();
  CHECK(search && list);
  if (!search || !list)
    return;

  // Words in any order, umlauts in the other case.
  b.setSearchText(U("PRÜFUNG überwurf"));
  CHECK(b.rowCount() == 1 && b.rowTitle(0) == U("Überwurf der Prüfung"));
  CHECK(b.countText() == U("1 SET"));

  // Enter opens a single hit ...
  press(search, Qt::Key_Return);
  CHECK(heard.pieceSignals == 1 && heard.title == U("Überwurf der Prüfung"));
  // ... and only a single one.
  b.setSearchText(U("prüf"));
  CHECK(b.rowCount() == 2);
  press(search, Qt::Key_Return);
  CHECK(heard.pieceSignals == 1);

  // Down moves into the list, onto the first row.
  press(search, Qt::Key_Down);
  CHECK(b.focusWidget() == list);
  CHECK(list->currentItem() && list->currentItem()->text() == b.rowTitle(0));
  // Escape in the list goes back to the box; Escape in the box clears it.
  press(list, Qt::Key_Escape);
  CHECK(b.focusWidget() == search);
  press(search, Qt::Key_Escape);
  CHECK(search->text().isEmpty());
  CHECK(b.rowCount() == 3);

  // Nothing found says what else to try.
  b.setSearchText(U("gibtesnicht"));
  CHECK(b.rowCount() == 0);
  CHECK(b.countText() == U("0 SETS"));
  CHECK(b.emptyText() == U(kNothing));
  b.setSearchText(QString());
  CHECK(b.rowCount() == 3 && b.emptyText().isEmpty());

  // focusSearch(): the Strg+F slot.
  list->setFocus();
  b.focusSearch();
  CHECK(b.focusWidget() == search);

  // A set link is answered with that set; an item link with the sets it belongs to.
  b.setSearchText(U("https://www.wowhead.com/de/transmog-set=103/irgendwas"));
  CHECK(b.rowCount() == 1 && b.rowDetail(0).contains(U("Mythisch")));
  b.setSearchText(U("https://www.wowhead.com/de/item=900201"));
  CHECK(b.mode() == ItemBrowser::Sets && b.rowCount() == 1 && b.rowTitle(0) == U("Glutgladiatorenplatte"));
  // An item that is in no set is still found: the browser changes sides instead of shrugging.
  b.setSearchText(U("https://www.wowhead.com/de/item=900301/dal-test-klinge"));
  CHECK(b.mode() == ItemBrowser::Items);
  CHECK(b.rowCount() == 1 && b.rowTitle(0) == U("Dal'Test-Klinge"));

  // Going back to Sets by hand stays on Sets, even with that line still in the box.
  b.setMode(ItemBrowser::Sets);
  CHECK(b.mode() == ItemBrowser::Sets && b.rowCount() == 0 && b.emptyText() == U(kNothing));

  // The class filter reaches the query.
  b.setSearchText(QString());
  QComboBox* cls = nullptr;
  for (QComboBox* c : b.findChildren<QComboBox*>())
    if (c->findText(U("Krieger")) >= 0)
      cls = c;
  CHECK(cls != nullptr);
  if (cls) {
    CHECK(cls->itemText(0) == U("Alle Klassen") && cls->count() == 14);
    cls->setCurrentIndex(cls->findText(U("Krieger")));
    b.setSearchText(QString());                        // skip the pause a tick waits for
    CHECK(b.rowCount() == 3);
    CHECK(cls->isEnabled());
  }
}

// --- single items ----------------------------------------------------------------------------------
void testItems(const QString& ini)
{
  Stub db;
  ItemBrowser b;
  b.setSettingsPath(ini);
  b.setRunner(db.runner());
  b.initialise();
  Heard heard;
  heard.listen(b);

  b.setMode(ItemBrowser::Items);
  CHECK(b.mode() == ItemBrowser::Items);
  CHECK(b.rowCount() == 7);
  CHECK(b.countText() == U("7 TREFFER"));
  // Filed under slot headings, head first; the headings are not rows.
  auto* list = b.findChild<QListWidget*>();
  CHECK(list && list->count() == 7 + 4);
  CHECK(list && list->item(0)->text() == U("KOPF"));
  CHECK(list && !(list->item(0)->flags() & Qt::ItemIsSelectable));
  CHECK(b.rowTitle(0) == U("Krone des unbeugsamen Prüfsteinwächters"));
  CHECK(b.rowDetail(0) == U("Stufe 76 · 3× gleiches Aussehen"));
  CHECK(b.rowDetail(3) == U("Stufe 700"));
  CHECK(list && list->item(1)->toolTip().contains(U("Item 900101")));   // the id, for pasting elsewhere

  b.activateRow(0);
  CHECK(heard.itemSignals == 1 && heard.itemId == 900101 && !heard.standalone);
  QCheckBox* alone = nullptr;
  for (QCheckBox* c : b.findChildren<QCheckBox*>())
    if (c->text().contains(U("ohne Figur")))
      alone = c;
  CHECK(alone != nullptr);
  if (alone)
    alone->setChecked(true);
  b.activateRow(3);
  CHECK(heard.itemSignals == 2 && heard.itemId == 900201 && heard.standalone);

  // Apostrophes, typed or not.
  b.setSearchText(U("dal'test"));
  CHECK(b.rowCount() == 1);
  b.setSearchText(U("daltest klinge"));
  CHECK(b.rowCount() == 1 && b.rowTitle(0) == U("Dal'Test-Klinge"));
  b.setSearchText(U("gibtesnicht"));
  CHECK(b.rowCount() == 0 && b.emptyText() == U(kNothing));
  CHECK(b.countText() == U("0 TREFFER"));
  b.setSearchText(QString());

  // From a piece to its set, and to everything that looks the same.
  QMenu* menu = b.contextMenuFor(0);
  const QStringList texts = actionTexts(menu);
  CHECK(texts.value(0) == U("Anlegen"));
  CHECK(texts.contains(U("Ganzes Set anlegen – Schlachtrüstung des unbeugsamen Prüfsteinwächters (Mythisch)")));
  CHECK(texts.contains(U("Gleiches Aussehen (3)")));
  CHECK(texts.size() == 6);                            // Anlegen, four tints of the set, same look
  if (QAction* whole = actionStarting(menu, U("Ganzes Set anlegen – ")))
    whole->trigger();
  CHECK(heard.pieceSignals == 1 && heard.pieces.size() == 3 && !heard.keep);
  if (QAction* same = actionStarting(menu, U("Gleiches Aussehen")))
    same->trigger();
  delete menu;
  CHECK(b.rowCount() == 3);
  CHECK(b.countText() == U("3 TREFFER"));
  CHECK(list && list->item(0)->text().startsWith(U("GLEICHES AUSSEHEN WIE")));
  // An item alone with its look offers neither.
  b.setSearchText(U("klinge"));
  menu = b.contextMenuFor(0);
  CHECK(actionTexts(menu) == (QStringList() << U("Anlegen")));
  delete menu;
}

// --- the cap ---------------------------------------------------------------------------------------
void testCap(const QString& ini)
{
  Stub db;
  db.extraSets = 1197;
  db.extraItems = 800;
  db.itemTotal = 99884;
  ItemBrowser b;
  b.setSettingsPath(ini);
  b.resize(272, 720);
  b.setRunner(db.runner());

  // Icons are asked for while painting: only the rows on screen may cost a decode.
  QSet<int> asked;
  b.setIconProvider([&asked](int fileId) {
    asked.insert(fileId);
    return QPixmap();
  });
  b.initialise();

  CHECK(b.rowCount() == 500);
  CHECK(b.countText() == U("500 VON 1200 SETS"));
  CHECK(asked.isEmpty());
  b.grab();
  CHECK(!asked.isEmpty() && asked.size() < 40);
  b.iconReady(4001);                                   // must not crash, with or without rows

  b.setMode(ItemBrowser::Items);
  CHECK(b.rowCount() == 500);
  CHECK(b.countText() == U("500 VON 99884 TREFFERN"));
}

// --- "Zuletzt" -------------------------------------------------------------------------------------
void testRecents(const QString& ini)
{
  Stub db;
  {
    ItemBrowser b;
    b.setSettingsPath(ini);
    b.setRunner(db.runner());
    b.initialise();
    b.showRecents(true);
    CHECK(b.rowCount() == 0 && !b.emptyText().isEmpty() && b.emptyText() != U(kNothing));
    b.showRecents(false);
    CHECK(b.rowCount() == 3);

    b.activateRow(2);                                  // Überwurf
    b.activateRow(0);                                  // Schlachtrüstung, Normal
    b.activateVariant(3);                              // ... Mythisch
    b.activateRow(2);                                  // Überwurf again: moves up, not twice
    b.showRecents(true);
    CHECK(b.rowCount() == 3);
    CHECK(b.rowTitle(0) == U("Überwurf der Prüfung"));
    CHECK(b.rowDetail(1) == U("Gewölbe der Bewährung · Mythisch · 3 Teile"));
    CHECK(b.rowDetail(2) == U("Gewölbe der Bewährung · Normal · 3 Teile"));
    CHECK(b.countText() == U("3 ZULETZT"));

    // Typing leaves the view.
    b.setSearchText(U("glut"));
    CHECK(b.rowCount() == 1 && b.rowTitle(0) == U("Glutgladiatorenplatte"));
    b.setSearchText(QString());

    b.setMode(ItemBrowser::Items);
    b.activateRow(6);                                  // the blade
    b.showRecents(true);
    CHECK(b.rowCount() == 1 && b.rowTitle(0) == U("Dal'Test-Klinge"));   // items and sets apart
  }

  // A new browser on the same ini: it is still there, and a recent variant is put on as that
  // variant.
  ItemBrowser b;
  b.setSettingsPath(ini);
  b.setRunner(db.runner());
  b.initialise();
  Heard heard;
  heard.listen(b);
  b.showRecents(true);
  CHECK(b.rowCount() == 3);
  b.activateRow(1);
  CHECK(heard.pieceSignals == 1 && heard.pieces.size() == 3 && heard.pieces[0].modifierId == 3);
  CHECK(heard.title == U("Schlachtrüstung des unbeugsamen Prüfsteinwächters (Mythisch)"));

  // Twenty are kept, no more.
  db.extraItems = 30;
  b.showRecents(false);
  b.setMode(ItemBrowser::Items);
  for (int i = 0; i < 30; ++i)
    b.activateRow(i);
  b.showRecents(true);
  CHECK(b.rowCount() == 20);
}

// --- game data without the wardrobe tables -----------------------------------------------------------
void testLegacy(const QString& ini)
{
  Stub db;
  db.wardrobe = false;
  ItemBrowser b;
  b.setSettingsPath(ini);
  b.setRunner(db.runner());
  b.initialise();
  Heard heard;
  heard.listen(b);

  CHECK(b.mode() == ItemBrowser::Sets);
  CHECK(b.rowCount() == 1 && b.rowTitle(0) == U("Altes Prüfornat"));
  CHECK(b.rowDetail(0) == U("3 Teile"));
  b.activateRow(0);
  CHECK(heard.pieceSignals == 1 && heard.pieces.size() == 3 && heard.pieces[1].itemId == 900102);
  CHECK(heard.pieces.size() == 3 && heard.pieces[1].modifierId == 0);
  CHECK(b.variantLabels().isEmpty());
  CHECK(!db.seen.contains(QStringLiteral("sets")) && !db.seen.contains(QStringLiteral("variants")));

  // The filters these tables cannot answer are switched off and say why; in the item list
  // the expansion filter works as ever.
  QComboBox* cls = nullptr;
  for (QComboBox* c : b.findChildren<QComboBox*>())
    if (c->findText(U("Krieger")) >= 0)
      cls = c;
  CHECK(cls && !cls->isEnabled() && !cls->toolTip().isEmpty());
  b.setMode(ItemBrowser::Items);
  for (CheckCombo* c : b.findChildren<CheckCombo*>())
    CHECK(c->isEnabled());
}

}  // namespace

int main(int argc, char** argv)
{
  QApplication app(argc, argv);
  typo::loadFonts();
  app.setStyleSheet(Theme::sheet());

  // "Zuletzt" writes an ini; each case gets its own, in a folder that goes away afterwards.
  QTemporaryDir dir;
  CHECK(dir.isValid());
  auto ini = [&dir](const char* name) { return QDir(dir.path()).filePath(QLatin1String(name)); };

  testSets(ini("sets.ini"));
  testSearch(ini("search.ini"));
  testItems(ini("items.ini"));
  testCap(ini("cap.ini"));
  testRecents(ini("recents.ini"));
  testLegacy(ini("legacy.ini"));

  if (failures == 0)
    std::printf("browsertest: all checks passed\n");
  else
    std::printf("browsertest: %d check(s) FAILED\n", failures);
  return failures;
}
