#include "GameColours.h"
#include "Theme.h"
#include "UiKit.h"
#include "ItemBrowser.h"

#include <map>
#include <utility>
#include <vector>

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QSettings>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
// A list this long has to be capped: 139k rows would take longer to build as widgets than
// the query takes to run, and nobody scrolls that far. The footer says what was cut.
const int kMaxRows = 500;
// "Zuletzt" is a memory aid, not a history.
const int kMaxRecents = 20;
// More sets than this in one context menu is a list, not a menu.
const int kMaxSetActions = 8;

const char* const kSettingsFile = "userSettings/qt-frontend.ini";
const char* const kRecentSets = "itembrowser/recentSets";
const char* const kRecentItems = "itembrowser/recentItems";

// Item.InventoryType -> label. Only the slots that carry an appearance are offered;
// trinkets, rings and bags have nothing to show.
const struct { const char* label; const char* types; } kSlots[] = {
  { "Alle Slots",   ""            },
  { "Kopf",         "1"           },
  { "Schulter",     "3"           },
  { "Hemd",         "4"           },
  { "Brust",        "5,20"        },   // 20 = robe, same slot
  { "Gürtel",       "6"           },
  { "Beine",        "7"           },
  { "Füße",         "8"           },
  { "Armschienen",  "9"           },
  { "Hände",        "10"          },
  { "Umhang",       "16"          },
  { "Wappenrock",   "19"          },
  { "Einhandwaffe", "13,21,22"    },
  { "Zweihandwaffe","17"          },
  { "Schild",       "14"          },
  { "Distanzwaffe", "15,25,26"    },
  { "Nebenhand",    "23"          }
};

// ItemSparse.ExpansionID. -3 is the "not tied to an expansion" sentinel the data uses.
const struct { const char* label; int id; } kExpansions[] = {
  { "Alle Erweiterungen", -99 },
  { "Ohne Zuordnung",      -3 },
  { "Classic",              0 },
  { "Burning Crusade",      1 },
  { "Wrath of the Lich King", 2 },
  { "Cataclysm",            3 },
  { "Mists of Pandaria",    4 },
  { "Warlords of Draenor",  5 },
  { "Legion",               6 },
  { "Battle for Azeroth",   7 },
  { "Shadowlands",          8 },
  { "Dragonflight",         9 },
  { "The War Within",      10 },
  { "Midnight",            11 }
};

// Item.ClassID 4 is armour; SubclassID then says which material. Weapons and everything
// else fall under "Alle Arten".
//
// -99 follows kExpansions' sentinel convention. Miscellaneous armour (ClassID 4,
// SubclassID 0: rings, trinkets, cloaks) is deliberately not offered as its own entry --
// it is not an armour class a player thinks in.
const struct { const char* label; int subclass; } kArmorClasses[] = {
  { "Alle Arten", -99 },
  { "Stoff",        1 },
  { "Leder",        2 },
  { "Kette",        3 },
  { "Platte",       4 }
};

const struct { const char* label; int id; } kQualities[] = {
  { "Alle Qualitäten", -1 },
  { "Schlecht",         0 },
  { "Gewöhnlich",       1 },
  { "Ungewöhnlich",     2 },
  { "Selten",           3 },
  { "Episch",           4 },
  { "Legendär",         5 },
  { "Artefakt",         6 },
  { "Erbstück",         7 }
};

// ChrClasses.ID, alphabetical in German: the list is read, not known by number. The names
// are fixed here rather than read from the database so the filter says the same on every
// client language, like the three tables above.
const struct { const char* label; int id; } kClasses[] = {
  { "Alle Klassen",   0 },
  { "Dämonenjäger",  12 },
  { "Druide",        11 },
  { "Hexenmeister",   9 },
  { "Jäger",          3 },
  { "Krieger",        1 },
  { "Magier",         8 },
  { "Mönch",         10 },
  { "Paladin",        2 },
  { "Priester",       5 },
  { "Rufer",         13 },
  { "Schamane",       7 },
  { "Schurke",        4 },
  { "Todesritter",    6 }
};

// What a list entry is, and where its data sits. Everything a row needs to be drawn travels
// on the row; what it needs to be ACTED on is an index into the browser's hit vectors.
enum { kRoleKind = Qt::UserRole, kRoleIndex, kRoleDetail, kRoleDetailParts, kRoleIcon, kRoleColour };
enum RowKind { kHeading, kSetRow, kItemRow, kChipsRow };

int kindOf(const QListWidgetItem* item)
{
  return item ? item->data(kRoleKind).toInt() : kHeading;
}

bool isRow(const QListWidgetItem* item)
{
  const int k = kindOf(item);
  return k == kSetRow || k == kItemRow;
}

QString utf8(const char* s) { return QString::fromUtf8(s); }

// Item.InventoryType -> the heading the item is filed under. Built from kSlots so the
// grouping and the filter dropdown can never drift apart.
const QHash<int, QString>& slotHeadings()
{
  static const QHash<int, QString> map = [] {
    QHash<int, QString> m;
    for (const auto& s : kSlots) {
      const QString types = QString::fromLatin1(s.types);
      if (types.isEmpty())
        continue;                       // the "Alle Slots" entry has no type of its own
      for (const QString& t : types.split(',', QString::SkipEmptyParts))
        m.insert(t.toInt(), QString::fromUtf8(s.label));
    }
    return m;
  }();
  return map;
}

// The order headings appear in: the same order as the filter dropdown, which runs
// head to foot and then weapons -- how someone dresses a character.
int slotRank(const QString& heading)
{
  for (int i = 0; i < (int)(sizeof(kSlots) / sizeof(kSlots[0])); ++i)
    if (heading == QString::fromUtf8(kSlots[i].label))
      return i;
  return 999;
}

QString setTitle(const catalog::SetHit& hit)
{
  return hit.variant.isEmpty() ? hit.name
                               : QString::fromUtf8("%1 (%2)").arg(hit.name, hit.variant);
}

const char* const kDot = " · ";

// "Gruppe · Variante · 9 Teile", without the parts a set does not have.
QStringList setDetailParts(const catalog::SetHit& hit)
{
  QStringList parts;
  if (!hit.group.isEmpty())
    parts << hit.group;
  if (!hit.variant.isEmpty())
    parts << hit.variant;
  parts << (hit.pieceCount == 1 ? utf8("1 Teil") : utf8("%1 Teile").arg(hit.pieceCount));
  return parts;
}

QString setDetail(const catalog::SetHit& hit)
{
  return setDetailParts(hit).join(utf8(kDot));
}

// That line in a column too narrow for it. What goes first is what helps least in telling two
// rows apart: the piece count, then the end of the raid's name. The variant stays whole --
// it is the only difference between two tints of one set.
QString fitDetail(const QStringList& parts, const QString& whole, const QFontMetrics& fm, int width)
{
  if (fm.horizontalAdvance(whole) <= width || parts.size() < 2)
    return fm.elidedText(whole, Qt::ElideRight, width);
  const QString dot = utf8(kDot);
  QStringList kept = parts;
  if (kept.size() >= 3) {
    kept.removeLast();
    const QString shorter = kept.join(dot);
    if (fm.horizontalAdvance(shorter) <= width)
      return shorter;
  }
  const QString tail = dot + kept.last();
  kept.removeLast();
  const int tailWidth = fm.horizontalAdvance(tail);
  if (tailWidth + ui::px(48) > width)
    return fm.elidedText(whole, Qt::ElideRight, width);
  return fm.elidedText(kept.join(dot), Qt::ElideRight, width - tailWidth) + tail;
}

// Kept short enough for the column at its default width; the tooltip says it in full, and
// carries the id.
QString itemDetail(const catalog::ItemHit& hit)
{
  QStringList parts;
  if (hit.itemLevel > 1)
    parts << utf8("Stufe %1").arg(hit.itemLevel);
  if (hit.sameLookCount > 1)
    parts << utf8("Aussehen %1×").arg(hit.sameLookCount);
  return parts.join(utf8(kDot));
}

QString itemToolTip(const catalog::ItemHit& hit)
{
  QString tip = utf8("%1\nItem %2").arg(hit.name, QString::number(hit.itemId));
  if (hit.sameLookCount > 1)
    tip += utf8("\n%1 Items teilen dieses Aussehen").arg(hit.sameLookCount);
  return tip;
}

// --- one entry of "Zuletzt" <-> one string in the ini ---------------------------------------------
QString toEntry(const catalog::SetHit& hit)
{
  QJsonObject o;
  o.insert(QStringLiteral("id"), hit.id);
  o.insert(QStringLiteral("legacy"), hit.legacy);
  o.insert(QStringLiteral("name"), hit.name);
  o.insert(QStringLiteral("group"), hit.group);
  o.insert(QStringLiteral("variant"), hit.variant);
  o.insert(QStringLiteral("pieces"), hit.pieceCount);
  o.insert(QStringLiteral("icon"), hit.iconFileId);
  return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QString toEntry(const catalog::ItemHit& hit)
{
  QJsonObject o;
  o.insert(QStringLiteral("id"), hit.itemId);
  o.insert(QStringLiteral("name"), hit.name);
  o.insert(QStringLiteral("quality"), hit.quality);
  o.insert(QStringLiteral("level"), hit.itemLevel);
  o.insert(QStringLiteral("type"), hit.invType);
  o.insert(QStringLiteral("icon"), hit.iconFileId);
  return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QJsonObject fromEntry(const QString& entry)
{
  return QJsonDocument::fromJson(entry.toUtf8()).object();
}

// --- FlowLayout ---------------------------------------------------------------------------------
// Lays its widgets out like words in a paragraph. The variant chips need it: four of them fit
// on one line in English and not in German ("Schlachtzugsbrowser"), and Qt ships no layout
// that wraps.
class FlowLayout : public QLayout
{
public:
  FlowLayout(QWidget* parent, int gap) : QLayout(parent), gap_(gap) {}
  ~FlowLayout() override
  {
    while (QLayoutItem* item = takeAt(0))
      delete item;
  }

  void addItem(QLayoutItem* item) override { items_.push_back(item); }
  int count() const override { return items_.size(); }
  QLayoutItem* itemAt(int i) const override { return items_.value(i); }
  QLayoutItem* takeAt(int i) override
  {
    return (i >= 0 && i < items_.size()) ? items_.takeAt(i) : nullptr;
  }
  Qt::Orientations expandingDirections() const override { return Qt::Orientations(); }
  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int width) const override { return place(QRect(0, 0, width, 0), false); }
  QSize sizeHint() const override { return minimumSize(); }
  QSize minimumSize() const override
  {
    QSize s;
    for (const QLayoutItem* item : items_)
      s = s.expandedTo(item->minimumSize());
    const QMargins m = contentsMargins();
    return s + QSize(m.left() + m.right(), m.top() + m.bottom());
  }
  void setGeometry(const QRect& rect) override
  {
    QLayout::setGeometry(rect);
    place(rect, true);
  }

private:
  // Returns the height used; moves the widgets only when `apply`.
  int place(const QRect& rect, bool apply) const
  {
    const QMargins m = contentsMargins();
    const QRect area = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
    int x = area.x();
    int y = area.y();
    int lineHeight = 0;
    for (QLayoutItem* item : items_) {
      const QSize want = item->sizeHint();
      if (x > area.x() && x + want.width() > area.right() + 1) {
        x = area.x();
        y += lineHeight + gap_;
        lineHeight = 0;
      }
      if (apply)
        item->setGeometry(QRect(QPoint(x, y), want));
      x += want.width() + gap_;
      lineHeight = qMax(lineHeight, want.height());
    }
    return y + lineHeight - rect.y() + m.bottom();
  }

  QVector<QLayoutItem*> items_;
  int gap_;
};

// --- RowDelegate --------------------------------------------------------------------------------
// Two lines beside a 32 px icon: the name, and under it what places the thing -- raid, variant
// and piece count for a set, level and shared look for an item. A plain list entry has one line and a
// 16 px icon, and one line is what made every set look like every other.
//
// The icon is asked for while painting, so only rows that are actually on screen ever cause a
// texture to be decoded.
class RowDelegate : public QStyledItemDelegate
{
public:
  RowDelegate(const std::function<QPixmap(int)>* icons, QObject* parent)
    : QStyledItemDelegate(parent), icons_(icons) {}

  static int iconSize() { return ui::px(32); }
  // Without a provider there are no icons to wait for (the feature is switched off, or the
  // game data has none): the rows then do without the column instead of showing empty tiles.
  static bool hasIcons(const std::function<QPixmap(int)>* icons) { return icons && *icons; }
  // Where a row's text starts; the chips line up with it.
  static int textIndent(const std::function<QPixmap(int)>* icons)
  {
    return met::sp(met::Gap) + (hasIcons(icons) ? iconSize() + met::sp(met::Gap) : 0);
  }

  QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override
  {
    const QVariant fixed = index.data(Qt::SizeHintRole);
    if (fixed.isValid())
      return fixed.toSize();
    return QSize(0, index.data(kRoleKind).toInt() == kHeading ? met::hRow() : met::hRow2());
  }

  void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override
  {
    const int kind = index.data(kRoleKind).toInt();
    if (kind == kChipsRow)
      return;                             // the row's widget draws itself

    const QRect r = option.rect.adjusted(met::sp(met::Gap), 0, -met::sp(met::Gap), 0);
    p->save();
    if (kind == kHeading) {
      QFont f = typo::font(typo::Caption);
      p->setFont(f);
      p->setPen(QColor(tok::fgMuted));
      p->drawText(r.adjusted(0, 0, 0, -met::sp(met::Snug)), Qt::AlignLeft | Qt::AlignBottom,
                  QFontMetrics(f).elidedText(index.data(Qt::DisplayRole).toString(),
                                             Qt::ElideRight, r.width()));
      p->restore();
      return;
    }

    // Ground, hover and selection come from the one stylesheet: the style draws an entry
    // that has neither text nor icon, and the content goes on top.
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    opt.text.clear();
    opt.icon = QIcon();
    const QWidget* w = option.widget;
    (w ? w->style() : QApplication::style())->drawControl(QStyle::CE_ItemViewItem, &opt, p, w);

    const bool icons = hasIcons(icons_);
    const int size = iconSize();
    const QRect iconRect(r.left(), r.top() + (r.height() - size) / 2, size, size);
    const int fileId = index.data(kRoleIcon).toInt();
    const QPixmap pm = (fileId != 0 && icons) ? (*icons_)(fileId) : QPixmap();
    p->setRenderHint(QPainter::Antialiasing, true);
    p->setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (!icons) {
      // no column at all
    } else if (pm.isNull()) {
      // Not decoded yet, or the item has none: an empty tile keeps the text column straight.
      p->setPen(QColor(tok::lineBorder));
      p->setBrush(QColor(tok::bgRaised));
      p->drawRoundedRect(QRectF(iconRect).adjusted(0.5, 0.5, -0.5, -0.5), met::rCtl(), met::rCtl());
    } else {
      p->drawPixmap(iconRect, pm);
      p->setPen(QColor(tok::lineBorder));
      p->setBrush(Qt::NoBrush);
      p->drawRect(QRectF(iconRect).adjusted(0.5, 0.5, -0.5, -0.5));
    }

    const QFont titleFont = typo::font(typo::Strong);
    const QFont detailFont = typo::font(typo::Small);
    const QFontMetrics tfm(titleFont);
    const QFontMetrics dfm(detailFont);
    const QString detail = index.data(kRoleDetail).toString();
    const QRect text = r.adjusted(icons ? size + met::sp(met::Gap) : 0, 0, 0, 0);
    const int block = tfm.height() + (detail.isEmpty() ? 0 : met::sp(met::Tight) + dfm.height());
    int y = text.top() + (text.height() - block) / 2;

    const QColor colour = index.data(kRoleColour).value<QColor>();
    p->setFont(titleFont);
    p->setPen(colour.isValid() ? colour : QColor(tok::fgText));
    p->drawText(QRect(text.left(), y, text.width(), tfm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                tfm.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, text.width()));
    if (!detail.isEmpty()) {
      y += tfm.height() + met::sp(met::Tight);
      p->setFont(detailFont);
      p->setPen(QColor(tok::fgMuted));
      p->drawText(QRect(text.left(), y, text.width(), dfm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                  fitDetail(index.data(kRoleDetailParts).toStringList(), detail, dfm, text.width()));
    }
    p->restore();
  }

private:
  const std::function<QPixmap(int)>* icons_;
};

}  // namespace

ItemBrowser::ItemBrowser(QWidget* parent)
  : QWidget(parent), settingsPath_(QString::fromLatin1(kSettingsFile))
{
  setAttribute(Qt::WA_StyledBackground, true);
  setProperty("role", "panel");

  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(met::sp(met::Pad), 0, met::sp(met::Pad), met::sp(met::Gap));
  col->setSpacing(met::sp(met::Gap));

  // Sets | Einzelteile. Sets first: a costume starts with a set, and the single pieces are
  // what one swaps afterwards.
  modeBar_ = new SegmentedBar(SegmentedBar::Radio);
  modeBar_->addSegment(utf8("Sets"), QString(),
                       utf8("Ganze Sets wie in der Garderobe des Spiels"));
  modeBar_->addSegment(utf8("Einzelteile"), QString(), utf8("Einzelne Items aller Slots"));
  // The two halves share the column's width; left to their own size they huddle on the left.
  for (QToolButton* b : modeBar_->findChildren<QToolButton*>())
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  connect(modeBar_, &SegmentedBar::activated, this, [this](int index) {
    const Mode picked = index == 0 ? Sets : Items;
    // "Gleiches Aussehen" replaces the list without changing sides. A click on the segment
    // that is already lit then still means "show me this list", and is the obvious way back.
    const bool back = picked == mode_ && sameLook_;
    setMode(picked);
    if (back)
      refresh();
  });
  col->addWidget(modeBar_);

  search_ = new SearchField(utf8("Name, ID oder Wowhead-Link …"));
  search_->setAccessibleName(utf8("Sets und Items suchen"));
  search_->installEventFilter(this);
  // Typing filters once it pauses (SearchField waits); Enter skips the wait, and when the
  // search NAMED one thing, opens it: "type the name, press Enter" is then the whole workflow.
  connect(search_, &SearchField::searchChanged, this, [this](const QString& text) {
    // The pause after typing also runs out after Enter, which has already answered this very
    // text; a second refresh would only throw away the selection and its chips.
    if (text != searched_ || recents_->isChecked())
      searchEdited();
  });
  connect(search_, &QLineEdit::returnPressed, this, [this]() {
    searchEdited();
    if (rowCount() == 1)
      activateRow(0);
  });
  col->addWidget(search_);

  // A tick waits for the same pause as typing, so ticking three qualities in a row runs one
  // query, not three.
  filterDelay_ = new QTimer(this);
  filterDelay_->setSingleShot(true);
  filterDelay_->setInterval(200);
  connect(filterDelay_, &QTimer::timeout, this, [this]() { refresh(); });
  auto filterChanged = [this]() { filterDelay_->start(); };

  class_ = uikit::wideCombo();
  for (const auto& c : kClasses)
    class_->addItem(utf8(c.label), c.id);
  class_->setAccessibleName(utf8("Klasse"));
  connect(class_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, filterChanged);
  col->addWidget(class_);

  // Each list takes several ticks. The "Alle ..." entry of each table is not a tick of its
  // own: it becomes the text of the empty list and the row that clears it.
  slot_ = new CheckCombo(utf8(kSlots[0].label), utf8("Slots"));
  for (const auto& s : kSlots)
    if (*s.types)
      slot_->addCheckItem(utf8(s.label), QString::fromLatin1(s.types));

  expansion_ = new CheckCombo(utf8(kExpansions[0].label), utf8("Erweiterungen"));
  for (const auto& e : kExpansions)
    if (e.id != -99)
      expansion_->addCheckItem(utf8(e.label), e.id);

  armor_ = new CheckCombo(utf8(kArmorClasses[0].label), utf8("Rüstungsarten"));
  for (const auto& a : kArmorClasses)
    if (a.subclass != -99)
      armor_->addCheckItem(utf8(a.label), a.subclass);

  quality_ = new CheckCombo(utf8(kQualities[0].label), utf8("Qualitäten"));
  for (const auto& q : kQualities)
    if (q.id != -1)
      quality_->addCheckItem(utf8(q.label), q.id);

  for (CheckCombo* c : {slot_, expansion_, armor_, quality_}) {
    connect(c, &CheckCombo::selectionChanged, this, filterChanged);
    col->addWidget(c);
  }

  pvp_ = new QCheckBox(utf8("Nur PvP-Sets"));
  connect(pvp_, &QCheckBox::toggled, this, filterChanged);
  col->addWidget(pvp_);

  // Without this a set always WIPES the current outfit first, which makes mixing two sets
  // impossible.
  keepEquip_ = new QCheckBox(utf8("Vorhandene Ausrüstung behalten"));
  col->addWidget(keepEquip_);

  standalone_ = new QCheckBox(utf8("Nur Item, ohne Figur"));
  standalone_->setToolTip(utf8(
    "Zeigt das eigene Modell des Items. Nur Kopf, Schulter, Umhang und Waffen haben "
    "eines – Brust, Beine, Hände und so weiter sind Texturen auf dem Körper und "
    "brauchen die Figur."));
  col->addWidget(standalone_);

  groupLooks_ = new QCheckBox(utf8("Je Aussehen nur ein Item"));
  groupLooks_->setToolTip(utf8(
    "Viele Items teilen sich ein Aussehen. Zeigt jedes Aussehen nur einmal; die übrigen "
    "Items stehen im Kontextmenü unter „Gleiches Aussehen“."));
  connect(groupLooks_, &QCheckBox::toggled, this, filterChanged);
  col->addWidget(groupLooks_);

  auto* foot = new QHBoxLayout;
  foot->setContentsMargins(0, 0, 0, 0);
  foot->setSpacing(met::sp(met::Gap));
  count_ = new QLabel;
  count_->setFont(typo::font(typo::Caption));
  count_->setProperty("role", "section");
  foot->addWidget(count_, 1);
  recents_ = new QToolButton;
  recents_->setText(utf8("Zuletzt"));
  recents_->setCheckable(true);
  recents_->setCursor(Qt::PointingHandCursor);
  recents_->setToolTip(utf8("Die zuletzt angelegten Sets und Items"));
  connect(recents_, &QToolButton::toggled, this, [this](bool) { refresh(); });
  foot->addWidget(recents_);
  col->addLayout(foot);

  list_ = new QListWidget;
  list_->setAccessibleName(utf8("Suchergebnisse"));
  list_->setItemDelegate(new RowDelegate(&icons_, list_));
  list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  list_->setContextMenuPolicy(Qt::CustomContextMenu);
  list_->installEventFilter(this);
  list_->viewport()->installEventFilter(this);
  // One click puts it on. Enter does the same from the keyboard, where the arrow keys only
  // move -- walking down a list should not redress the figure at every step.
  connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) { rowTriggered(it); });
  connect(list_, &QListWidget::itemActivated, this, [this](QListWidgetItem* it) { rowTriggered(it); });
  connect(list_, &QListWidget::currentItemChanged, this, [this]() {
    // The chips row is inserted under the selection, which moves every row below it. While a
    // button is down that would slide a different row under the cursor and the click would
    // land on it; the release (see eventFilter) or the click itself brings the chips up to date.
    if (QApplication::mouseButtons() == Qt::NoButton)
      chipDelay_->start();
  });
  connect(list_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    QListWidgetItem* it = list_->itemAt(pos);
    if (!isRow(it))
      return;
    int row = 0;
    for (int i = 0; i < list_->row(it); ++i)
      if (isRow(list_->item(i)))
        ++row;
    QMenu* menu = contextMenuFor(row);
    if (!menu)
      return;
    menu->exec(list_->viewport()->mapToGlobal(pos));
    menu->deleteLater();
  });

  chipDelay_ = new QTimer(this);
  chipDelay_->setSingleShot(true);
  chipDelay_->setInterval(0);
  connect(chipDelay_, &QTimer::timeout, this, [this]() {
    if (chipOwner_ != list_->currentItem())
      rebuildChips();
  });

  empty_ = new QLabel;
  empty_->setProperty("role", "hint");
  empty_->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
  empty_->setWordWrap(true);
  empty_->setContentsMargins(met::sp(met::Pad), met::sp(met::Section), met::sp(met::Pad), 0);

  stack_ = new QStackedWidget;
  stack_->addWidget(list_);
  stack_->addWidget(empty_);
  col->addWidget(stack_, 1);

  applyMode();
  refresh();                              // not ready yet: says so instead of showing a blank list
}

void ItemBrowser::setRunner(catalog::Runner runner)
{
  runner_ = std::move(runner);
  if (ready_)
    initialise();
}

void ItemBrowser::setIconProvider(std::function<QPixmap(int)> provider)
{
  icons_ = std::move(provider);
  if (chipRow_)
    rebuildChips();                       // their indent follows the icon column
  list_->viewport()->update();
}

void ItemBrowser::initialise()
{
  ready_ = true;
  // Asked once: the tables do not come and go while the program runs.
  wardrobe_ = catalog::hasTransmogTables(runner_);
  applyMode();
  refresh();
}

void ItemBrowser::setSettingsPath(const QString& iniFile)
{
  settingsPath_ = iniFile;
}

void ItemBrowser::setMode(Mode mode)
{
  autoItems_ = false;                     // chosen now, whichever side it was before
  if (mode_ == mode)
    return;
  mode_ = mode;
  applyMode();
  refresh();
}

void ItemBrowser::applyMode()
{
  const bool sets = mode_ == Sets;
  if (modeBar_->current() != (sets ? 0 : 1))
    modeBar_->setCurrent(sets ? 0 : 1);

  class_->setVisible(sets);
  pvp_->setVisible(sets);
  keepEquip_->setVisible(sets);
  slot_->setVisible(!sets);
  armor_->setVisible(!sets);
  quality_->setVisible(!sets);
  standalone_->setVisible(!sets);
  groupLooks_->setVisible(!sets);

  // ItemSet -- all that the older game definitions offer -- knows neither class nor expansion
  // nor PvP. The filters stay in place, switched off, and say why.
  const bool filters = !sets || wardrobe_ || !ready_;
  const QString why = filters ? QString() : utf8(
    "Diese Spieldaten enthalten nur die alten Item-Sets – ohne Klasse, Erweiterung "
    "und Varianten.");
  for (QWidget* w : {static_cast<QWidget*>(class_), static_cast<QWidget*>(expansion_),
                     static_cast<QWidget*>(pvp_)}) {
    w->setEnabled(filters);
    w->setToolTip(why);
  }
}

catalog::Query ItemBrowser::query() const
{
  catalog::Query q;
  q.text = search_->text();
  q.limit = kMaxRows;
  // Within one list the ticks are alternatives, and the lists narrow each other: head or
  // shoulders, and epic. A list without ticks does not restrict at all.
  for (const QVariant& v : expansion_->checkedData())
    q.expansions.push_back(v.toInt());
  if (mode_ == Sets) {
    q.classId = class_->currentData().toInt();
    q.pvpOnly = pvp_->isChecked();
  } else {
    for (const QVariant& v : slot_->checkedData())
      for (const QString& t : v.toString().split(',', QString::SkipEmptyParts))
        q.slotTypes.push_back(t.toInt());
    for (const QVariant& v : quality_->checkedData())
      q.qualities.push_back(v.toInt());
    for (const QVariant& v : armor_->checkedData())
      q.armor.push_back(v.toInt());
    q.groupLooks = groupLooks_->isChecked();
  }
  return q;
}

void ItemBrowser::setSearchText(const QString& text)
{
  search_->setText(text);
  searchEdited();
}

void ItemBrowser::searchEdited()
{
  typed_ = true;
  // On Einzelteile only because the last line named an item and no set (see refreshSets):
  // the next line is asked of Sets first again. Staying put strands whoever types an id digit
  // by digit on the first prefix that happens to be an item -- "2266" on the way to "22661",
  // whose set was then never shown.
  if (autoItems_) {
    autoItems_ = false;
    mode_ = Sets;
    applyMode();
  }
  if (recents_->isChecked())
    recents_->setChecked(false);         // typing leaves "Zuletzt"; its toggled() refreshes
  else
    refresh();
  typed_ = false;
}

void ItemBrowser::showRecents(bool on)
{
  if (recents_->isChecked() != on)
    recents_->setChecked(on);
}

void ItemBrowser::focusSearch()
{
  search_->setFocus(Qt::ShortcutFocusReason);
  search_->selectAll();
}

void ItemBrowser::iconReady(int)
{
  // Whichever rows show it: repainting what is visible is cheaper than finding them.
  list_->viewport()->update();
}

// --- filling the list ---------------------------------------------------------------------------

void ItemBrowser::refresh()
{
  filterDelay_->stop();
  searched_ = search_->text();
  if (!ready_ || !runner_) {
    clearRows();
    finishRows(QString(), utf8("Die Spieldaten sind noch nicht geladen."));
    return;
  }
  if (recents_->isChecked())
    fillRecents();
  else if (mode_ == Sets)
    refreshSets();
  else
    refreshItems();
}

void ItemBrowser::clearRows()
{
  chipDelay_->stop();
  removeChips();
  lastTriggered_ = nullptr;
  sameLook_ = false;
  list_->clear();
  sets_.clear();
  items_.clear();
}

void ItemBrowser::addHeading(const QString& text)
{
  auto* head = new QListWidgetItem(text.toUpper());
  head->setData(kRoleKind, kHeading);
  head->setFlags(Qt::NoItemFlags);        // a heading is not a thing one can equip
  list_->addItem(head);
}

void ItemBrowser::addSetRow(const catalog::SetHit& hit)
{
  auto* item = new QListWidgetItem(hit.name);
  item->setData(kRoleKind, kSetRow);
  item->setData(kRoleIndex, sets_.size());
  item->setData(kRoleDetail, setDetail(hit));
  item->setData(kRoleDetailParts, setDetailParts(hit));
  item->setData(kRoleIcon, hit.iconFileId);
  // A long name is cut in the row; here it is whole, with the id one can paste elsewhere.
  item->setToolTip(utf8("%1\n%2\n%3 %4").arg(hit.name, setDetail(hit),
                     hit.legacy ? utf8("Item-Set") : utf8("Set"), QString::number(hit.id)));
  sets_.push_back(hit);
  list_->addItem(item);
}

void ItemBrowser::addItemRow(const catalog::ItemHit& hit)
{
  auto* item = new QListWidgetItem(hit.name);
  item->setData(kRoleKind, kItemRow);
  item->setData(kRoleIndex, items_.size());
  item->setData(kRoleDetail, itemDetail(hit));
  item->setData(kRoleIcon, hit.iconFileId);
  // The colours WoW itself uses, same table as the character panel's equipment list.
  item->setData(kRoleColour, QColor(game::qualityTextColour(hit.quality)));
  item->setToolTip(itemToolTip(hit));
  items_.push_back(hit);
  list_->addItem(item);
}

void ItemBrowser::finishRows(const QString& count, const QString& whenEmpty)
{
  count_->setText(count);
  const bool any = rowCount() > 0;
  empty_->setText(any ? QString() : whenEmpty);
  stack_->setCurrentWidget(any ? static_cast<QWidget*>(list_) : static_cast<QWidget*>(empty_));
}

void ItemBrowser::refreshSets()
{
  clearRows();
  const catalog::Query q = query();
  int total = 0;
  const QVector<catalog::SetHit> hits = catalog::findSets(runner_, q, &total);

  // A pasted item link or id that belongs to no set is still an answer -- on the other side.
  // Switching over beats "nothing found" for something that exists. Only in answer to the
  // box, though: whoever clicks "Sets" with such a line still in it must end up on Sets.
  if (hits.isEmpty() && typed_) {
    const catalog::Parsed in = catalog::parseInput(q.text);
    if (in.kind == catalog::Parsed::WowheadItem || in.kind == catalog::Parsed::ItemId) {
      catalog::Query probe;
      probe.text = q.text;
      probe.limit = 1;
      if (!catalog::findItems(runner_, probe, nullptr).isEmpty()) {
        mode_ = Items;
        applyMode();
        autoItems_ = true;                // not the user's choice: the next line undoes it
        refresh();
        return;
      }
    }
  }

  for (const catalog::SetHit& hit : hits)
    addSetRow(hit);

  const int shown = hits.size();
  finishRows(total > shown ? utf8("%1 VON %2 SETS").arg(shown).arg(total)
                           : (total == 1 ? utf8("1 SET") : utf8("%1 SETS").arg(total)),
             utf8("Nichts gefunden – ID oder Wowhead-Link einfügen"));
}

void ItemBrowser::refreshItems()
{
  clearRows();
  const catalog::Query q = query();
  int total = 0;
  const QVector<catalog::ItemHit> hits = catalog::findItems(runner_, q, &total);

  // Without a slot filter the list used to be one alphabetical run in which a helmet
  // sat between two pairs of boots. Group it under slot headings instead -- also when
  // several slots are ticked. With exactly one the heading would say the same thing on
  // every row, so it is left off.
  if (slot_->checkedData().size() != 1) {
    std::map<int, std::vector<int>> bySlot;      // slotRank -> hits, in the order they came
    for (int i = 0; i < hits.size(); ++i)
      bySlot[slotRank(slotHeadings().value(hits[i].invType))].push_back(i);
    for (const auto& entry : bySlot) {
      addHeading(slotHeadings().value(hits[entry.second.front()].invType));
      for (int i : entry.second)
        addItemRow(hits[i]);
    }
  } else {
    for (const catalog::ItemHit& hit : hits)
      addItemRow(hit);
  }

  // Counted from the query, not from the widget: the widget also holds the headings.
  const int shown = hits.size();
  finishRows(total > shown ? utf8("%1 VON %2 TREFFERN").arg(shown).arg(total)
                           : utf8("%1 TREFFER").arg(total),
             utf8("Nichts gefunden – ID oder Wowhead-Link einfügen"));
}

void ItemBrowser::showSameLook(const catalog::ItemHit& of)
{
  const QVector<catalog::ItemHit> hits = catalog::sameLook(runner_, of.itemId, kMaxRows);
  if (recents_->isChecked()) {
    // Asked for from a row of "Zuletzt": leave that view without triggering its refresh.
    const QSignalBlocker quiet(recents_);
    recents_->setChecked(false);
  }
  clearRows();
  sameLook_ = true;
  addHeading(utf8("Gleiches Aussehen wie %1").arg(of.name));
  for (const catalog::ItemHit& hit : hits)
    addItemRow(hit);
  finishRows(utf8("%1 TREFFER").arg(hits.size()),
             utf8("Kein weiteres Item mit diesem Aussehen."));
}

void ItemBrowser::fillRecents()
{
  clearRows();
  QSettings s(settingsPath_, QSettings::IniFormat);
  const bool sets = mode_ == Sets;
  const QStringList entries =
    s.value(QString::fromLatin1(sets ? kRecentSets : kRecentItems)).toStringList();

  for (const QString& entry : entries) {
    const QJsonObject o = fromEntry(entry);
    const int id = o.value(QStringLiteral("id")).toInt();
    if (id == 0)
      continue;                           // a line someone edited by hand
    if (sets) {
      catalog::SetHit hit;
      hit.id = id;
      hit.legacy = o.value(QStringLiteral("legacy")).toBool();
      hit.name = o.value(QStringLiteral("name")).toString();
      hit.group = o.value(QStringLiteral("group")).toString();
      hit.variant = o.value(QStringLiteral("variant")).toString();
      hit.pieceCount = o.value(QStringLiteral("pieces")).toInt();
      hit.iconFileId = o.value(QStringLiteral("icon")).toInt();
      hit.variantCount = 1;               // the variant that was worn, not the family
      addSetRow(hit);
    } else {
      catalog::ItemHit hit;
      hit.itemId = id;
      hit.name = o.value(QStringLiteral("name")).toString();
      hit.quality = o.value(QStringLiteral("quality")).toInt();
      hit.itemLevel = o.value(QStringLiteral("level")).toInt();
      hit.invType = o.value(QStringLiteral("type")).toInt();
      hit.iconFileId = o.value(QStringLiteral("icon")).toInt();
      addItemRow(hit);
    }
  }
  finishRows(utf8("%1 ZULETZT ANGELEGT").arg(rowCount()),
             utf8("Noch nichts angelegt. Ein Klick auf ein Set oder ein Item legt es an."));
}

// --- rows ---------------------------------------------------------------------------------------

QString ItemBrowser::countText() const
{
  return count_->text();
}

QString ItemBrowser::emptyText() const
{
  return stack_->currentWidget() == empty_ ? empty_->text() : QString();
}

int ItemBrowser::rowCount() const
{
  return sets_.size() + items_.size();
}

QListWidgetItem* ItemBrowser::rowItem(int row) const
{
  if (row < 0)
    return nullptr;
  for (int i = 0; i < list_->count(); ++i) {
    QListWidgetItem* it = list_->item(i);
    if (isRow(it) && row-- == 0)
      return it;
  }
  return nullptr;
}

QString ItemBrowser::rowTitle(int row) const
{
  const QListWidgetItem* it = rowItem(row);
  return it ? it->text() : QString();
}

QString ItemBrowser::rowDetail(int row) const
{
  const QListWidgetItem* it = rowItem(row);
  return it ? it->data(kRoleDetail).toString() : QString();
}

void ItemBrowser::activateRow(int row)
{
  QListWidgetItem* it = rowItem(row);
  if (!it)
    return;
  lastTriggered_ = nullptr;               // asked for explicitly: never a double click's echo
  rowTriggered(it);
}

void ItemBrowser::rowTriggered(QListWidgetItem* item)
{
  if (!isRow(item))
    return;
  if (item == lastTriggered_ && sinceTriggered_.isValid()
      && sinceTriggered_.elapsed() < QApplication::doubleClickInterval())
    return;
  lastTriggered_ = item;
  sinceTriggered_.start();

  const int index = item->data(kRoleIndex).toInt();
  if (kindOf(item) == kItemRow) {
    if (index >= 0 && index < items_.size())
      activateItem(catalog::ItemHit(items_.at(index)));
    return;
  }
  if (index < 0 || index >= sets_.size())
    return;
  list_->setCurrentItem(item);
  chipDelay_->stop();
  if (chipOwner_ != item)
    rebuildChips();
  // With chips showing, the row stands for the variant that is ticked: clicking the set again
  // after choosing "Mythisch" should not quietly go back to "Normal".
  const catalog::SetHit hit = (chipOwner_ == item && chipChoice_ >= 0 && chipChoice_ < chipSets_.size())
                                ? chipSets_.at(chipChoice_) : sets_.at(index);
  activateSet(hit, keepEquip_->isChecked());
}

void ItemBrowser::activateSet(const catalog::SetHit& hit, bool keep)
{
  const QVector<catalog::Piece> pieces = catalog::pieces(runner_, hit.id, hit.legacy);
  if (pieces.isEmpty())
    return;
  remember(hit);
  emit piecesActivated(pieces, keep, setTitle(hit));
}

void ItemBrowser::activateItem(const catalog::ItemHit& hit)
{
  remember(hit);
  emit itemActivated(hit.itemId, standalone_->isChecked());
}

QMenu* ItemBrowser::contextMenuFor(int row)
{
  QListWidgetItem* it = rowItem(row);
  if (!it)
    return nullptr;
  const int index = it->data(kRoleIndex).toInt();
  auto* menu = new QMenu(this);

  if (kindOf(it) == kSetRow) {
    if (index < 0 || index >= sets_.size())
      return menu;
    // As for a click: with the chips showing, the row stands for the ticked variant.
    const catalog::SetHit hit = (chipOwner_ == it && chipChoice_ >= 0 && chipChoice_ < chipSets_.size())
                                  ? chipSets_.at(chipChoice_) : sets_.at(index);
    connect(menu->addAction(utf8("Ganzes Set anlegen")), &QAction::triggered, this,
            [this, hit]() { activateSet(hit, false); });
    connect(menu->addAction(utf8("Zur Ausrüstung hinzufügen")), &QAction::triggered, this,
            [this, hit]() { activateSet(hit, true); });
    return menu;
  }

  if (index < 0 || index >= items_.size())
    return menu;
  const catalog::ItemHit hit = items_.at(index);
  connect(menu->addAction(utf8("Anlegen")), &QAction::triggered, this,
          [this, hit]() { activateItem(hit); });

  // The way from one piece to its set: every set (and tint) that lists this item.
  const QVector<catalog::SetHit> sets = catalog::setsContaining(runner_, hit.itemId);
  if (!sets.isEmpty())
    menu->addSeparator();
  for (int i = 0; i < sets.size() && i < kMaxSetActions; ++i) {
    const catalog::SetHit set = sets.at(i);
    connect(menu->addAction(utf8("Ganzes Set anlegen – %1").arg(setTitle(set))),
            &QAction::triggered, this, [this, set]() { activateSet(set, false); });
  }

  if (hit.sameLookCount > 1) {
    menu->addSeparator();
    connect(menu->addAction(utf8("Gleiches Aussehen (%1)").arg(hit.sameLookCount)),
            &QAction::triggered, this, [this, hit]() {
      if (mode_ != Items) {
        mode_ = Items;
        applyMode();
      }
      showSameLook(hit);
    });
  }
  return menu;
}

// --- variant chips ------------------------------------------------------------------------------

QStringList ItemBrowser::variantLabels() const
{
  QStringList out;
  for (const catalog::SetHit& v : chipSets_)
    out << (v.variant.isEmpty() ? utf8("Standard") : v.variant);
  return out;
}

void ItemBrowser::removeChips()
{
  if (chipRow_) {
    // Taking the entry out of the list also disposes of the widget set on it.
    delete list_->takeItem(list_->row(chipRow_));
    chipRow_ = nullptr;
  }
  chipOwner_ = nullptr;
  chipHost_ = nullptr;
  chipWidth_ = 0;
  chipGroup_ = nullptr;                   // a child of the row's widget, gone with it
  chipSets_.clear();
  chipChoice_ = -1;
}

void ItemBrowser::rebuildChips()
{
  removeChips();
  QListWidgetItem* cur = list_->currentItem();
  if (kindOf(cur) != kSetRow)
    return;
  const int index = cur->data(kRoleIndex).toInt();
  if (index < 0 || index >= sets_.size())
    return;
  const catalog::SetHit hit = sets_.at(index);
  chipOwner_ = cur;                        // also when it has none: asked once, not per repaint
  if (hit.legacy || hit.variantCount <= 1)
    return;
  const QVector<catalog::SetHit> family = catalog::variants(runner_, hit.id);
  if (family.size() <= 1)
    return;
  chipSets_ = family;

  auto* host = new QWidget;
  auto* flow = new FlowLayout(host, met::sp(met::Snug));
  flow->setContentsMargins(RowDelegate::textIndent(&icons_), met::sp(met::Tight),
                           met::sp(met::Gap), met::sp(met::Gap));
  chipGroup_ = new QButtonGroup(host);
  chipGroup_->setExclusive(true);
  const QStringList labels = variantLabels();
  for (int i = 0; i < chipSets_.size(); ++i) {
    auto* chip = new QToolButton(host);
    chip->setText(labels.at(i));
    chip->setCheckable(true);
    chip->setCursor(Qt::PointingHandCursor);
    chip->setProperty("segment", "only");   // the raised, outlined look of a segment
    chip->setToolTip(utf8("%1 · %2").arg(chipSets_.at(i).name, setDetail(chipSets_.at(i))));
    if (chipSets_.at(i).id == hit.id) {
      chip->setChecked(true);
      chipChoice_ = i;
    }
    chipGroup_->addButton(chip, i);
    flow->addWidget(chip);
    connect(chip, &QToolButton::clicked, this, [this, i]() { activateVariant(i); });
    chip->installEventFilter(this);       // a double click must not reach it, see eventFilter
  }

  chipRow_ = new QListWidgetItem;
  chipRow_->setData(kRoleKind, kChipsRow);
  chipRow_->setFlags(Qt::NoItemFlags);
  list_->insertItem(list_->row(cur) + 1, chipRow_);
  list_->setItemWidget(chipRow_, host);
  chipHost_ = host;
  host->installEventFilter(this);         // its real width arrives with the first layout
  // Measured only now: a button reports its size from the stylesheet once it has been polished
  // in its final place, and before that it is a third smaller.
  for (QAbstractButton* chip : chipGroup_->buttons())
    chip->ensurePolished();
  resizeChips();
  list_->scrollToItem(chipRow_);
}

// The row is as tall as its chips need at the width the view actually gives them. That width
// is not the viewport's: the stylesheet pads every entry, and the row's widget gets what is
// left. Guessing it wrong by those few pixels wraps one chip more than was allowed for, and
// the last line is cut off -- so the guess only serves until the widget has been laid out
// once, and from then on its own width is used (see eventFilter).
void ItemBrowser::resizeChips()
{
  if (!chipRow_ || !chipHost_ || !chipHost_->layout())
    return;
  const int viewport = list_->viewport()->width();
  const int width = chipWidth_ > 0 ? chipWidth_ : viewport - 2 * met::sp(met::Gap);
  const QSize want(viewport, chipHost_->layout()->heightForWidth(width));
  if (chipRow_->sizeHint() != want)
    chipRow_->setSizeHint(want);
}

void ItemBrowser::activateVariant(int index)
{
  if (index < 0 || index >= chipSets_.size())
    return;
  chipChoice_ = index;
  if (chipGroup_ && chipGroup_->button(index))
    chipGroup_->button(index)->setChecked(true);
  activateSet(catalog::SetHit(chipSets_.at(index)), keepEquip_->isChecked());
}

void ItemBrowser::stepVariant(int by)
{
  if (chipSets_.isEmpty())
    return;
  const int next = qBound(0, chipChoice_ + by, chipSets_.size() - 1);
  if (next != chipChoice_)
    activateVariant(next);
}

// --- "Zuletzt" ----------------------------------------------------------------------------------

void ItemBrowser::pushRecent(const QString& key, const QString& entry, const QString& identity)
{
  QSettings s(settingsPath_, QSettings::IniFormat);
  QStringList kept;
  kept << entry;
  for (const QString& old : s.value(key).toStringList()) {
    const QJsonObject o = fromEntry(old);
    const QString id = QStringLiteral("%1/%2").arg(o.value(QStringLiteral("id")).toInt())
                         .arg(o.value(QStringLiteral("legacy")).toBool() ? 1 : 0);
    if (id != identity && kept.size() < kMaxRecents)
      kept << old;                        // put on again: it moves to the top, once
  }
  s.setValue(key, kept);
}

void ItemBrowser::remember(const catalog::SetHit& hit)
{
  pushRecent(QString::fromLatin1(kRecentSets), toEntry(hit),
             QStringLiteral("%1/%2").arg(hit.id).arg(hit.legacy ? 1 : 0));
}

void ItemBrowser::remember(const catalog::ItemHit& hit)
{
  pushRecent(QString::fromLatin1(kRecentItems), toEntry(hit),
             QStringLiteral("%1/0").arg(hit.itemId));
}

// --- keys and the mouse ---------------------------------------------------------------------------

bool ItemBrowser::eventFilter(QObject* obj, QEvent* e)
{
  // The second press of a double click, anywhere in the rows. The first press has already put
  // the thing on -- and, for a set, moved the rows: the chips of the set selected before are
  // gone, the new ones are in, the view may have scrolled. What lies under the resting cursor
  // now is another row or a chip, and acting on it dresses something nobody pointed at (a
  // different set, or the White tint of the one that was meant). A double click is one gesture
  // and gets one answer, so its second half ends here, release included. Told by the event's
  // type rather than by a timer: a quick second click somewhere else is a click of its own.
  const bool inRows = (list_ && obj == list_->viewport())
                      || (chipHost_ && (obj == chipHost_ || obj->parent() == chipHost_));
  if (inRows) {
    if (e->type() == QEvent::MouseButtonDblClick) {
      swallowRelease_ = true;
      e->accept();
      return true;
    }
    if (e->type() == QEvent::MouseButtonPress) {
      swallowRelease_ = false;
    } else if (e->type() == QEvent::MouseButtonRelease && swallowRelease_) {
      swallowRelease_ = false;
      chipDelay_->start();                // as for any release over the rows, see below
      e->accept();
      return true;
    }
  }

  if (obj == search_ && e->type() == QEvent::KeyPress) {
    // Down leaves the box for the first thing in the list, as in any search-as-you-type box.
    if (static_cast<QKeyEvent*>(e)->key() == Qt::Key_Down && rowCount() > 0) {
      list_->setFocus(Qt::TabFocusReason);
      if (!isRow(list_->currentItem()))
        list_->setCurrentItem(rowItem(0));
      return true;
    }
  } else if (obj == list_ && e->type() == QEvent::KeyPress) {
    switch (static_cast<QKeyEvent*>(e)->key()) {
      case Qt::Key_Escape:
        focusSearch();
        return true;
      // With the chips showing, left and right walk the variants of the selected set.
      case Qt::Key_Left:
      case Qt::Key_Right:
        if (!chipSets_.isEmpty()) {
          stepVariant(static_cast<QKeyEvent*>(e)->key() == Qt::Key_Left ? -1 : 1);
          return true;
        }
        break;
      default:
        break;
    }
  } else if (obj == chipHost_ && chipHost_) {
    if (e->type() == QEvent::Resize && chipWidth_ != chipHost_->width()) {
      chipWidth_ = chipHost_->width();
      resizeChips();
    }
  } else if (list_ && obj == list_->viewport()) {   // the search box is filtered before the list exists
    if (e->type() == QEvent::MouseButtonRelease)
      chipDelay_->start();                // after the view has seen the release
    else if (e->type() == QEvent::Resize)
      resizeChips();
  }
  return QWidget::eventFilter(obj, e);
}
