#ifndef ITEMBROWSER_H
#define ITEMBROWSER_H

#include <functional>

#include <QElapsedTimer>
#include <QPixmap>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include "Catalog.h"

class CheckCombo;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QStackedWidget;
class QTimer;
class QToolButton;
class SearchField;
class SegmentedBar;

// The "Items" side of the browser column.
//
// The file tree is the wrong tool for transmog: it lists MODEL FILES, and most armour has
// no model file of its own -- chest, legs, gloves, belt, boots, shirt and tabard are
// texture layers composed onto a character body. Browsing them means browsing the item
// DATABASE instead, which is what this does.
//
// It opens on Sets, the way the game's wardrobe does: class, expansion, raid or season, and
// under the selected set its variants (Normal, Heroic, Mythic, Elite ...). "Einzelteile" is the
// item list with its four filters. One search box serves both and takes a name in any word
// order, an item id or a pasted Wowhead link.
//
// The widget only fills lists. What a search line means, and every query, lives in Catalog.cpp;
// the database is reached through the Runner handed in, and icons through a provider -- so
// this file includes no engine header and can be built, driven and photographed offscreen.
class ItemBrowser : public QWidget
{
  Q_OBJECT

public:
  enum Mode { Sets, Items };

  explicit ItemBrowser(QWidget* parent = nullptr);

  // How the game database is asked. Set before initialise().
  void setRunner(catalog::Runner runner);
  // file id -> icon. May return a null pixmap and deliver later; see iconReady(). Without a
  // provider the rows are drawn without an icon column.
  void setIconProvider(std::function<QPixmap(int)> provider);

  // Runs the first query. Call once the item database is up.
  void initialise();

  // --- public for the tests, and for a scripted start ------------------------------------------
  void setMode(Mode mode);
  Mode mode() const { return mode_; }
  // As if typed, without the wait for the typing to pause.
  void setSearchText(const QString& text);
  QString countText() const;
  // The line shown in place of an empty list; empty while the list has rows.
  QString emptyText() const;
  // Rows that can be activated; headings are not counted.
  int rowCount() const;
  QString rowTitle(int row) const;
  QString rowDetail(int row) const;
  // What a click or Enter on the row does.
  void activateRow(int row);
  // The chips under the selected set, in the game's order; empty when it has no variants.
  QStringList variantLabels() const;
  void activateVariant(int index);
  // The context menu of a row, built but not shown. The caller owns it.
  QMenu* contextMenuFor(int row);
  // "Zuletzt": the last twenty things put on, newest first.
  void showRecents(bool on);
  // Where "Zuletzt" is kept. Defaults to the application's own ini.
  void setSettingsPath(const QString& iniFile);

public slots:
  // An icon the provider could not deliver at once has arrived.
  void iconReady(int fileId);
  // Strg+F: cursor into the search box, text selected.
  void focusSearch();

signals:
  // standalone: show the item's own model on its own. Only meaningful for the slots that
  // HAVE one (head, shoulder, back, weapons); the receiver reports when they do not.
  void itemActivated(int itemId, bool standalone);
  // A whole set, already resolved: one piece per slot, each with the appearance modifier of
  // the chosen variant. keep: leave what is currently worn and only add these on top. Travels
  // in the signal because Qt connects cannot see default arguments. title is for the status line.
  void piecesActivated(QVector<catalog::Piece> pieces, bool keep, QString title);

protected:
  bool eventFilter(QObject* obj, QEvent* e) override;

private:
  void refresh();
  void searchEdited();
  void refreshSets();
  void refreshItems();
  void fillRecents();
  void showSameLook(const catalog::ItemHit& of);
  void applyMode();
  catalog::Query query() const;

  void clearRows();
  void addHeading(const QString& text);
  void addSetRow(const catalog::SetHit& hit);
  void addItemRow(const catalog::ItemHit& hit);
  void finishRows(const QString& count, const QString& whenEmpty);
  QListWidgetItem* rowItem(int row) const;

  void rowTriggered(QListWidgetItem* item);
  void activateSet(const catalog::SetHit& hit, bool keep);
  void activateItem(const catalog::ItemHit& hit);
  void rebuildChips();
  void removeChips();
  void resizeChips();
  void stepVariant(int by);

  void remember(const catalog::SetHit& hit);
  void remember(const catalog::ItemHit& hit);
  void pushRecent(const QString& key, const QString& entry, const QString& idPrefix);

  catalog::Runner runner_;
  std::function<QPixmap(int)> icons_;

  SegmentedBar* modeBar_ = nullptr;
  SearchField* search_ = nullptr;
  QComboBox* class_ = nullptr;        // sets: one class, or all
  CheckCombo* slot_ = nullptr;
  CheckCombo* expansion_ = nullptr;   // both modes
  CheckCombo* armor_ = nullptr;       // armour class: cloth / leather / mail / plate
  CheckCombo* quality_ = nullptr;
  QCheckBox* pvp_ = nullptr;          // sets
  QCheckBox* keepEquip_ = nullptr;    // sets
  QCheckBox* standalone_ = nullptr;   // items
  QCheckBox* groupLooks_ = nullptr;   // items
  QLabel* count_ = nullptr;
  QToolButton* recents_ = nullptr;
  QStackedWidget* stack_ = nullptr;   // the list, or the line that says why it is empty
  QListWidget* list_ = nullptr;
  QLabel* empty_ = nullptr;
  QTimer* filterDelay_ = nullptr;     // several ticks in a row run one query, not one each
  QTimer* chipDelay_ = nullptr;       // the chips follow the selection once the mouse is up

  // What the rows stand for; a row carries an index into one of these.
  QVector<catalog::SetHit> sets_;
  QVector<catalog::ItemHit> items_;

  // The chips row: a list entry of its own, directly under the selected set.
  QListWidgetItem* chipRow_ = nullptr;
  QListWidgetItem* chipOwner_ = nullptr;
  QWidget* chipHost_ = nullptr;       // the row's widget; owned by the list
  int chipWidth_ = 0;                 // its width once laid out, 0 before
  QButtonGroup* chipGroup_ = nullptr;
  QVector<catalog::SetHit> chipSets_;
  int chipChoice_ = -1;

  // Where a single click already activates (a platform setting), a click arrives as a click
  // and then an activation of the same row; one of them is enough.
  QListWidgetItem* lastTriggered_ = nullptr;
  QElapsedTimer sinceTriggered_;
  bool swallowRelease_ = false;       // the release that ends a double click's second press

  QString settingsPath_;
  QString searched_;                  // the text the list currently answers
  Mode mode_ = Sets;
  bool ready_ = false;
  bool typed_ = false;                // this refresh answers the search box, not a filter or a mode
  bool autoItems_ = false;            // on Einzelteile only because the typed line named an item
  bool sameLook_ = false;             // the list shows "Gleiches Aussehen", not the search's answer
  bool wardrobe_ = false;             // the cache has the TransmogSet tables
};

#endif
