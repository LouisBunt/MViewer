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
// hit, that a double click dresses once -- and dresses what was clicked, although the rows
// move between its two halves --, that every filter reaches the query, that an id typed digit
// by digit ends on its set, that an empty answer says what to try instead, that 500 of 1200 is
// said out loud, and that "Zuletzt" survives a restart.
//
//   browsertest
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <cstdio>
#include <initializer_list>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPixmap>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QThread>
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
  { 120, "Überwurf der Prüfung", "", "", 0, 0, 0 },
  // Another class's set (mask 2), and a second family: two sets with chips are what it takes
  // for a click on one to move the other's rows.
  { 140, "Lichtbringerornat", "Übungssaison 1", "Normal", 2, 0, 0 },
  { 141, "Lichtbringerornat", "Übungssaison 1", "Heroisch", 2, 140, 1 }
};
// The game's order within a family, as catalog:variants would return it.
const int kVariantOrder[] = { 101, 100, 102, 103, 110, 120, 140, 141 };
const StubItem kItems[] = {
  { 900101, "Krone des unbeugsamen Prüfsteinwächters", 4, 76, 1, 11 },
  { 900102, "Schulterstücke des unbeugsamen Prüfsteinwächters", 4, 76, 3, 12 },
  { 900103, "Brustplatte des unbeugsamen Prüfsteinwächters", 4, 76, 5, 13 },
  { 900105, "Helm der Prüfung", 3, 40, 1, 11 },
  { 900106, "Nachbildung der Wächterkrone", 2, 1, 1, 11 },
  { 900201, "Glutgladiatorenhelm", 4, 700, 1, 21 },
  { 900301, "Dal'Test-Klinge", 4, 63, 13, 44 }
};
// In no set, and its id is how the id of the first item above begins: see Stub::shortIdItem.
const StubItem kShortIdItem = { 90010, "Kurzklinge der Probe", 2, 10, 13, 45 };

class Stub
{
public:
  bool wardrobe = true;
  // Pads the answers to test the cap: that many generated rows on top of the fixed ones.
  int extraSets = 0;
  int extraItems = 0;
  int itemTotal = -1;                 // what COUNT(*) answers; -1 = the rows there are
  bool shortIdItem = false;           // adds kShortIdItem to the items
  bool oldSparse = false;             // ItemSparse as in the 9.2/10.x definitions: names only
  QStringList seen;                   // the name tags, in order
  QString lastSets;                   // the last catalog:sets statement, whole
  QString lastItems;                  // the last catalog:items statement, whole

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
  // The needles of the name search: each "LIKE '%word%' ESCAPE" of an item statement. SQL
  // would apply them; the stub has to, or every search would find everything.
  static QStringList needles(const QString& sql)
  {
    QStringList out;
    // The WHERE only: the ORDER BY ranks with further LIKEs on the same column.
    QRegularExpressionMatchIterator it = QRegularExpression(
      QStringLiteral(" LIKE '%([^%']+)%' ESCAPE"))
        .globalMatch(sql.left(sql.indexOf(QLatin1String(" ORDER BY "))));
    while (it.hasNext())
      out << it.next().captured(1).toLower();
    return out;
  }

  QVector<StubItem> allItems() const
  {
    QVector<StubItem> out;
    for (const StubItem& i : kItems)
      out.push_back(i);
    if (shortIdItem)
      out.push_back(kShortIdItem);
    return out;
  }

  QStringList setRow(const StubSet& s) const
  {
    return row({n(s.id), U(s.name), U(s.group), U(s.variant), n(s.mask), n(11), n(s.parent)});
  }
  // Quality and level only when the statement selects them: on a table without those
  // columns the catalogue selects "not known" instead, -1 and 0.
  QStringList itemRow(const StubItem& i, const QString& sql) const
  {
    return row({n(i.id), U(i.name),
                sql.contains(QLatin1String("ItemSparse.OverallQualityID,")) ? n(i.quality) : n(-1),
                sql.contains(QLatin1String("ItemSparse.ItemLevel,")) ? n(i.level) : n(0),
                n(i.type)});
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
      if (sql.contains(QLatin1String("ItemSparse"))) {
        out << row({n(0), U("ID"), U("int32"), n(0), QString(), n(1)})
            << row({n(1), U("Display_Lang"), U("text"), n(0), QString(), n(0)});
        if (!oldSparse)
          for (const char* c : {"ExpansionID", "OverallQualityID", "ItemLevel"})
            out << row({n(2), U(c), U("int32"), n(0), QString(), n(0)});
      }
    } else if (tag == QLatin1String("probe-sets") || tag == QLatin1String("probe-set-items")) {
      out << row({n(1)});
    } else if (tag == QLatin1String("sets")) {
      lastSets = sql;
      // The catalogue checks the words itself. Of SQL's own filters only the class is
      // emulated; the others are checked on the statement (lastSets).
      const int classBit = after(sql, "(s.ClassMask = 0 OR (s.ClassMask &");
      for (const StubSet& s : kSets)
        if (s.parent == 0 && (classBit < 0 || s.mask == 0 || (s.mask & classBit) != 0))
          out << setRow(s);
      // The generated rows come last, so the fixed ones keep their places at the top.
      for (int i = extraSets; i > 0; --i)
        out << row({n(5000 + i), U("Übungsset Nummer %1").arg(i), U("Serienprüfung"), QString(),
                    n(0), n(11), n(0)});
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
      // base, how many sets hang off it
      for (int base : inList(sql, "s.ParentTransmogSetID")) {
        int below = 0;
        for (const StubSet& s : kSets)
          if (s.parent == base)
            ++below;
        if (below > 0)
          out << row({n(base), n(below)});
      }
    } else if (tag == QLatin1String("set-parent")) {
      for (const StubSet& s : kSets)
        if (s.id == after(sql, "WHERE ID ="))
          out << row({n(s.parent)});
    } else if (tag == QLatin1String("variants")) {
      const int base = after(sql, "(s.ID =");
      // The game's order within the family: Schlachtzugsbrowser, Normal, Heroisch, Mythisch.
      for (int id : kVariantOrder)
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
      // A generated set is its one piece: it can be put on, so a click that lands on such a
      // row by mistake does not go unnoticed.
      if (set >= 5000)
        out << row({n(5), n(900103), n(0), n(7200), n(4000 + set % 7), U(kItems[2].name)});
    } else if (tag == QLatin1String("items") || tag == QLatin1String("items-count")
               || tag == QLatin1String("same-look")) {
      if (tag == QLatin1String("items"))
        lastItems = sql;
      const QStringList words = needles(sql);
      const int onlyId = after(sql, "ItemSparse.ID =");
      // Typed digits ask for "this id OR this number in the name"; a link for the id alone.
      const bool idOrName = sql.contains(QStringLiteral("(ItemSparse.ID = %1 OR ").arg(onlyId));
      const int look = after(sql, "m.ItemAppearanceID =");
      catalog::Rows rows;
      for (const StubItem& i : allItems()) {
        const QString name = U(i.name).remove(QLatin1Char('\'')).toLower();
        bool named = true;
        for (const QString& w : words)
          named = named && name.contains(w);
        const bool ok = (idOrName ? (i.id == onlyId || named)
                                  : ((onlyId < 0 || i.id == onlyId) && named))
                        && (look < 0 || i.look == look);
        if (ok)
          rows << itemRow(i, sql);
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
        for (const StubItem& i : allItems())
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

// --- the mouse, the way the window system hands it out ---------------------------------------------
// Each event goes to the widget that lies under the point at that moment, a release to the
// widget that took the press. A double click is a press, a release, a MouseButtonDblClick and
// a release -- and between its two halves the rows may have moved. A test that emits the
// view's own signals can never see that.
void settle()
{
  QCoreApplication::processEvents();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QCoreApplication::processEvents();
}

QWidget* under(QWidget* top, const QPoint& global)
{
  QWidget* w = top->childAt(top->mapFromGlobal(global));
  return w ? w : top;
}

void mouse(QWidget* w, QEvent::Type type, const QPoint& global)
{
  QMouseEvent e(type, w->mapFromGlobal(global), global, Qt::LeftButton,
                type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(w, &e);
}

void clickAt(QWidget* top, const QPoint& global)
{
  QWidget* w = under(top, global);
  mouse(w, QEvent::MouseButtonPress, global);
  mouse(w, QEvent::MouseButtonRelease, global);
  settle();
}

void doubleClickAt(QWidget* top, const QPoint& global)
{
  clickAt(top, global);
  QWidget* w = under(top, global);                     // may be another widget by now
  mouse(w, QEvent::MouseButtonDblClick, global);
  mouse(w, QEvent::MouseButtonRelease, global);
  settle();
}

QListWidgetItem* rowNamed(QListWidget* list, const QString& title)
{
  for (int i = 0; list && i < list->count(); ++i)
    if (list->item(i)->text() == title)
      return list->item(i);
  return nullptr;
}

QCheckBox* checkBox(ItemBrowser& b, const QString& part)
{
  for (QCheckBox* c : b.findChildren<QCheckBox*>())
    if (c->text().contains(part))
      return c;
  return nullptr;
}

// The multi-tick list that offers `entry`, and that entry's number among its ticks.
CheckCombo* checkCombo(ItemBrowser& b, const QString& entry, int* item)
{
  for (CheckCombo* c : b.findChildren<CheckCombo*>()) {
    const int at = c->findText(entry);
    if (at > 0) {
      *item = at - 1;                                  // row 0 is the one that clears the ticks
      return c;
    }
  }
  return nullptr;
}

// --- sets: the list, activation, variants ----------------------------------------------------------
void testSets(const QString& ini)
{
  Stub db;
  ItemBrowser b;
  b.setSettingsPath(ini);
  b.resize(240, 720);                                  // the column at its narrowest
  b.show();                                            // laid out for real: geometry is checked below
  Heard heard;
  heard.listen(b);

  // Before the database is there: no rows, no crash, and a line that says so.
  CHECK(b.rowCount() == 0);
  CHECK(!b.emptyText().isEmpty() && b.emptyText() != U(kNothing));
  b.setRunner(db.runner());
  CHECK(b.rowCount() == 0);
  b.initialise();

  // Sets is where it opens.
  CHECK(b.mode() == ItemBrowser::Sets);
  CHECK(b.rowCount() == 4);
  CHECK(b.countText() == U("4 SETS"));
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
  // Every chip lies inside its row. The row has to be as tall as the chips need at the width
  // the list really gives them; measured against the viewport it is a line short at this
  // width, and "Mythisch" is cut off.
  QCoreApplication::processEvents();
  for (QToolButton* chip : list->findChildren<QToolButton*>()) {
    CHECK(chip->height() >= met::hRow());
    CHECK(chip->parentWidget()->rect().contains(chip->geometry()));
  }
  // ... and at every other width the column can have. One width proves little: a row measured
  // against the wrong width comes out a line short only where a chip just fits the one and
  // not the other, and where that is depends on the labels, the font and the stylesheet.
  int cutOff = 0;
  for (int width = 220; width <= 340; width += 2) {
    b.resize(width, 720);
    settle();
    for (QToolButton* chip : list->findChildren<QToolButton*>())
      if (!chip->parentWidget()->rect().contains(chip->geometry()))
        ++cutOff;
  }
  CHECK(cutOff == 0);
  b.resize(240, 720);
  settle();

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

  // Where a single click already activates (a platform setting), one click arrives as a click
  // and then an activation of the same row: it dresses once. The real double click, with the
  // rows moving under it, is testDoubleClick's.
  QListWidgetItem* third = rowNamed(list, U("Überwurf der Prüfung"));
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
  CHECK(b.rowCount() == 4);

  // Nothing found says what else to try.
  b.setSearchText(U("gibtesnicht"));
  CHECK(b.rowCount() == 0);
  CHECK(b.countText() == U("0 SETS"));
  CHECK(b.emptyText() == U(kNothing));
  b.setSearchText(QString());
  CHECK(b.rowCount() == 4 && b.emptyText().isEmpty());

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

  // An id typed digit by digit passes through prefixes that are ids of their own. One that
  // names an item and no set takes the browser to Einzelteile -- and the next digit has to
  // bring it back, or the set the finished id belongs to is never shown.
  db.shortIdItem = true;
  b.setSearchText(QString());
  b.setSearchText(U("90010"));
  CHECK(b.mode() == ItemBrowser::Items);
  CHECK(b.rowCount() == 1 && b.rowTitle(0) == U("Kurzklinge der Probe"));
  b.setSearchText(U("900101"));
  CHECK(b.mode() == ItemBrowser::Sets);
  CHECK(b.rowCount() == 4);                            // the four tints this item is a piece of
  // The same after Enter, which answers the line a second time.
  b.setSearchText(U("90010"));
  press(search, Qt::Key_Return);
  CHECK(b.mode() == ItemBrowser::Items && heard.itemSignals == 1 && heard.itemId == 90010);
  b.setSearchText(U("glut"));
  CHECK(b.mode() == ItemBrowser::Sets && b.rowCount() == 1);
  // Einzelteile chosen by hand is another matter -- also when the browser was there already
  // of its own accord: that stays, whatever is typed.
  b.setSearchText(U("90010"));
  CHECK(b.mode() == ItemBrowser::Items);
  b.setMode(ItemBrowser::Items);
  b.setSearchText(U("900101"));
  CHECK(b.mode() == ItemBrowser::Items);
  CHECK(b.rowCount() == 1 && b.rowTitle(0) == U("Krone des unbeugsamen Prüfsteinwächters"));
  db.shortIdItem = false;
  b.setMode(ItemBrowser::Sets);
  b.setSearchText(QString());
}

// --- the filters -----------------------------------------------------------------------------------
// Each one has to arrive in the statement. The class is checked by what comes back; the
// others by the SQL the stub was sent, since the stub does not filter by them.
void testFilters(const QString& ini)
{
  Stub db;
  ItemBrowser b;
  b.setSettingsPath(ini);
  b.setRunner(db.runner());
  b.initialise();
  CHECK(b.rowCount() == 4);
  CHECK(!db.lastSets.contains(QLatin1String("ClassMask &")));
  CHECK(!db.lastSets.contains(QLatin1String("ExpansionID IN")));
  CHECK(!db.lastSets.contains(QLatin1String("s.Flags & 16")));

  // Klasse: the paladin's set goes, the sets for everyone stay.
  QComboBox* cls = nullptr;
  for (QComboBox* c : b.findChildren<QComboBox*>())
    if (c->findText(U("Krieger")) >= 0)
      cls = c;
  CHECK(cls != nullptr);
  if (cls) {
    CHECK(cls->itemText(0) == U("Alle Klassen") && cls->count() == 14);
    CHECK(cls->isEnabled());
    cls->setCurrentIndex(cls->findText(U("Krieger")));
    b.setSearchText(QString());                        // skip the pause a tick waits for
    CHECK(b.rowCount() == 3);
    CHECK(b.rowTitle(2) == U("Überwurf der Prüfung"));
    cls->setCurrentIndex(cls->findText(U("Paladin")));
    b.setSearchText(QString());
    CHECK(b.rowCount() == 2 && b.rowTitle(1) == U("Lichtbringerornat"));
    cls->setCurrentIndex(0);
    b.setSearchText(QString());
    CHECK(b.rowCount() == 4);
  }

  // PvP and Erweiterung, in the sets list.
  QCheckBox* pvp = checkBox(b, U("PvP"));
  CHECK(pvp != nullptr);
  if (pvp) {
    pvp->setChecked(true);
    b.setSearchText(QString());
    CHECK(db.lastSets.contains(QLatin1String("(s.Flags & 16) <> 0")));
    pvp->setChecked(false);
    b.setSearchText(QString());
    CHECK(!db.lastSets.contains(QLatin1String("s.Flags & 16")));
  }
  int legion = -1;
  CheckCombo* expansion = checkCombo(b, U("Legion"), &legion);
  CHECK(expansion != nullptr);
  if (expansion) {
    expansion->setChecked(legion, true);               // ExpansionID 6
    b.setSearchText(QString());
    CHECK(db.lastSets.contains(QLatin1String("s.ExpansionID IN (6)")));
  }

  // The item list: Erweiterung carries over, and it has four filters of its own.
  b.setMode(ItemBrowser::Items);
  CHECK(db.lastItems.contains(QLatin1String("ItemSparse.ExpansionID IN (6)")));
  CHECK(!db.lastItems.contains(QLatin1String("GROUP BY")));
  CHECK(!db.lastItems.contains(QLatin1String("OverallQualityID IN")));
  CHECK(!db.lastItems.contains(QLatin1String("SubclassID IN")));
  if (expansion)
    expansion->setChecked(legion, false);
  int head = -1, epic = -1, plate = -1;
  CheckCombo* slot = checkCombo(b, U("Kopf"), &head);
  CheckCombo* quality = checkCombo(b, U("Episch"), &epic);
  CheckCombo* armour = checkCombo(b, U("Platte"), &plate);
  QCheckBox* looks = checkBox(b, U("Je Aussehen"));
  CHECK(slot && quality && armour && looks);
  if (slot && quality && armour && looks) {
    slot->setChecked(head, true);                      // InventoryType 1
    b.setSearchText(QString());
    CHECK(db.lastItems.contains(QLatin1String("Item.InventoryType IN (1)")));
    CHECK(!db.lastItems.contains(QLatin1String("ExpansionID IN")));
    quality->setChecked(epic, true);                   // OverallQualityID 4
    b.setSearchText(QString());
    CHECK(db.lastItems.contains(QLatin1String("ItemSparse.OverallQualityID IN (4)")));
    armour->setChecked(plate, true);                   // armour subclass 4
    b.setSearchText(QString());
    CHECK(db.lastItems.contains(QLatin1String("Item.SubclassID IN (4)")));
    looks->setChecked(true);
    b.setSearchText(QString());
    CHECK(db.lastItems.contains(QLatin1String("GROUP BY")));
    // A tick by itself gets there too, after the pause it waits for.
    looks->setChecked(false);
    CHECK(db.lastItems.contains(QLatin1String("GROUP BY")));
    for (int i = 0; i < 100 && db.lastItems.contains(QLatin1String("GROUP BY")); ++i) {
      QThread::msleep(10);
      QCoreApplication::processEvents();
    }
    CHECK(!db.lastItems.contains(QLatin1String("GROUP BY")));
  }
}

// --- a double click --------------------------------------------------------------------------------
void testDoubleClick(const QString& ini)
{
  Stub db;
  db.extraSets = 30;                                   // rows below, however tall the chips come out
  ItemBrowser b;
  b.setSettingsPath(ini);
  b.resize(240, 720);
  b.show();
  b.setRunner(db.runner());
  b.initialise();
  Heard heard;
  heard.listen(b);
  auto* list = b.findChild<QListWidget*>();
  CHECK(list != nullptr);
  if (!list)
    return;
  settle();

  // The first set is selected and shows its chips. A double click on the set below them: its
  // first half dresses that set and takes the chips away, so every row from there on moves
  // up and a different set lies under the cursor for the second half. That one must not be
  // put on as well.
  b.activateRow(0);
  settle();
  CHECK(b.variantLabels().size() == 4);
  QListWidgetItem* glut = rowNamed(list, U("Glutgladiatorenplatte"));
  CHECK(glut != nullptr);
  if (glut) {
    const QRect at = list->visualItemRect(glut);
    CHECK(list->viewport()->rect().contains(at));
    const int before = heard.pieceSignals;
    doubleClickAt(&b, list->viewport()->mapToGlobal(at.center()));
    CHECK(list->visualItemRect(glut) != at);          // the rows did move
    CHECK(heard.pieceSignals == before + 1);
    CHECK(heard.title == U("Glutgladiatorenplatte (Gladiator)"));
  }

  // The same onto a set that has variants of its own: now its fresh chips may be what lies
  // under the cursor, and the second half would pick a tint nobody asked for.
  b.activateRow(0);
  settle();
  QListWidgetItem* light = rowNamed(list, U("Lichtbringerornat"));
  CHECK(light != nullptr);
  if (light) {
    const QRect at = list->visualItemRect(light);
    CHECK(list->viewport()->rect().contains(at));
    const int before = heard.pieceSignals;
    doubleClickAt(&b, list->viewport()->mapToGlobal(at.center()));
    CHECK(heard.pieceSignals == before + 1);
    CHECK(heard.title == U("Lichtbringerornat (Normal)"));
    CHECK(heard.pieces.size() == 3 && heard.pieces[0].modifierId == 0);
    CHECK(b.variantLabels() == (QStringList() << U("Normal") << U("Heroisch")));
  }

  // A chip itself. The second half of a double click does nothing there; a click of its own
  // -- however soon after -- chooses the variant.
  QToolButton* heroic = nullptr;
  for (QToolButton* chip : list->findChildren<QToolButton*>())
    if (chip->text() == U("Heroisch"))
      heroic = chip;
  CHECK(heroic != nullptr);
  if (heroic) {
    const QPoint at = heroic->mapToGlobal(heroic->rect().center());
    const int before = heard.pieceSignals;
    mouse(heroic, QEvent::MouseButtonDblClick, at);
    mouse(heroic, QEvent::MouseButtonRelease, at);
    settle();
    CHECK(heard.pieceSignals == before);
    mouse(heroic, QEvent::MouseButtonPress, at);
    mouse(heroic, QEvent::MouseButtonRelease, at);
    settle();
    CHECK(heard.pieceSignals == before + 1);
    CHECK(heard.pieces.size() == 3 && heard.pieces[0].modifierId == 1);
    CHECK(heard.title == U("Lichtbringerornat (Heroisch)"));
  }

  // Single items: one click puts it on, a double click does not put it on twice.
  b.setMode(ItemBrowser::Items);
  settle();
  QListWidgetItem* crown = rowNamed(list, U("Krone des unbeugsamen Prüfsteinwächters"));
  CHECK(crown != nullptr);
  if (crown) {
    doubleClickAt(&b, list->viewport()->mapToGlobal(list->visualItemRect(crown).center()));
    CHECK(heard.itemSignals == 1 && heard.itemId == 900101);
    // ... and the view is not left waiting for a release: the next click is a click.
    QListWidgetItem* helm = rowNamed(list, U("Helm der Prüfung"));
    CHECK(helm != nullptr);
    if (helm)
      clickAt(&b, list->viewport()->mapToGlobal(list->visualItemRect(helm).center()));
    CHECK(heard.itemSignals == 2 && heard.itemId == 900105);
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
  CHECK(b.rowDetail(0) == U("Stufe 76 · Aussehen 3×"));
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
  // The segment that is already lit leads back to the list the search box describes.
  QToolButton* segment = nullptr;
  if (auto* bar = b.findChild<SegmentedBar*>())
    for (QToolButton* t : bar->findChildren<QToolButton*>())
      if (t->text() == U("Einzelteile"))
        segment = t;
  CHECK(segment != nullptr);
  if (segment)
    segment->click();
  CHECK(b.mode() == ItemBrowser::Items && b.rowCount() == 7);
  CHECK(list && list->item(0)->text() == U("KOPF"));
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
  db.extraSets = 1196;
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
    CHECK(b.rowCount() == 4);

    b.activateRow(2);                                  // Überwurf
    b.activateRow(0);                                  // Schlachtrüstung, Normal
    b.activateVariant(3);                              // ... Mythisch
    b.activateRow(2);                                  // Überwurf again: moves up, not twice
    b.showRecents(true);
    CHECK(b.rowCount() == 3);
    CHECK(b.rowTitle(0) == U("Überwurf der Prüfung"));
    CHECK(b.rowDetail(1) == U("Gewölbe der Bewährung · Mythisch · 3 Teile"));
    CHECK(b.rowDetail(2) == U("Gewölbe der Bewährung · Normal · 3 Teile"));
    CHECK(b.countText() == U("3 ZULETZT ANGELEGT"));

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

  // The same definitions give ItemSparse the names and nothing else. The list then does
  // without quality and level instead of asking for columns that are not there.
  db.oldSparse = true;
  b.setSearchText(QString());
  CHECK(b.rowCount() == 7);
  CHECK(!db.lastItems.contains(QLatin1String("OverallQualityID")));
  CHECK(!db.lastItems.contains(QLatin1String("ItemLevel")));
  CHECK(b.rowDetail(0) == U("Aussehen 3×"));          // no "Stufe": the level is not known
  int epic = -1;
  if (CheckCombo* quality = checkCombo(b, U("Episch"), &epic)) {
    quality->setChecked(epic, true);
    b.setSearchText(QString());
    CHECK(b.rowCount() == 7 && !db.lastItems.contains(QLatin1String("OverallQualityID")));
  }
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
  testFilters(ini("filters.ini"));
  testDoubleClick(ini("doubleclick.ini"));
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
