#ifndef MENUCONTROLLER_H
#define MENUCONTROLLER_H

#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QString>
#include <vector>

#include <QVector>

#include "Catalog.h"
#include "GameSource.h"

class CharInfos;
class ExportController;
class GLHost;
class GameFile;
class MainWindow;
class WoWModel;
class QAction;
class QMenu;

// The title bar's menus.
//
// The mock-up drew "Datei / Ansicht / Charakter / Export / Hilfe" as five labels; this
// is what actually sits behind them. It is a separate class from MainWindow because
// almost every action needs something MainWindow does not own and cannot own at
// construction time: the mounted game data, the item database, the loaded plugins.
//
// The character file format is the upstream one (SavedCharacter 2.0). Reading and
// writing it is nearly free here, because the parsing lives in wow.dll:
// WoWModel::save/load and WoWItem::save/load do the work, exactly as they do for the
// wx front-end -- so files written by either build open in the other.
class MenuController : public QObject
{
  Q_OBJECT

public:
  MenuController(MainWindow* win, GLHost* host, ExportController* exporters,
                 QObject* parent = nullptr);

  // Fills the menu bar MainWindow left empty, and connects the viewport's HUD buttons
  // to the same actions so the two entry points cannot drift apart.
  void build();

  // The game data source this run mounted. Set before build(): the source dialog starts from
  // it, and the MVLink routes need to know whether there is a WoW folder at all.
  void setGameSource(const GameSource& source) { source_ = source; }

  // The WoW installation the MVLink addon goes into and its SavedVariables come from: this
  // run's folder when it runs from one, otherwise the one remembered in the settings. Empty
  // online on a machine without WoW -- then only the clipboard and paste routes work.
  QString wowInstallFolder() const;
  // Remembers a WoW folder for MVLink without changing the data source.
  void setWoWInstallFolder(const QString& folder);

  // Enable/disable whatever depends on there being a (character) model. Call after
  // anything replaces the model.
  void modelChanged();

  // Also reachable from the viewport's "Exportieren" button.
  void exportWithDialog();

  // Import an armory character from a URL. Returns an empty string on success,
  // otherwise the reason. Separate from the menu action so it can be driven from the
  // command line (--armory), which is the only way to prove the import works without
  // clicking through a dialog. interactive=false suppresses the message boxes.
  // A trailing slash is normalised away -- the plugin's parser cannot read a link that
  // has one, and pasted links usually do.
  QString importArmory(const QString& rawUrl, bool interactive);

  // Import a character out of a Wowhead dressing-room link -- race, gender, every
  // customization choice and the equipped items. Unlike the armory this needs no
  // network access: the whole look sits in the link's '#' fragment, which is why the
  // outfit fetcher cannot read one. Same contract as importArmory(): empty string on
  // success, otherwise the reason; drivable from the command line (--dressing-room).
  QString importWowheadDressingRoom(const QString& rawUrl, bool interactive);

  // The code the in-game MVLink addon produces. Empty return means it worked.
  QString importMVLinkCode(const QString& code, bool interactive);

  // Same, but the code is fetched from the addon's SavedVariables file. `outfitName`
  // empty takes the worn look.
  QString importMVLinkFromGame(const QString& outfitName, bool interactive);

  // Copies the bundled MVLink addon into the game's AddOns folder. Empty return means it
  // worked, and `destOut` then holds where it landed -- worth showing, because someone with
  // two installations needs to know which one just got it.
  QString installMVLinkAddon(QString* destOut = nullptr);

  // The look library: named .chr files under userSettings/looks. A look is the whole
  // character -- race, customization, equipment including the colour variant, because the
  // .chr format stores the resolved displayId per item. F7/F8 already write and read this
  // format; the library only gives it names and a list instead of a file dialog per use.
  // Errors come back as text; empty means it worked.
  QString saveLook(const QString& name);
  QString loadLook(const QString& name);
  QStringList savedLooks() const;
  bool deleteLook(const QString& name);

  // Path of the preview image saved beside the .chr, or empty when there is none --
  // looks stored before previews existed simply have no picture until re-saved.
  QString lookThumbFor(const QString& name) const;

  // Loads a .chr from an explicit path with no dialog anywhere -- the shared core of
  // loadCharacterFile, loadLook and the --look flag.
  QString loadCharacterFrom(const QString& path);

  // Shows an NPC whose display is a character model (CreatureDisplayInfo with an
  // ExtendedDisplayInfoID): the race model with the NPC's customization choices, its
  // equipment, the weapons the creature always holds (creatureId 0: none) and the game's
  // baked body texture. The one implementation behind the NPC browser, --npc and the
  // Wowhead NPC import. Empty return means it worked, otherwise the reason.
  QString showCharacterNpc(int displayId, int creatureId);

  // The .chr file dialogs. Public because the character tab offers the same two
  // buttons; both entry points run the identical code rather than a second copy.
  void loadCharacter() { loadCharacterFile(false); }
  void saveCharacter() { saveCharacterFile(false); }

signals:
  // A model file the menu wants shown. main() owns the load path -- it also refreshes
  // the inspector panels and the timeline -- so the menu asks instead of doing it
  // itself. The connection is direct, so host->model() is the new model on return.
  void loadFileRequested(GameFile* file);

  // The data source was changed and the user wants it now. main() closes the window and
  // starts a new process once this one has shut down -- CASC is mounted once per process.
  void restartRequested();

private:
  QMenu* addMenu(const QString& title);
  QAction* add(QMenu* menu, const QString& text, const QString& shortcut,
               void (MenuController::*slot)());

  // --- Datei
  void openByFileDataId();
  void takeScreenshot();
  void changeGameSource();

  // --- Ansicht
  void chooseBackground();
  void applyPreset(int index);

  // --- Charakter
  void loadEquipment()       { loadCharacterFile(true); }
  void saveEquipment()       { saveCharacterFile(true); }
  void clearEquipment();
  void randomiseCharacter();
  void importArmoryCharacter();   // the dialog wrapper around importArmory()
  void importWowheadDressingRoomDialog();

  // Menu route: offers the file first, then a code, in one dialog.
  void importMVLinkDialog();  // ... around importWowheadDressingRoom()
  void importNpcFromUrl();
  void importWowheadLook();

  // --- Hilfe
  void about();

  // Contact, support and music links -- the details live at the top of the .cpp.
  void contact();

private:
  // Empty when HTTPS is usable; otherwise the reason, for every network entry point.
  QString httpsUnavailableReason() const;

public slots:

  void loadCharacterFile(bool equipmentOnly);
  void saveCharacterFile(bool equipmentOnly);

  // Write the current character to `path` in the upstream SavedCharacter format.
  bool writeCharacterTo(const QString& path, bool equipmentOnly);

  // Put an imported character onto the viewport: load the race's model, correct the
  // race the model reports, apply customizations, tabard and equipment, refresh.
  // Shared by the armory and the Wowhead dressing-room import, which differ only in
  // how they obtain the CharInfos. TAKES OWNERSHIP of `result`.
  // `label` names the import in the status line.
  QString applyCharInfos(CharInfos* result, bool interactive, const QString& label);

public slots:
  // Replace the loaded model with `modelPath`, carrying customization and equipment
  // across. Used by the orc posture option, which is a different model rather than a
  // different setting on the same one.
  void swapModelPreservingState(const QString& modelPath);

  // From the item browser. `standalone` asks for the item's own model on its own; only
  // head, shoulder, back and weapons have one, and the rest fall back to the mannequin
  // with a note rather than showing nothing.
  void showItem(int itemId, bool standalone);
  void showSet(int setId, bool keepEquipment);
  // From the item browser (2.0): a whole set, resolved to one piece per slot with the tint of
  // the chosen variant, put on in one go (CharacterPanel::equipBatch). keep leaves what is
  // worn; otherwise the set replaces it. title names the set in the title bar.
  void showPieces(const QVector<catalog::Piece>& pieces, bool keep, const QString& title);

  // Item ids out of a Wowhead outfit or transmog-set page. Those are rendered
  // server-side, so the list is simply in the HTML. Empty with `error` set on failure.
  std::vector<int> fetchWowheadItemIds(const QString& url, QString* error) const;

  // The menu's fetch: same scrape, but asynchronous -- the window stays usable and a
  // second call aborts the one in flight. Reports through the status line and a
  // message box; on success it applies the ids like the synchronous path.
  void startWowheadFetch(const QString& url, const QString& label);

  // Shared scraping backend of both fetch paths.
  static std::vector<int> parseWowheadItemIds(const QString& html, QString* error);

  // Equip a list of item ids on the current character, loading a mannequin if there is
  // none. Shared by the Wowhead import and the headless --wowhead flag.
  void applyItemIds(const std::vector<int>& ids, const QString& label);

private:

  // Load the creature behind a Creature.ID, including its extended display info
  // (NPCs that are really dressed-up character models, see showCharacterNpc()).
  bool loadNpc(int creatureId, QString* error);

  WoWModel* characterModel() const;
  QString rememberedDir(const char* key) const;
  void rememberDir(const char* key, const QString& path);

  MainWindow* win_ = nullptr;
  GLHost* host_ = nullptr;
  GameSource source_;
  ExportController* exporters_ = nullptr;
  QNetworkAccessManager net_;               // the async Wowhead fetch
  QPointer<QNetworkReply> activeReply_;     // at most one fetch in flight

  void toggleGrid();

  // The display stand for texture-only armour. Loads a default character if the current
  // model is not one, and returns it (null if even that failed).
  WoWModel* ensureMannequin();

  // The item's own model file, if it has one. 0 for anything composed onto a body.
  int standaloneModelFor(int itemId, int* textureFileId, int* displayInfoId) const;

  QMenu* characterMenu_ = nullptr;
  QMenu* exportMenu_ = nullptr;
  QMenu* viewMenu_ = nullptr;          // also popped up by the toolbar's "Kamera"
  QAction* gridAction_ = nullptr;
  std::vector<QAction*> needsCharacter_;   // greyed out unless a character is loaded
  std::vector<QAction*> needsModel_;       // greyed out unless anything is loaded
  std::vector<QAction*> geosetToggles_;    // showUnderwear/showEars/... in order
};

#endif
