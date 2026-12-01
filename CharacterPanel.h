#ifndef CHARACTERPANEL_H
#define CHARACTERPANEL_H

#include <map>
#include <utility>
#include <vector>

#include <QString>
#include <QWidget>

#include "metaclasses/Observer.h"

class WoWModel;
class QCheckBox;
class QComboBox;
class QLabel;
class QToolButton;
class ElidedLabel;
class QLineEdit;
class QSpinBox;
class QVBoxLayout;

// One piece of an outfit put on in one go. modifierId is the ItemAppearanceModifierID,
// the tint a set variant (Normal, Heroic, Mythic ...) picks on an item id they all share.
struct EquipRequest { int itemId; int modifierId; };

// What one slot wears, for a list that has to say what can be printed. slot is the
// engine's CharSlots value; itemId is 0 for a piece without one (an NPC's outfit). kind:
//   0 own model    -- geometry of its own (helmet, shoulders, weapon, merged mesh)
//   1 body surface -- no model, but its look switches the body to another geoset (sleeves,
//                     a robe's skirt, boot shafts, a cloak, a tabard): printed WITH the body
//   2 texture only -- painted onto the skin, or nothing to see at all (most plate chest
//                     and leg pieces, bracers): leaves no trace in a print
// 1 or 2 is decided per piece from the geoset groups of the look it shows right now, not
// by the slot -- a breastplate is far more often paint than shape.
struct WornPiece { int slot; int itemId; QString name; int kind; };

// The character customization column.
//
// Mirrors what CharDetailsFrame did under wx: list every ChrCustomizationOption of
// the model's ChrModel and give each one a picker bound to CharDetails.
//
// Observer lifetime needs no special care here -- Observer::~Observer() detaches
// from every observable it is attached to, Observable::~Observable() does the
// reverse, and Observable::notify() iterates a snapshot with a re-check so an
// observer destroyed mid-notification is skipped rather than called through a
// dangling pointer.
class CharacterPanel : public QWidget, public Observer
{
  Q_OBJECT

public:
  using EquipRequest = ::EquipRequest;   // either spelling names the same type
  using WornPiece = ::WornPiece;

  explicit CharacterPanel(QWidget* parent = nullptr);

  void setModel(WoWModel* model);

  // The geoset switches take EVERY model, not only characters -- a creature has geosets
  // too, and the tab they used to live in was given every model. Kept apart from
  // setModel() for exactly that reason: that one is character-only and is handed a null
  // for a creature, which would otherwise take the switches away with it.
  void setGeosetModel(WoWModel* model);

  void onEvent(Event* e) override;

  // Public so a headless run can exercise the same path the id field uses. Silent,
  // unlike the field: see notice().
  void equip(int itemId) { equipById(itemId); }

  // Re-read everything from the model. Needed after something OTHER than this panel
  // changed it -- loading a character file, an armory import, clearing equipment.
  void refresh();

  void clearEquipment();

  // Put on several pieces with ONE model refresh -- equip() in a loop recomposes the
  // skin and every attachment per piece. keep = false takes everything else off first,
  // unless none of the pieces can be put on: then the figure stays as it is. Each item
  // names its own slot, as in equip(); a second one-hander goes to the off-hand, any
  // other slot named twice keeps the last piece. A piece the game data has no look for
  // is left out and named; a tint it lacks gives its plain look, and the notice says so.
  // Ends the item view if one was open, and reports the outcome through notice().
  void equipBatch(const std::vector<EquipRequest>& pieces, bool keep);

  // Every worn slot, in the order of the equipment rows. Empty without a character.
  std::vector<WornPiece> wornPieces() const;

  // Take ONE piece off. Public for the same reason equip() is: a headless run can
  // then prove the path without clicking the row's "x".
  void unequipSlot(int slot);

  // An NPC's own outfit: pieces that exist only as a display (and weapons the item list has
  // no name for) cannot be put back through the id field. The menu controller calls this
  // once the NPC is dressed; a slot emptied afterwards offers its NPC piece again in the
  // row's button instead of the "x". Forgotten with the model (setModel).
  void rememberNpcOutfit();
  void restoreNpcPiece(int slot);

  // Item view: show ONLY the piece in `slot`, hiding the figure and every other item;
  // slot < 0 restores the whole character. See the implementation for why this beats
  // loading the item's model on its own.
  void setItemFocus(int slot);
  int itemFocus() const { return focusSlot_; }

  // True when the piece worn in `slot` has geometry of its own -- the precondition for
  // the item view to show anything at all.
  bool slotHasOwnModel(int slot) const;

  // Every worn slot that HAS geometry, with its German name -- what a chooser can offer.
  // Empty means the item view has nothing it could show.
  std::vector<std::pair<int, QString>> focusableSlots() const;

  // The slot the item view last showed, so a plain on/off switch has something to turn
  // back ON. -1 when nothing was ever focused for this model.
  int lastFocusSlot() const { return lastFocusSlot_; }

  void randomise();

  // The "NPC-Aussehen anbieten" switch: offers the looks the game gives only to creatures,
  // for every character, and remembers the choice in the settings. Refreshes the loaded
  // character the way CharDetails::setShowCreatureLooks asks (see there). Off by default.
  void setShowCreatureLooks(bool on);

  // Public so the armory import can run the same check: it applies customizations
  // through CharDetails directly rather than through this panel's pickers.
  //
  // CAUTION: on a match this emits postureModelRequested, whose handler REPLACES the
  // model -- deleting the current one. Call it only when nothing is still holding a
  // WoWModel pointer.
  bool checkPostureVariant(uint choiceId);

  // Decide the posture ONCE for a whole set of imported choices. Calling
  // checkPostureVariant() in a loop is wrong twice over: it is not idempotent (a choice
  // without a CondModel sends an already-upright model back to the base one, so the last
  // entry wins instead of the relevant one), and a match REPLACES the model, which leaves
  // the rest of the loop running against a deleted object.
  void applyPostureFor(const std::vector<uint>& choiceIds);

  WoWModel* model() const { return model_; }

signals:
  // The look or the outfit changed -- through this panel, or re-read by refresh().
  void customizationChanged();

  // A customization choice that needs a DIFFERENT model file than the one loaded --
  // the orc's upright posture is the only one in the game data. The panel cannot load
  // models itself, so it names the file and lets the owner do the swap.
  void postureModelRequested(const QString& modelPath);

  // The item view was switched on or off; the owner reframes the camera on what is
  // left visible. The panel cannot do it itself -- the camera belongs to the viewport.
  void itemFocusChanged(int slot);

  // What equipBatch() or the id field did, or why they did nothing -- this used to reach
  // the trace file only. The panel has no place to show it; the owner has the status bar.
  // equip() itself stays silent: callers run it in loops, one notice per piece would
  // leave the bar on whichever came last.
  void notice(const QString& text, bool error);

private:
  void rebuild();
  void clearRows();
  void buildEquipment();
  void buildTabard();
  void refreshEquipment();
  void equipById(int itemId, bool announce = false);
  void buildGeosets();

  WoWModel* model_ = nullptr;
  WoWModel* geosetModel_ = nullptr;
  QVBoxLayout* rows_ = nullptr;
  QVBoxLayout* equipRows_ = nullptr;
  QLabel* header_ = nullptr;
  QLabel* subHeader_ = nullptr;
  QLabel* equipHeader_ = nullptr;
  QLabel* tabardHeader_ = nullptr;
  QCheckBox* dhMode_ = nullptr;
  QCheckBox* creatureLooks_ = nullptr;
  QLabel* geosetHeader_ = nullptr;
  QVBoxLayout* geosetRows_ = nullptr;
  QVBoxLayout* tabardRows_ = nullptr;
  std::vector<QSpinBox*> tabardSpins_;
  QLineEdit* itemInput_ = nullptr;
  std::vector<QComboBox*> combos_;
  std::vector<ElidedLabel*> slotLabels_;    // one per CharSlots entry we show
  std::vector<QToolButton*> clearButtons_;  // the per-row "x", enabled only when worn
  std::vector<QToolButton*> focusButtons_;  // the per-row eye: show only this piece
  int focusSlot_ = -1;                // -1 = whole character visible
  int lastFocusSlot_ = -1;            // for the toolbar's on/off switch
  // rememberNpcOutfit(): slot -> the NPC's piece, as (item id, display id); item id -1
  // for a piece that is only a display.
  std::map<int, std::pair<int, int>> npcOutfit_;
  bool updating_ = false;      // guards against reacting to our own writes

protected:
  bool eventFilter(QObject* obj, QEvent* e) override;
};

#endif
