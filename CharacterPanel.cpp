#include "GameColours.h"
#include "Theme.h"
#include "UiKit.h"
#include "CharacterPanel.h"

#include <QCheckBox>
#include <QEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QSettings>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QToolButton>
#include <QLineEdit>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <algorithm>
#include <cstddef>
#include <map>

#include "logger/Logger.h"
#include "CharDetails.h"
#include "CharDetailsEvent.h"
#include "Game.h"
#include "GameDatabase.h"
#include "GameFile.h"
#include "WoWItem.h"
#include "TabardDetails.h"
#include "WoWModel.h"
#include "database.h"
#include "modelheaders.h"

namespace {
// ChrCustomizationChoice.SwatchColor is packed 0xAARRGGBB. Build the same little
// swatch the wx panel drew: a solid fill, a left/right split for dual-colour
// choices, or a crossed-out box for "no colour".
QIcon makeSwatch(unsigned int c0, unsigned int c1)
{
  const int w = 34, h = 14;
  QPixmap pm(w, h);
  pm.fill(Qt::transparent);

  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, false);
  auto toCol = [](unsigned int c) {
    return QColor((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF);
  };

  if (c0 == 0 && c1 == 0) {                 // "none"
    p.fillRect(0, 0, w, h, QColor(tok::bgRaisedHover));
    p.setPen(QColor(tok::fgDim));
    p.drawLine(0, h - 1, w - 1, 0);
  } else if (c1 != 0) {                     // dual colour
    p.fillRect(0, 0, w / 2, h, toCol(c0));
    p.fillRect(w / 2, 0, w - w / 2, h, toCol(c1));
  } else {                                  // single colour
    p.fillRect(0, 0, w, h, toCol(c0));
  }
  p.setPen(QColor(tok::lineBorder));
  p.drawRect(0, 0, w - 1, h - 1);
  p.end();

  return QIcon(pm);
}

// The app configures no log sink (the wx front-end does that via LOGGER.addChild),
// so LOG_INFO goes nowhere. Write diagnostics where they are actually readable.
void note(const QString& s)
{
  // Was a hardcoded path under the development checkout, so on any other machine the
  // trace went nowhere -- exactly where it would be useful. Same location main() uses.
  static bool dirReady = false;
  if (!dirReady) {
    QDir().mkpath("userSettings");
    dirReady = true;
  }
  QFile f("userSettings/qt-frontend-trace.txt");
  if (f.open(QIODevice::Append | QIODevice::Text))
    QTextStream(&f) << QDateTime::currentDateTime().toString("HH:mm:ss.zzz") << "  " << s << "\n";
}

QString uiFamily()
{
  const QStringList have = QFontDatabase().families();
  for (const QString& f : {QStringLiteral("IBM Plex Sans"), QStringLiteral("Segoe UI")})
    if (have.contains(f))
      return f;
  return QStringLiteral("sans-serif");
}
}

CharacterPanel::CharacterPanel(QWidget* parent) : QWidget(parent)
{
  setAttribute(Qt::WA_StyledBackground, true);
  setProperty("role", "panel");

  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(14);

  // The section headings all share this face.
  QFont hf = typo::font(typo::Caption);

  // Who is on screen. This is the panel's identity line and stays at the top; the
  // "ANPASSUNG · 18" heading moved down to sit directly above the options it counts.
  subHeader_ = new QLabel;
  subHeader_->setFont(typo::font(typo::Title));
  subHeader_->setProperty("role", "title");
  subHeader_->setWordWrap(true);
  col->addWidget(subHeader_);


  // Equipment first, customisation after it.
  //
  // The order used to be the other way round, and on a character with eighteen customisation
  // options -- an orc has eighteen -- the equipment section began below the fold and thirteen
  // slots of it never came into view at all. Somebody who opens this panel is usually dressing
  // a character; the face is set once. What is used most is now at the top.
  equipHeader_ = new QLabel;
  equipHeader_->setFont(hf);
  equipHeader_->setProperty("role", "section");
  equipHeader_->setText(QString::fromUtf8("AUSRÜSTUNG"));
  col->addWidget(equipHeader_);

  // Equipping by item id is the lowest common denominator: the armory importer,
  // a wowhead item link and manual entry all end up handing over an id.
  itemInput_ = new QLineEdit;
  itemInput_->setPlaceholderText(QString::fromUtf8("Item-ID anlegen …"));
  itemInput_->setFont(typo::font(typo::Body));
  connect(itemInput_, &QLineEdit::returnPressed, this, [this]() {
    bool ok = false;
    const int id = itemInput_->text().trimmed().toInt(&ok);
    if (ok && id > 0) {
      equipById(id, true);     // typed by hand: say what happened
      itemInput_->clear();
    }
  });
  col->addWidget(itemInput_);

  equipRows_ = new QVBoxLayout;
  equipRows_->setSpacing(6);
  col->addLayout(equipRows_);


  // The customisation options, under their own heading.
  header_ = new QLabel;
  header_->setFont(hf);
  header_->setProperty("role", "section");
  col->addWidget(header_);

  rows_ = new QVBoxLayout;
  rows_->setSpacing(10);
  col->addLayout(rows_);

  // Demon hunter mode: only Night Elves and Blood Elves have the extra geosets
  // (blindfold, horns, tattoos), so the toggle stays disabled for everyone else.
  dhMode_ = new QCheckBox(QString::fromUtf8("Dämonenjäger"));
  dhMode_->setFont(typo::font(typo::Body));
  connect(dhMode_, &QCheckBox::toggled, this, [this](bool on) {
    if (updating_ || !model_)
      return;
    model_->cd.setDemonHunterMode(on);
    emit customizationChanged();
  });
  col->addWidget(dhMode_);

  // Looks the game gives only to creatures that use a player model: the "Primalist" eye
  // colours, the eye shapes Slit/Star/Glow, most of the orc's skin colours. Left out by
  // default, because the game does not offer them to players and a cosplay should match a
  // character one can actually play; on for whoever wants to dress an NPC. One switch for
  // the whole program (CharDetails::setShowCreatureLooks), remembered between runs.
  creatureLooks_ = new QCheckBox(QString::fromUtf8("NPC-Aussehen anbieten"));
  creatureLooks_->setFont(typo::font(typo::Body));
  creatureLooks_->setToolTip(QString::fromUtf8(
    "Bietet zusätzlich Hautfarben, Augen und Frisuren an, die im Spiel nur NPCs tragen. "
    "Ausgeschaltet bekommt jede Option, die gerade ein solches Aussehen hat, ihre erste "
    "normale Wahl zurück."));
  {
    const QSettings settings(QStringLiteral("userSettings/qt-frontend.ini"), QSettings::IniFormat);
    const bool on = settings.value(QStringLiteral("character/creatureLooks"), false).toBool();
    CharDetails::setShowCreatureLooks(on);
    creatureLooks_->setChecked(on);
  }
  connect(creatureLooks_, &QCheckBox::toggled, this, [this](bool on) {
    if (updating_)
      return;
    setShowCreatureLooks(on);
  });
  col->addWidget(creatureLooks_);

  // Guild tabard. Five indices into the tabard tables; the model composes the
  // texture from them.
  tabardHeader_ = new QLabel(QString::fromUtf8("WAPPENROCK"));
  tabardHeader_->setFont(hf);
  tabardHeader_->setProperty("role", "section");
  col->addWidget(tabardHeader_);

  tabardRows_ = new QVBoxLayout;
  tabardRows_->setSpacing(6);
  col->addLayout(tabardRows_);

  // Geoset visibility. These sat in a "Material" tab of their own, labelled with the
  // raw geoset number -- which told nobody that 1301 is the trouser leg. They belong
  // next to the rest of the character, under the name of the part they hide.
  geosetHeader_ = new QLabel(QString::fromUtf8("SICHTBARE TEILE"));
  geosetHeader_->setFont(hf);
  geosetHeader_->setProperty("role", "section");
  col->addWidget(geosetHeader_);

  geosetRows_ = new QVBoxLayout;
  geosetRows_->setSpacing(4);
  col->addLayout(geosetRows_);

  col->addStretch(1);

  header_->setText(QString::fromUtf8("ANPASSUNG"));
  subHeader_->setText(QString::fromUtf8("Kein Charaktermodell geladen."));
}

namespace {
// Geoset ids are group * 100 + variant: 1301 is variant 1 of group 13, the trousers.
// The group is what a person recognises, so it names the row and the variant is just
// the numbered alternative within it.
QString geosetGroupName(int group)
{
  switch (group) {
    case CG_SKIN_OR_HAIR:    return QString::fromUtf8("Haar");
    case CG_FACE_1:          return QString::fromUtf8("Gesicht (Bart 1)");
    case CG_FACE_2:          return QString::fromUtf8("Gesicht (Bart 2)");
    case CG_FACE_3:          return QString::fromUtf8("Gesicht (Bart 3)");
    case CG_GLOVES:          return QString::fromUtf8("Handschuhe");
    case CG_BOOTS:           return QString::fromUtf8("Stiefel");
    case CG_TAIL:            return QString::fromUtf8("Schweif");
    case CG_EARS:            return QString::fromUtf8("Ohren");
    case CG_SLEEVES:         return QString::fromUtf8("Ärmel");
    case CG_KNEEPADS:        return QString::fromUtf8("Knieschoner");
    case CG_CHEST:           return QString::fromUtf8("Oberteil");
    case CG_PANTS:           return QString::fromUtf8("Hose");
    case CG_TABARD:          return QString::fromUtf8("Wappenrock");
    case CG_TROUSERS:        return QString::fromUtf8("Beinkleid");
    case CG_DH_LOINCLOTH:    return QString::fromUtf8("Lendentuch");
    case CG_CLOAK:           return QString::fromUtf8("Umhang");
    case CG_EYEGLOW:         return QString::fromUtf8("Augenglühen");
    case CG_BELT:            return QString::fromUtf8("Gürtel");
    case CG_BONE:            return QString::fromUtf8("Bart / Knochen");
    case CG_FEET:            return QString::fromUtf8("Füße");
    case CG_TORSO:           return QString::fromUtf8("Torso");
    case CG_HAND_ATTACHMENT: return QString::fromUtf8("Handanbau");
    case CG_HEAD_ATTACHMENT: return QString::fromUtf8("Kopfanbau");
    case CG_DH_BLINDFOLDS:   return QString::fromUtf8("Augenbinde");
    default:                 return QString::fromUtf8("Gruppe %1").arg(group);
  }
}
}

void CharacterPanel::setGeosetModel(WoWModel* model)
{
  geosetModel_ = model;
  buildGeosets();
}

void CharacterPanel::buildGeosets()
{
  while (QLayoutItem* item = geosetRows_->takeAt(0)) {
    if (QWidget* w = item->widget())
      w->deleteLater();
    delete item;
  }

  // A heading with nothing under it reads like something failed to load. There is no
  // geoset list without a model, so the whole section goes away with it.
  if (!geosetModel_ || geosetModel_->geosets.empty()) {
    geosetHeader_->setVisible(false);
    return;
  }
  geosetHeader_->setVisible(true);

  // Saved rather than forced back to false: this also runs from refresh(), which may
  // already be inside an update -- clearing the flag there would drop the reentrancy
  // guard of the whole panel halfway through.
  const bool wasUpdating = updating_;
  updating_ = true;
  int shown = 0, total = 0;
  for (size_t i = 0; i < geosetModel_->geosets.size(); ++i) {
    ModelGeosetHD* g = geosetModel_->geosets[i];
    if (!g)
      continue;
    ++total;

    const int group = g->id / 100;
    const int variant = g->id % 100;
    auto* cb = new QCheckBox(variant > 0
      ? QString::fromUtf8("%1 %2").arg(geosetGroupName(group)).arg(variant)
      : geosetGroupName(group));
    cb->setFont(typo::font(typo::Body));
    cb->setChecked(g->display);
    cb->setToolTip(QString::fromUtf8("Geoset %1 · %2 Dreiecke").arg(g->id).arg(g->icount / 3));
    // Captures the INDEX, not the ModelGeosetHD*. The vector is rebuilt whenever the
    // model merges or unmerges an item's geometry, which would leave a captured pointer
    // dangling; an index is re-checked against the current vector on every click.
    //
    // showGeoset() rather than writing g->display: it is the model's own accessor and
    // keeps the flag consistent with the merged-model bookkeeping. Deliberately NO
    // model refresh here -- refresh() recomputes every display flag from the equipment
    // and would undo the click on the spot.
    const int index = (int)i;
    connect(cb, &QCheckBox::toggled, this, [this, index](bool on) {
      if (updating_ || !geosetModel_ || index >= (int)geosetModel_->geosets.size())
        return;
      geosetModel_->showGeoset((uint)index, on);
    });
    geosetRows_->addWidget(cb);
    if (g->display)
      ++shown;
  }
  updating_ = wasUpdating;

  geosetHeader_->setText(QString::fromUtf8("SICHTBARE TEILE · %1 / %2").arg(shown).arg(total));
}

void CharacterPanel::clearRows()
{
  combos_.clear();
  while (QLayoutItem* item = rows_->takeAt(0)) {
    if (QWidget* w = item->widget())
      w->deleteLater();
    delete item;
  }
}

void CharacterPanel::setModel(WoWModel* model)
{
  model_ = model;
  // A freshly built WoWModel starts unfocused. Carrying the previous model's focus slot
  // over would leave a row's eye lit for a view that is not active, and the first click on
  // it would toggle the focus OFF rather than on.
  focusSlot_ = -1;
  lastFocusSlot_ = -1;
  npcOutfit_.clear();
  if (!model_) {
    // Loading a creature used to tear down only the customization pickers and leave the
    // previous character's equipment list, tabard and toggles standing. They were inert
    // (every handler null-checks) but said nothing about it -- a list of worn items under
    // a model that wears none reads as a bug, not as "not applicable here".
    clearRows();
    buildEquipment();      // both bail out after clearing when model_ is null
    buildTabard();
    equipHeader_->setVisible(false);
    itemInput_->setVisible(false);
    dhMode_->setVisible(false);
    creatureLooks_->setVisible(false);
    tabardHeader_->setVisible(false);
    subHeader_->setText(QString::fromUtf8("Kein Charaktermodell geladen."));
    return;
  }

  equipHeader_->setVisible(true);
  itemInput_->setVisible(true);
  dhMode_->setVisible(true);
  creatureLooks_->setVisible(true);
  tabardHeader_->setVisible(true);

  // A raw M2 is not a character: without this setup only the always-visible geosets
  // draw and nothing is textured (which is exactly what Phase 1 produced).
  model_->cd.showEars = true;
  model_->cd.showHair = true;
  model_->cd.showFacialHair = true;
  model_->cd.showUnderwear = true;
  model_->cd.attach(this);

  // reset() fills the customization map and applies a default to every option. It
  // batches internally -- set() would otherwise trigger a full model refresh per
  // option, which on models with dozens of options is a multi-second freeze.
  model_->cd.reset(model_);

  // A WoWModel has no item slots of its own -- the front-end creates one WoWItem per
  // slot and adds it as a child (modelviewer.cpp does this right after loading a
  // character). Without them getItem() returns null for every slot and equipping is
  // a silent no-op.
  if (model_->begin() == model_->end()) {
    for (const auto& s : { CS_SHIRT, CS_HEAD, CS_SHOULDER, CS_PANTS, CS_BOOTS,
                           CS_CHEST, CS_TABARD, CS_BELT, CS_BRACERS, CS_GLOVES,
                           CS_HAND_RIGHT, CS_HAND_LEFT, CS_CAPE, CS_QUIVER })
      model_->addChild(new WoWItem(s));
    note("created item slots for the model");
  }

  rebuild();
  buildEquipment();
  buildTabard();

  // Only night elves and blood elves have demon hunter geosets.
  const int r = model_->infos.raceID;
  updating_ = true;
  dhMode_->setEnabled(r == RACE_NIGHTELF || r == RACE_BLOODELF);
  dhMode_->setChecked(model_->cd.isDemonHunter());
  updating_ = false;

  // CharControl::UpdateModel ends the same way. The item slots created above are new
  // and empty, and cd.reset() ran while they did not exist yet, so the model has to be
  // composed once now that it is fully set up.
  model_->refresh();
}

void CharacterPanel::rebuild()
{
  clearRows();

  if (!model_ || model_->infos.ChrModelID.empty()) {
    subHeader_->setText(QString::fromUtf8("Dieses Modell hat keine Charakterdaten."));
    return;
  }

  const int chrModelId = model_->infos.ChrModelID[0];
  // The race and sex in words, not two internal identifiers. "Rasse 2 · ChrModel 3" sat at
  // the top of the most-used panel in a German consumer interface: a raw race index and a
  // DB2 model id, styled as if they were a subtitle. The ids stay reachable in the tooltip
  // for a bug report.
  {
    QString race;
    const auto q = GAMEDATABASE.sqlQuery(
      QString("SELECT Name_Lang FROM ChrRaces WHERE ID = %1").arg(model_->infos.raceID));
    if (q.valid && !q.values.empty() && !q.values[0][0].isEmpty())
      race = q.values[0][0];
    const QString sex = model_->infos.sexID == 0 ? QString::fromUtf8("männlich")
                                                 : QString::fromUtf8("weiblich");
    subHeader_->setText(race.isEmpty() ? sex : QString("%1 · %2").arg(race).arg(sex));
    subHeader_->setToolTip(QString::fromUtf8("Rasse %1 · ChrModel %2")
                             .arg(model_->infos.raceID).arg(chrModelId));
  }

  // Every option of this ChrModel, in the game's own order. Deliberately unfiltered:
  // filtering on ChrCustomizationID drops legitimate options on mixed models (the wx
  // panel lost Face/Hair/Eye Colour on the Dracthyr visage that way).
  auto options = GAMEDATABASE.sqlQuery(
    QString("SELECT ID, Name_Lang FROM ChrCustomizationOption WHERE ChrModelID = %1 ORDER BY OrderIndex")
      .arg(chrModelId));

  if (!options.valid || options.values.empty()) {
    subHeader_->setText(QString::fromUtf8("Keine Anpassungsoptionen gefunden."));
    return;
  }

  updating_ = true;
  for (auto& opt : options.values) {
    const uint optionId = opt[0].toUInt();
    const QString label = opt.size() > 1 && !opt[1].isEmpty() ? opt[1]
                                                              : QString("Option %1").arg(optionId);

    const std::vector<uint> choices = model_->cd.getCustomizationChoices(optionId);
    if (choices.empty())
      continue;

    // Label above its control, with the choice count pinned right. The label is elided with a
    // tooltip rather than allowed to push the count off the edge -- which is what happened
    // with "Hautfarbe (Untote)" and the other long option names: the number disappeared
    // silently, and the scroll area has its horizontal bar switched off, so nothing revealed
    // it. The combo is a WideCombo, so a long choice name is readable in the list even
    // though the closed box is only as wide as the column.
    auto* row = new QWidget;
    row->setAttribute(Qt::WA_StyledBackground, true);
    row->setProperty("role", "panel");
    auto* rc = new QVBoxLayout(row);
    rc->setContentsMargins(0, 0, 0, 0);
    rc->setSpacing(met::sp(met::Snug));

    auto* head = new QHBoxLayout;
    head->setSpacing(met::sp(met::Gap));
    auto* name = new ElidedLabel(label);
    name->setFont(typo::font(typo::Body));
    name->setProperty("role", "caption");
    auto* count = new QLabel(QString::number(choices.size()));
    count->setFont(typo::font(typo::Caption));
    count->setProperty("role", "caption");
    count->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    count->setFixedWidth(ui::px(28));   // fixed, so it cannot be pushed out by a long label
    head->addWidget(name, 1);
    head->addWidget(count);
    rc->addLayout(head);

    QComboBox* combo = uikit::wideCombo();

    const uint current = model_->cd.get(optionId);
    int currentIndex = 0;
    for (size_t i = 0; i < choices.size(); ++i) {
      auto q = GAMEDATABASE.sqlQuery(
        QString("SELECT Name_Lang, SwatchColor1, SwatchColor2 FROM ChrCustomizationChoice WHERE ID = %1")
          .arg(choices[i]));

      QString choiceName;
      unsigned int c0 = 0, c1 = 0;
      if (q.valid && !q.values.empty()) {
        choiceName = q.values[0][0];
        // Stored signed; reinterpret the bits rather than clamping at zero.
        if (q.values[0].size() > 2) {
          c0 = (unsigned int)q.values[0][1].toInt();
          c1 = (unsigned int)q.values[0][2].toInt();
        }
      }

      const bool isColour = (c0 != 0 || c1 != 0);
      if (choiceName.isEmpty())
        choiceName = isColour ? QString() : QString::number(i + 1);

      if (isColour)
        combo->addItem(makeSwatch(c0, c1), choiceName, choices[i]);
      else
        combo->addItem(choiceName, choices[i]);

      if (choices[i] == current)
        currentIndex = (int)i;
    }
    combo->setIconSize(QSize(34, 14));
    combo->setCurrentIndex(currentIndex);

    connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this, combo, optionId](int idx) {
              if (updating_ || !model_ || idx < 0)
                return;
              const uint choiceId = combo->itemData(idx).toUInt();
              model_->cd.set(optionId, choiceId);
              emit customizationChanged();
              checkPostureVariant(choiceId);
            });

    rc->addWidget(combo);
    rows_->addWidget(row);
    combos_.push_back(combo);
  }
  updating_ = false;

  header_->setText(QString::fromUtf8("ANPASSUNG · %1").arg(combos_.size()));
}

namespace {
// The slots the design's equipment grid shows, in its order.
const struct { CharSlots slot; const char* label; } kSlots[] = {
  { CS_HEAD,       "Kopf" },     { CS_SHOULDER, "Schulter" },
  { CS_CHEST,      "Brust" },    { CS_GLOVES,   "Hände" },
  { CS_BELT,       "Gürtel" },   { CS_PANTS,    "Beine" },
  { CS_BOOTS,      "Füße" },     { CS_CAPE,     "Umhang" },
  { CS_HAND_RIGHT, "Waffe" },    { CS_HAND_LEFT, "Schildhand" },
  { CS_SHIRT,      "Hemd" },     { CS_TABARD,   "Wappenrock" },
  { CS_BRACERS,    "Armschienen" }
};

// Geometry of its own: an attachment, or a mesh merged into the character. A merged model
// that failed to load still leaves its pointer behind in WoWItem, so the pointer alone
// would promise a part that has no triangle in it.
bool hasOwnGeometry(const WoWItem* item)
{
  return item && (!item->models().empty() || (item->mergedModel() && item->mergedModel()->ok));
}

// The game's "---- None ----" record: the name of an empty slot, and also what an item gets
// that the item list has no entry for.
bool placeholderName(const WoWItem* item)
{
  return item && item->name().startsWith(QStringLiteral("----"));
}

// Worn: an id other than 0, and not the placeholder -- unless the piece is on screen anyway.
// Many NPC weapons (Creature.AlwaysItem) have a look but no entry in the item list, so their
// name is the placeholder while the weapon is in the hand.
bool isWorn(const WoWItem* item)
{
  return item && item->id() != 0 && (!placeholderName(item) || hasOwnGeometry(item));
}

}

void CharacterPanel::buildTabard()
{
  tabardSpins_.clear();
  while (QLayoutItem* item = tabardRows_->takeAt(0)) {
    if (QWidget* w = item->widget())
      w->deleteLater();
    delete item;
  }
  if (!model_)
    return;

  TabardDetails& td = model_->td;

  // label, current value, max, setter
  const struct { const char* label; int value; int max; int which; } parts[] = {
    { "Emblem",        td.getIcon(),        td.GetMaxIcon(),                        0 },
    { "Emblemfarbe",   td.getIconColor(),   td.GetMaxIconColor(td.getIcon()),       1 },
    { "Rand",          td.getBorder(),      td.GetMaxBorder(),                      2 },
    { "Randfarbe",     td.getBorderColor(), td.GetMaxBorderColor(td.getBorder()),   3 },
    { "Hintergrund",   td.getBackground(),  td.GetMaxBackground(),                  4 }
  };

  updating_ = true;
  for (const auto& p : parts) {
    auto* row = new QWidget;
    auto* rr = new QHBoxLayout(row);
    rr->setContentsMargins(0, 0, 0, 0);
    rr->setSpacing(8);

    auto* name = new QLabel(QString::fromUtf8(p.label));
    name->setFont(typo::font(typo::Body));
    name->setFixedWidth(88);
    rr->addWidget(name);

    auto* spin = new QSpinBox;
    spin->setRange(0, p.max > 0 ? p.max : 0);
    spin->setValue(p.value);
    spin->setFont(typo::font(typo::Body));
    const int which = p.which;
    connect(spin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, which](int v) {
      if (updating_ || !model_)
        return;
      TabardDetails& t = model_->td;
      switch (which) {
        case 0: t.setIcon(v); break;
        case 1: t.setIconColor(v); break;
        case 2: t.setBorder(v); break;
        case 3: t.setBorderColor(v); break;
        case 4: t.setBackground(v); break;
      }
      model_->refresh();
      buildTabard();      // the colour ranges depend on the chosen emblem/border
      emit customizationChanged();
    });
    rr->addWidget(spin, 1);
    tabardRows_->addWidget(row);
    tabardSpins_.push_back(spin);
  }
  updating_ = false;
}

void CharacterPanel::buildEquipment()
{
  // All THREE row vectors have to be emptied here, not just the labels. They are filled in
  // lockstep further down, and refreshEquipment() indexes all three from 0 -- so leaving the
  // button vectors filled meant that from the second model on, every refresh wrote through
  // pointers to rows that had already been deleted, while the CURRENT model's buttons sat
  // unreachable at index 13 and up and stayed invisible.
  slotLabels_.clear();
  clearButtons_.clear();
  focusButtons_.clear();
  while (QLayoutItem* item = equipRows_->takeAt(0)) {
    if (QWidget* w = item->widget())
      w->deleteLater();
    delete item;
  }

  if (!model_)
    return;

  // The equipment row: two lines, so a German item name can never be cut in half.
  //
  // This is the defect the owner named. The row used to be one line: an 88 px fixed slot
  // label, then the item name in a plain QLabel with minimumWidth(1) and NO elide mode, then
  // two 10 px glyphs. In a 324 px column that left the name about 145 px -- roughly fourteen
  // characters of "Schulterstücke des ehrfürchtigen Wächters" -- and QLabel does not
  // ellipsise, it clips mid-glyph, with no tooltip and no way to widen anything.
  //
  // Now: the slot name sits on its own line above, where it has the full width and never
  // needs to shorten; the item name gets the full width below and elides in the MIDDLE,
  // because the tail of a WoW item name ("... des Kriegsherrn") is what distinguishes it.
  // Anything hidden is in the tooltip. The two actions keep a reserved 56 px on the right in
  // every row, worn or not, so no row ever changes width and the buttons do not appear and
  // disappear under the pointer.
  for (const auto& s : kSlots) {
    auto* row = new QWidget;
    row->setAttribute(Qt::WA_StyledBackground, true);
    row->setProperty("role", "panel");
    row->setMinimumHeight(met::hRow2());
    auto* rr = new QHBoxLayout(row);
    rr->setContentsMargins(0, met::sp(met::Tight), 0, met::sp(met::Tight));
    rr->setSpacing(met::sp(met::Gap));

    auto* text = new QVBoxLayout;
    text->setContentsMargins(0, 0, 0, 0);
    text->setSpacing(0);

    auto* slotName = new QLabel(QString::fromUtf8(s.label).toUpper());
    slotName->setFont(typo::font(typo::Caption));
    slotName->setProperty("role", "caption");
    text->addWidget(slotName);

    auto* itemName = new ElidedLabel(QString::fromUtf8("—"));
    itemName->setFont(typo::font(typo::Strong));
    itemName->setElideMode(Qt::ElideMiddle);
    text->addWidget(itemName);
    rr->addLayout(text, 1);

    // Item view: show only this piece, the figure and the rest switched off. Toggles, so a
    // second click brings the character back.
    auto* focus = uikit::iconButton("eye", QString::fromUtf8("Nur dieses Teil zeigen"));
    focus->setProperty("focusSlot", (int)s.slot);
    connect(focus, &QToolButton::clicked, this, [this, s]() {
      const int want = (int)s.slot;
      setItemFocus(focusSlot_ == want ? -1 : want);
    });
    rr->addWidget(focus);

    // Taking a single piece off used to be impossible: clearing meant everything at once.
    auto* clear = uikit::iconButton("x", QString::fromUtf8("Ablegen"));
    clear->setProperty("charSlot", (int)s.slot);
    // On an emptied slot of an NPC the same button puts the NPC's piece back.
    connect(clear, &QToolButton::clicked, this, [this, s]() {
      if (model_ && !isWorn(model_->getItem(s.slot)))
        restoreNpcPiece((int)s.slot);
      else
        unequipSlot((int)s.slot);
    });
    rr->addWidget(clear);

    equipRows_->addWidget(row);
    slotLabels_.push_back(itemName);
    clearButtons_.push_back(clear);
    focusButtons_.push_back(focus);
  }

  refreshEquipment();
}

bool CharacterPanel::eventFilter(QObject* obj, QEvent* e)
{
  if (e->type() == QEvent::MouseButtonRelease) {
    const QVariant slot = obj->property("charSlot");
    if (slot.isValid()) {
      unequipSlot(slot.toInt());
      return true;
    }
    const QVariant focus = obj->property("focusSlot");
    if (focus.isValid()) {
      // Toggle: clicking the piece that is already alone brings everyone back.
      const int want = focus.toInt();
      setItemFocus(focusSlot_ == want ? -1 : want);
      return true;
    }
  }
  return QWidget::eventFilter(obj, e);
}

void CharacterPanel::unequipSlot(int slot)
{
  if (!model_ || slot < 0 || slot >= NUM_CHAR_SLOTS)
    return;
  WoWItem* item = model_->getItem((CharSlots)slot);
  if (!item || item->id() == 0)
    return;

  note(QString("unequip slot %1 (was item %2)").arg(slot).arg(item->id()));
  // Taking off the piece the item view is showing removes the only thing on screen AND the
  // eye that would switch back, so drop the focus with it.
  if (focusSlot_ == slot) {
    focusSlot_ = -1;
    model_->setItemFocus(-1);
    emit itemFocusChanged(-1);
  }
  // Same order clearEquipment() uses: change the item, recompose the model once,
  // then re-read the panel from the result.
  item->setId(0);
  model_->refresh();
  refreshEquipment();
  emit customizationChanged();
}

void CharacterPanel::rememberNpcOutfit()
{
  npcOutfit_.clear();
  if (!model_)
    return;
  for (const auto& s : kSlots) {
    const WoWItem* item = model_->getItem(s.slot);
    if (isWorn(item))
      npcOutfit_[(int)s.slot] = std::make_pair(item->id(), item->displayId());
  }
}

void CharacterPanel::restoreNpcPiece(int slot)
{
  const auto it = npcOutfit_.find(slot);
  if (!model_ || !model_->cd.isNPC || it == npcOutfit_.end())
    return;
  WoWItem* item = model_->getItem((CharSlots)slot);
  if (!item || isWorn(item))
    return;

  note(QString("restore npc piece slot %1 (item %2, display %3)")
         .arg(slot).arg(it->second.first).arg(it->second.second));
  // The baked body texture is not coming back: it went with the first piece taken off, and
  // it also holds that piece's look. The piece is composed over the skin like any other.
  if (it->second.first > 0)
    item->setId(it->second.first);
  else
    item->setDisplayId(it->second.second);
  model_->refresh();
  refreshEquipment();
  emit customizationChanged();
}

void CharacterPanel::refreshEquipment()
{
  if (!model_)
    return;

  int i = 0;
  for (const auto& s : kSlots) {
    if (i >= (int)slotLabels_.size())
      break;
    ElidedLabel* lbl = slotLabels_[i];
    QToolButton* clear = i < (int)clearButtons_.size() ? clearButtons_[i] : nullptr;
    QToolButton* focus = i < (int)focusButtons_.size() ? focusButtons_[i] : nullptr;
    ++i;

    WoWItem* item = model_->getItem(s.slot);
    // An id of zero is an empty slot, but so is the game's own placeholder item, whose name
    // the database gives as "---- None ----". Printing that verbatim was worse than printing
    // nothing: it looks like a real item with a broken name.
    const QString rawName = item ? item->name() : QString();
    const bool placeholder = placeholderName(item);
    const bool worn = isWorn(item);
    // An emptied slot of an NPC offers the NPC's own piece back (rememberNpcOutfit).
    const bool restorable = !worn && model_->cd.isNPC && npcOutfit_.count((int)s.slot) > 0;

    // Hidden, not removed. setVisible() on these used to make every row change width as
    // items came and went, so a button could vanish from under the pointer between the
    // decision to click and the click. The space is reserved in every row.
    if (clear) {
      clear->setEnabled(worn || restorable);
      clear->setVisible(true);
      clear->setIcon(Theme::icon(restorable ? "refresh-cw" : "x",
                                 QColor(worn || restorable ? tok::fgMuted : tok::bgPanel)));
      clear->setToolTip(restorable ? QString::fromUtf8("NPC-Teil wieder anlegen")
                                   : QString::fromUtf8("Ablegen"));
    }
    if (focus) {
      // Only offered where there IS geometry to look at: texture-only armour would switch
      // the body off and leave an empty viewport.
      const bool showable = worn && hasOwnGeometry(item);
      const bool active = (focusSlot_ == (int)s.slot);
      focus->setEnabled(showable);
      focus->setVisible(true);
      focus->setChecked(active);
      focus->setIcon(Theme::icon(active ? "eye-off" : "eye",
                                 QColor(active ? tok::accentText
                                               : showable ? tok::fgMuted : tok::bgPanel)));
      focus->setToolTip(active ? QString::fromUtf8("Wieder alles zeigen")
                               : QString::fromUtf8("Nur dieses Teil zeigen"));
    }

    if (!worn) {
      lbl->setFullText(QString::fromUtf8("—"));
      lbl->setTooltipSuffix(QString());
      continue;
    }

    // An NPC's equipment is a display without an item behind it (WoWItem::setDisplayId):
    // no name, no item id -- the display id is all there is to show.
    if (item->id() == -1 && item->displayId() > 0) {
      lbl->setFullText(QString::fromUtf8("NPC-Teil %1").arg(item->displayId()));
      lbl->setTooltipSuffix(QString::fromUtf8("Darstellung %1").arg(item->displayId()));
      continue;
    }

    if (placeholder) {
      lbl->setFullText(QString::fromUtf8("Item %1 (ohne Namen)").arg(item->id()));
      lbl->setTooltipSuffix(QString::fromUtf8("Item %1").arg(item->id()));
      continue;
    }

    lbl->setFullText(rawName.isEmpty() ? QString::number(item->id()) : rawName);
    // The quality colour is the game's own semantics, not the theme's -- purple means epic
    // whatever the interface looks like around it.
    lbl->setTooltipSuffix(QString::fromUtf8("Item %1").arg(item->id()));
  }
}

namespace {
// The modifiers (tints) an item has a look for. WoWItem forgets too little between items:
// setId() only ever adds to its modifier -> appearance table, and for an item WITHOUT a
// usable row it keeps even the display id. Either way the slot would answer with the look
// of whatever sat in it before -- thousands of items have no modifier 0, some no row at
// all, and a row can name appearance 0. So nothing is handed over that the item lacks.
std::vector<int> looksOf(int itemId)
{
  std::vector<int> out;
  auto r = GAMEDATABASE.sqlQuery(
    QString("SELECT ItemAppearanceModifierID FROM ItemModifiedAppearance WHERE ItemID = %1 "
            "AND ItemAppearanceID != 0").arg(itemId));
  if (r.valid)
    for (const auto& row : r.values)
      if (!row.empty())
        out.push_back(row[0].toInt());
  return out;
}

QString pieceCount(int n)
{
  return n == 1 ? QString::fromUtf8("1 Teil") : QString::fromUtf8("%1 Teile").arg(n);
}

// The display id a piece shows right now. WoWItem has no accessor for it; save() writes
// it, and that also covers an NPC's piece, which has a look but no item id.
int displayIdOf(const WoWItem& item)
{
  QString xml;
  {
    QXmlStreamWriter w(&xml);
    item.save(w);
  }
  QXmlStreamReader r(xml);
  while (!r.atEnd())
    if (r.readNext() == QXmlStreamReader::StartElement && r.name() == QLatin1String("displayId"))
      return r.attributes().value(QLatin1String("value")).toInt();
  return 0;
}

// Does this look change the SHAPE of the body in that slot, or is it paint? The engine
// shows geoset 1 + GeosetGroupN of each group a slot owns (WoWItem::load()); 0 is the
// variant the bare body has anyway, a negative value only hides something. Most plate
// and mail chest, leg and belt pieces are 0 throughout: a texture on the skin.
bool reshapesBody(CharSlots slot, const WoWItem& item)
{
  size_t groups = 0;   // how many of GeosetGroup1..5 the slot reads
  switch (slot) {
    case CS_TABARD:   return true;      // its group is off until a tabard is worn: always one
    case CS_CHEST:
    case CS_SHIRT:    groups = 5; break;
    case CS_PANTS:    groups = 3; break;
    case CS_HEAD:
    case CS_GLOVES:
    case CS_BOOTS:    groups = 2; break;
    case CS_SHOULDER:
    case CS_BELT:
    case CS_CAPE:     groups = 1; break;
    default:          return false;     // bracers, weapons: no geoset at all
  }
  auto r = GAMEDATABASE.sqlQuery(
    QString("SELECT GeosetGroup1, GeosetGroup2, GeosetGroup3, GeosetGroup4, GeosetGroup5 "
            "FROM ItemDisplayInfo WHERE ID = %1").arg(displayIdOf(item)));
  if (!r.valid || r.values.empty() || r.values[0].size() < groups)
    return false;
  // Boots: the second group is the foot itself, and 0, 1 and 2 are all the plain foot.
  if (slot == CS_BOOTS)
    return r.values[0][0].toInt() > 0 || r.values[0][1].toInt() > 2;
  for (size_t g = 0; g < groups; ++g)
    if (r.values[0][g].toInt() > 0)
      return true;
  return false;
}
}

void CharacterPanel::equipById(int itemId, bool announce)
{
  if (!model_ || itemId <= 0)
    return;

  // Same route the wx control took: look the record up, let it name its own slot.
  ItemRecord rec = items.getById(itemId);
  const int slot = rec.slot();
  note(QString("equipById %1 -> type=%2 slot=%3").arg(itemId).arg(rec.type).arg(slot));

  // An unknown id comes back as the "None" record (id 0); a known one without a slot is a
  // ring, a trinket, a necklace; one without a look would wear the previous piece's.
  QString refusal;
  if (rec.id != itemId)
    refusal = QString::fromUtf8("Item %1 ist in den Spieldaten nicht zu finden.").arg(itemId);
  else if (slot < 0 || slot >= NUM_CHAR_SLOTS)
    refusal = QString::fromUtf8("%1 hat keinen Platz an der Figur — nicht angelegt.").arg(rec.name);
  else if (looksOf(itemId).empty())
    refusal = QString::fromUtf8("%1 hat kein Aussehen in den Spieldaten — nicht angelegt.").arg(rec.name);
  if (!refusal.isEmpty()) {
    note(QString("equipById: item %1 (slot %2) not equipped -- %3").arg(itemId).arg(slot).arg(refusal));
    if (announce)
      emit notice(refusal, true);
    return;
  }

  WoWItem* probe = model_->getItem((CharSlots)slot);
  note(QString("equipById: getItem(%1) -> %2").arg(slot).arg(probe ? "ok" : "NULL"));

  if (WoWItem* item = probe) {
    item->setId(itemId);
    // setId only records the choice; the attachments and the composite skin are
    // rebuilt by refresh(). Without it the item is "worn" but nothing is drawn.
    model_->refresh();
    refreshEquipment();
    emit customizationChanged();
    if (announce)
      emit notice(QString::fromUtf8("Angelegt: %1").arg(rec.name), false);
  }
}

void CharacterPanel::equipBatch(const std::vector<EquipRequest>& pieces, bool keep)
{
  if (!model_) {
    emit notice(QString::fromUtf8("Keine Figur geladen — es wurde nichts angelegt."), true);
    return;
  }

  // Resolve everything BEFORE touching the model: a batch of which nothing can be put on
  // must not strip the figure first.
  struct Target { WoWItem* item; EquipRequest rq; bool tint; int plain; };
  std::vector<Target> targets;             // one per slot, however often the batch names it
  std::map<int, std::vector<int>> looks;   // per item id -- a batch may repeat one
  QStringList missing;                     // the first few pieces left out, with the reason
  int missingCount = 0;
  const auto leaveOut = [&missing, &missingCount](const QString& what) {
    if (++missingCount <= 5)               // the text is for a status bar
      missing << what;
  };
  bool rightIsOneHander = false, leftTaken = false;
  for (const EquipRequest& rq : pieces) {
    if (rq.itemId <= 0)
      continue;
    ItemRecord rec = items.getById(rq.itemId);   // copied -- slot() is not const
    if (rec.id != rq.itemId) {
      leaveOut(QString::fromUtf8("Item %1 (unbekannt)").arg(rq.itemId));
      continue;
    }
    int slot = rec.slot();
    // Two one-handers both name the right hand: the second is the off-hand, while that is
    // free. A staff, a bow or a gun never goes there, and nothing goes next to one -- it
    // replaces, like every other slot named twice (the last one wins).
    if (slot == CS_HAND_RIGHT && rec.type == IT_DAGGER && rightIsOneHander && !leftTaken)
      slot = CS_HAND_LEFT;
    WoWItem* item = (slot >= 0 && slot < NUM_CHAR_SLOTS) ? model_->getItem((CharSlots)slot)
                                                         : nullptr;
    if (!item) {
      leaveOut(QString::fromUtf8("%1 (kein Platz an der Figur)").arg(rec.name));
      continue;
    }
    auto look = looks.find(rq.itemId);
    if (look == looks.end())
      look = looks.emplace(rq.itemId, looksOf(rq.itemId)).first;
    if (look->second.empty()) {
      leaveOut(QString::fromUtf8("%1 (kein Aussehen in den Spieldaten)").arg(rec.name));
      continue;
    }
    if (slot == CS_HAND_RIGHT)
      rightIsOneHander = rec.type == IT_DAGGER || rec.type == IT_RIGHTHANDED;
    leftTaken = leftTaken || slot == CS_HAND_LEFT;

    // A tint the item lacks shows its plain look (modifier 0), or its first one if it has
    // no plain look -- not whatever setId() happened to pick, nor the tint it wore before.
    const std::vector<int>& has = look->second;
    const bool hasPlain = std::find(has.begin(), has.end(), 0) != has.end();
    const Target t = { item, rq, std::find(has.begin(), has.end(), rq.modifierId) != has.end(),
                       hasPlain ? 0 : *std::min_element(has.begin(), has.end()) };
    const auto same = std::find_if(targets.begin(), targets.end(),
                                   [item](const Target& o) { return o.item == item; });
    if (same != targets.end())
      *same = t;
    else
      targets.push_back(t);
  }
  QString omitted = missing.join(", ");
  const int unnamed = missingCount - missing.size();
  if (unnamed > 0)
    omitted += unnamed == 1 ? QString::fromUtf8(" … und 1 weiteres")
                            : QString::fromUtf8(" … und %1 weitere").arg(unnamed);

  const int applied = (int)targets.size();   // slots filled, not requests made
  note(QString("equipBatch: %1 slots, %2 pieces left out, keep=%3")
         .arg(applied).arg(missingCount).arg(keep ? 1 : 0));
  if (targets.empty()) {
    const QString why = omitted.isEmpty() ? QString() : QString::fromUtf8(": %1").arg(omitted);
    emit notice(QString::fromUtf8("Keines der Teile lässt sich anlegen%1 — die Figur bleibt, "
                                  "wie sie ist.").arg(why), true);
    return;
  }

  // An outfit is something to look at as a whole, and the piece the item view was
  // showing may be about to go -- see clearEquipment() and unequipSlot().
  const bool hadFocus = focusSlot_ >= 0;
  if (hadFocus) {
    focusSlot_ = -1;
    model_->setItemFocus(-1);
  }
  if (!keep)
    for (int slot = 0; slot < NUM_CHAR_SLOTS; ++slot)
      if (WoWItem* item = model_->getItem((CharSlots)slot))
        item->setId(0);

  // Id, then tint, then ONE refresh for all -- the order the armory import uses.
  int plainTint = 0;
  for (const Target& t : targets) {
    t.item->setId(t.rq.itemId);
    t.item->setModifierId(t.tint ? t.rq.modifierId : t.plain);
    if (!t.tint && t.rq.modifierId != 0)
      ++plainTint;
  }
  model_->refresh();
  buildGeosets();      // refresh() may have rebuilt the geoset vector under the checkbox list
  refreshEquipment();
  emit customizationChanged();
  if (hadFocus)
    emit itemFocusChanged(-1);

  QString text = missingCount == 0
    ? QString::fromUtf8("%1 angelegt").arg(pieceCount(applied))
    : QString::fromUtf8("%1 von %2 Teilen angelegt. Es fehlen: %3")
        .arg(applied).arg(applied + missingCount).arg(omitted);
  if (plainTint > 0)
    text += QString::fromUtf8(" · %1 ohne die gewünschte Farbvariante").arg(pieceCount(plainTint));
  emit notice(text, missingCount > 0 || plainTint > 0);
}

std::vector<WornPiece> CharacterPanel::wornPieces() const
{
  std::vector<WornPiece> out;
  if (!model_)
    return out;

  for (const auto& s : kSlots) {
    WoWItem* item = model_->getItem(s.slot);
    // "Worn" as refreshEquipment() decides it (isWorn).
    if (!isWorn(item))
      continue;
    // Per piece, not per slot: a breastplate that is only painted on must not be
    // announced as part of the body's shape.
    const int kind = hasOwnGeometry(item) ? 0 : reshapesBody(s.slot, *item) ? 1 : 2;
    // A head piece has no place in the body texture, so without a model and without geosets
    // it puts nothing on the figure. NPCs wear such displays to hide the hair (134908).
    if (s.slot == CS_HEAD && kind == 2)
      continue;
    // An NPC's piece has no item id, and the engine names it "NPC Item" -- English, and
    // the same for every slot. The list is German and has to tell the pieces apart.
    const QString label = QString::fromUtf8(s.label);
    const QString name = item->id() < 0 ? QString::fromUtf8("NPC-Teil (%1)").arg(label)
                       : placeholderName(item) ? QString::fromUtf8("%1 (Item %2)").arg(label).arg(item->id())
                       : item->name().isEmpty() ? label : item->name();
    out.push_back({ (int)s.slot, item->id() > 0 ? item->id() : 0, name, kind });
  }
  return out;
}

void CharacterPanel::setItemFocus(int slot)
{
  if (!model_)
    return;

  // Anything that is not a slot wearing its own geometry means "off". Focusing an empty or
  // out-of-range slot leaves applyItemFocus with nothing to show and blanks the viewport,
  // and the eye that would undo it is hidden on an empty row -- a dead end with no way back.
  if (slot >= NUM_CHAR_SLOTS || (slot >= 0 && !slotHasOwnModel(slot))) {
    note(QString("item focus %1 abgelehnt (leer oder kein eigenes Modell) -- Vollansicht")
           .arg(slot));
    slot = -1;
  }
  if (slot < 0)
    slot = -1;

  focusSlot_ = slot;
  if (slot >= 0)
    lastFocusSlot_ = slot;      // remembered so the toolbar switch can restore it
  model_->setItemFocus(slot);

  // refresh(), not just setItemFocus(): switching the view OFF has to put the hidden body,
  // hair and armour geosets back, and only the full recomputation knows what they should be.
  // applyItemFocus() runs at the END of refresh(), so turning it ON still works the same way.
  model_->refresh();

  note(QString("item focus -> %1").arg(slot < 0 ? QString("aus") : QString::number(slot)));
  buildGeosets();      // refresh() may have rebuilt the geoset vector under the checkbox list
  refreshEquipment();
  emit customizationChanged();
  emit itemFocusChanged(slot);
}

bool CharacterPanel::slotHasOwnModel(int slot) const
{
  if (!model_)
    return false;
  for (auto it = model_->begin(); it != model_->end(); ++it) {
    WoWItem* item = *it;
    if (item && item->slot() == slot && item->id() != 0 && hasOwnGeometry(item))
      return true;
  }
  return false;
}

std::vector<std::pair<int, QString>> CharacterPanel::focusableSlots() const
{
  std::vector<std::pair<int, QString>> out;
  for (const auto& s : kSlots)
    if (slotHasOwnModel((int)s.slot))
      out.emplace_back((int)s.slot, QString::fromUtf8(s.label));
  return out;
}

void CharacterPanel::refresh()
{
  // Before the character-only early-out: geosets belong to every model, and the list
  // has to be re-read because WoWModel::refreshMerging() throws the whole geoset vector
  // away and builds a new one whenever equipment is merged in. Stale rows would then
  // carry indices that no longer mean what the label says.
  buildGeosets();

  if (!model_)
    return;

  rebuild();
  refreshEquipment();
  buildTabard();

  updating_ = true;
  dhMode_->setChecked(model_->cd.isDemonHunter());
  updating_ = false;

  // Whoever changed the model behind the panel's back (an NPC, a character file, an import)
  // changed the outfit too, and the print page lists it from wornPieces().
  emit customizationChanged();
}

void CharacterPanel::setShowCreatureLooks(bool on)
{
  {
    QSettings settings(QStringLiteral("userSettings/qt-frontend.ini"), QSettings::IniFormat);
    settings.setValue(QStringLiteral("character/creatureLooks"), on);
  }
  if (creatureLooks_->isChecked() != on) {
    updating_ = true;
    creatureLooks_->setChecked(on);
    updating_ = false;
  }
  if (CharDetails::showCreatureLooks() == on)
    return;
  CharDetails::setShowCreatureLooks(on);
  note(QString("creature looks %1").arg(on ? "offered" : "hidden"));
  if (!model_)
    return;

  // What CharDetails.h asks of whoever flips the switch. On: the eye shape had nothing to
  // offer and so no choice; it gets its first one now, or the eye colours that act through
  // it change nothing. Off: a creature look that is worn goes back to the option's first
  // normal choice -- the list would otherwise keep showing it as the one choice it cannot
  // offer.
  if (on)
    model_->cd.chooseForOptionsWithoutChoice();
  else
    model_->cd.dropCreatureLooks();
  rebuild();
  emit customizationChanged();
}

void CharacterPanel::clearEquipment()
{
  if (!model_)
    return;

  // Nothing is worn afterwards, so nothing can be focused -- see unequipSlot().
  if (focusSlot_ >= 0) {
    focusSlot_ = -1;
    model_->setItemFocus(-1);
    emit itemFocusChanged(-1);
  }

  for (int slot = 0; slot < NUM_CHAR_SLOTS; ++slot)
    if (WoWItem* item = model_->getItem((CharSlots)slot))
      item->setId(0);

  model_->refresh();
  refreshEquipment();
  emit customizationChanged();
}

void CharacterPanel::randomise()
{
  if (!model_)
    return;

  // randomise() batches internally, exactly like reset() -- the pickers are rebuilt
  // once afterwards rather than per option.
  model_->cd.randomise();
  refresh();
  emit customizationChanged();
}

// Conditional-model customizations: a choice that does not change the current model but
// replaces it. There are exactly two in the game data -- ChrCustomizationElement has two
// rows with ChrCustomizationCondModelID != 0, both the male orc's upright posture (Orc and
// Mag'har) -- and wow.dll has never implemented them, which is why switching the posture
// did nothing at all.
//
// ChrCustomizationCondModel itself has no definition in database.xml and no .dbd, so the
// id cannot be resolved to a file through the database. The target is derived from the
// current model's own name instead and then checked against the archive, so a wrong guess
// declines to act rather than loading something arbitrary.
void CharacterPanel::applyPostureFor(const std::vector<uint>& choiceIds)
{
  if (!model_)
    return;

  // The choice that actually carries a conditional model decides -- not whichever one
  // happens to come last. Only if none of them does is a single call made anyway, so a
  // model left standing on the upright variant by a previous character finds its way back.
  for (uint id : choiceIds) {
    auto r = GAMEDATABASE.sqlQuery(
      QString("SELECT ChrCustomizationCondModelID FROM ChrCustomizationElement "
              "WHERE ChrCustomizationChoiceID = %1").arg(id));
    if (r.valid && !r.values.empty() && r.values[0][0].toInt() != 0) {
      checkPostureVariant(id);       // may delete this model -- nothing after it
      return;
    }
  }
  if (!choiceIds.empty())
    checkPostureVariant(choiceIds.front());
}

// Returns true when a model swap was requested -- the caller's WoWModel pointer is dead
// from that moment on.
bool CharacterPanel::checkPostureVariant(uint choiceId)
{
  if (!model_ || !model_->gamefile)
    return false;

  auto r = GAMEDATABASE.sqlQuery(
    QString("SELECT ChrCustomizationCondModelID FROM ChrCustomizationElement "
            "WHERE ChrCustomizationChoiceID = %1").arg(choiceId));
  const bool wantsVariant = r.valid && !r.values.empty() && r.values[0][0].toInt() != 0;

  const QString current = model_->gamefile->fullname();
  const QString kVariant = "upright.m2";
  const QString kBase = "_hd.m2";

  QString wanted;
  if (wantsVariant) {
    if (current.endsWith(kVariant, Qt::CaseInsensitive))
      return false;                                   // already on it
    if (!current.endsWith(kBase, Qt::CaseInsensitive))
      return false;                                   // not a shape we know how to transform
    wanted = current.left(current.length() - kBase.length()) + kVariant;
  } else {
    if (!current.endsWith(kVariant, Qt::CaseInsensitive))
      return false;                                   // already on the base model
    wanted = current.left(current.length() - kVariant.length()) + kBase;
  }

  if (!GAMEDIRECTORY.getFile(wanted)) {
    note(QString("posture: %1 does not exist -- staying on %2").arg(wanted).arg(current));
    return false;
  }

  note(QString("posture: %1 -> %2").arg(current).arg(wanted));
  emit postureModelRequested(wanted);
  return true;
}

void CharacterPanel::onEvent(Event* e)
{
  if (!e || !model_)
    return;

  // CharDetails reshuffles its choice lists when a parent option changes (and when
  // demon-hunter mode toggles), so the pickers have to be rebuilt rather than just
  // re-read.
  if (e->type() == CharDetailsEvent::CHOICE_LIST_CHANGED ||
      e->type() == CharDetailsEvent::DH_MODE_CHANGED)
    rebuild();

  // And the MODEL has to be rebuilt too. CharDetails::set() deliberately does not do
  // that itself -- it fires this event and expects the listener to, which is what
  // CharControl::onEvent does under wx. Without it a customization change updated
  // cd.textures but never re-composed the character's skin texture, so picking a skin
  // colour, face or hairstyle changed nothing on screen -- and an armory import, which
  // sets a dozen options in a row, left the character with a stale composite: armour
  // drawn, body and head untextured.
  //
  // reset()/randomise() apply a choice to EVERY option in one batched pass and refresh
  // exactly once at the end; refreshing per event during a batch would redo every
  // texture, geoset and item per option and defeat that.
  if (!model_->cd.isBatching())
    model_->refresh();
}
