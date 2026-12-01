// Tests for the print panel (PrintPanel.cpp), the "Druck" page of the inspector.
//
// Runs offscreen (QT_QPA_PLATFORM=offscreen): no display, no game data, no engine. The panel
// is fed the plain values the application would give it -- the worn pieces, a parts report --
// and is asked what it would send to the exporter and what it tells the user.
//
// What is guarded is what goes wrong without anyone seeing it:
//   * the parameter map. The STL plug-in keeps the values it was given last, so a key that
//     is missing, misspelt or written with a decimal comma is not an error anywhere: it is
//     the previous export's value, or a wall of "2" where "2,4" was typed.
//   * the verdict "passt / zu groß". It has to be the exporter's own rule (5 mm of air on
//     every side, the part turned whichever way suits it), or the page says "passt" and the
//     export cuts the part anyway.
//   * which size lands on which row. A report that is one click behind the character must
//     not put the old helmet's size on the new one.
//   * that measuring does not feed itself: a report never asks for another report.
//   * that an export does not undo the measurement. Its report lists only what was written,
//     a cut part as its halves; fed to the page it must not turn "in 2 Teilen" into "passt"
//     or take the size off a part that was not ticked.
//
//   printpaneltest
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <cmath>
#include <cstdio>
#include <limits>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QWheelEvent>

#include "PrintPanel.h"
#include "Theme.h"
#include "wow_enums.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
      failures++;                                                          \
    }                                                                      \
  } while (0)

QString u(const char* s) { return QString::fromUtf8(s); }

// Lets timers and queued calls run for a while. The panel waits 300 ms after the last change
// before it asks for a measurement.
void wait(int ms)
{
  QEventLoop loop;
  QTimer::singleShot(ms, &loop, &QEventLoop::quit);
  loop.exec();
}
const int kSettle = 450;

// An invented set of nine: three parts of their own, five surfaces of the body, one that is
// only painted on. Deliberately not in slot order.
QVector<PrintPiece> nine()
{
  return {
    {CS_SHOULDER, 900102, u("Schulterstücke des Prüfsteinwächters"), PrintPanel::OwnModel},
    {CS_HEAD, 900101, u("Krone des Prüfsteinwächters"), PrintPanel::OwnModel},
    {CS_CHEST, 900103, u("Brustplatte des Prüfsteinwächters"), PrintPanel::BodySurface},
    {CS_GLOVES, 900104, u("Handschuhe des Prüfsteinwächters"), PrintPanel::BodySurface},
    {CS_BELT, 900105, u("Gürtel des Prüfsteinwächters"), PrintPanel::OwnModel},
    {CS_PANTS, 900106, u("Beinplatten des Prüfsteinwächters"), PrintPanel::BodySurface},
    {CS_BOOTS, 900107, u("Stiefel des Prüfsteinwächters"), PrintPanel::BodySurface},
    {CS_CAPE, 900108, u("Umhang des Prüfsteinwächters"), PrintPanel::BodySurface},
    {CS_BRACERS, 900109, u("Armschienen des Prüfsteinwächters"), PrintPanel::TextureOnly},
  };
}

// One part of a report, with its box as {min, max}.
QJsonObject part(int slot, int itemId, double x, double y, double z, const char* cutFrom = "")
{
  QJsonObject box;
  box[QStringLiteral("min")] = QJsonArray{10.0, 20.0, 0.0};
  box[QStringLiteral("max")] = QJsonArray{10.0 + x, 20.0 + y, z};
  QJsonObject o;
  o[QStringLiteral("slot")] = slot;
  o[QStringLiteral("itemId")] = itemId;
  o[QStringLiteral("huelleMm")] = box;
  o[QStringLiteral("schnittVon")] = QString::fromLatin1(cutFrom);
  return o;
}

QJsonObject report(const QJsonArray& teile, const QJsonArray& hinweise = QJsonArray())
{
  QJsonObject r;
  r[QStringLiteral("format")] = QStringLiteral("mviewer-teile");
  r[QStringLiteral("version")] = 1;
  r[QStringLiteral("teile")] = teile;
  r[QStringLiteral("hinweise")] = hinweise;
  return r;
}

// The set's three parts on a 256 mm bed: the helmet too large, two shoulders too large, the
// belt buckle small.
QJsonObject nineReport()
{
  return report(QJsonArray{
    part(CS_HEAD, 900101, 312, 244, 221),
    part(CS_SHOULDER, 900102, 268, 301, 190),
    part(CS_SHOULDER, 900102, 268, 300, 190),
    part(CS_BELT, 900105, 62, 41, 20)});
}

// Every value of the exporter's table within what the table allows.
void checkDomains(const QMap<QString, QString>& p)
{
  // The fixed key table of the plan (P12), spelt out here on purpose: the panel's own list
  // must not be the only place that knows it.
  const QStringList table = {
    QStringLiteral("fit.body_mm"), QStringLiteral("fit.fine_pct"),
    QStringLiteral("fit.mm_per_unit"), QStringLiteral("fit.mode"),
    QStringLiteral("out.dry_run"), QStringLiteral("parts.mode"), QStringLiteral("parts.slots"),
    QStringLiteral("prep.bed_mm"), QStringLiteral("prep.margin_mm"),
    QStringLiteral("prep.refine"), QStringLiteral("prep.split"), QStringLiteral("prep.wall_mm"),
    QStringLiteral("print.height_mm")};
  CHECK(QStringList(p.keys()) == table);   // QMap keys come sorted; so is the list above

  auto num = [&p](const char* key, bool* ok) {
    const QString v = p.value(QLatin1String(key));
    // Digits and a point only: no comma, no group separator, no unit.
    *ok = QRegularExpression(QStringLiteral("^\\d+(\\.\\d+)?$")).match(v).hasMatch();
    return v.toDouble();
  };
  bool ok = false;
  const QString mode = p.value(QStringLiteral("fit.mode"));
  CHECK(mode == QLatin1String("hoehe") || mode == QLatin1String("koerper")
        || mode == QLatin1String("faktor"));
  double v = num("print.height_mm", &ok);
  CHECK(ok && v >= 10 && v <= 2000);
  v = num("fit.body_mm", &ok);
  CHECK(ok && v >= 500 && v <= 2500);
  v = num("fit.fine_pct", &ok);
  CHECK(ok && v >= 80 && v <= 125);
  v = num("fit.mm_per_unit", &ok);
  CHECK(ok && v >= 300 && v <= 1500);
  const QString parts = p.value(QStringLiteral("parts.mode"));
  CHECK(parts == QLatin1String("eins") || parts == QLatin1String("teile"));
  CHECK(QRegularExpression(QStringLiteral("^(\\d+(,\\d+)*)?$"))
          .match(p.value(QStringLiteral("parts.slots"))).hasMatch());
  v = num("prep.wall_mm", &ok);
  CHECK(ok && v >= 0 && v <= 10);
  const QString refine = p.value(QStringLiteral("prep.refine"));
  CHECK(refine == QLatin1String("0") || refine == QLatin1String("1")
        || refine == QLatin1String("2"));
  const QString split = p.value(QStringLiteral("prep.split"));
  CHECK(split == QLatin1String("0") || split == QLatin1String("1"));
  CHECK(QRegularExpression(QStringLiteral("^\\d+x\\d+x\\d+$"))
          .match(p.value(QStringLiteral("prep.bed_mm"))).hasMatch());
  CHECK(p.value(QStringLiteral("prep.margin_mm")) == QLatin1String("5"));
  const QString dry = p.value(QStringLiteral("out.dry_run"));
  CHECK(dry == QLatin1String("0") || dry == QLatin1String("1"));
}

QPushButton* button(PrintPanel& panel, const QString& text)
{
  for (QPushButton* b : panel.findChildren<QPushButton*>())
    if (b->text() == text)
      return b;
  return nullptr;
}

// The widget that shows a text: a label by its text, the panel's own text widget (notice,
// remarks) by its accessible name.
QWidget* shows(PrintPanel& panel, const QString& text)
{
  if (text.isEmpty())
    return nullptr;
  for (QLabel* l : panel.findChildren<QLabel*>())
    if (l->text() == text)
      return l;
  for (QWidget* w : panel.findChildren<QWidget*>())
    if (w->accessibleName() == text)
      return w;
  return nullptr;
}

// --- the key table ---------------------------------------------------------------------------
void testKeyTable()
{
  PrintPanel panel;
  const QMap<QString, QString> p = panel.parameters();
  checkDomains(p);
  CHECK(PrintPanel::parameterKeys() == QStringList(p.keys()));
  CHECK(p.size() == 13);

  // The page as it opens: wearable, 175 cm, no fine adjustment, a 2 mm wall for open parts,
  // no smoothing, no cutting, the 256 mm cube, a real export.
  CHECK(panel.mode() == PrintPanel::Wearable);
  CHECK(p.value(QStringLiteral("fit.mode")) == QLatin1String("koerper"));
  CHECK(p.value(QStringLiteral("fit.body_mm")) == QLatin1String("1750"));
  CHECK(p.value(QStringLiteral("fit.fine_pct")) == QLatin1String("100"));
  CHECK(p.value(QStringLiteral("parts.mode")) == QLatin1String("teile"));
  CHECK(p.value(QStringLiteral("parts.slots")).isEmpty());
  CHECK(p.value(QStringLiteral("prep.wall_mm")) == QLatin1String("2"));
  CHECK(p.value(QStringLiteral("prep.refine")) == QLatin1String("0"));
  CHECK(p.value(QStringLiteral("prep.split")) == QLatin1String("0"));
  CHECK(p.value(QStringLiteral("prep.bed_mm")) == QLatin1String("256x256x256"));
  CHECK(p.value(QStringLiteral("print.height_mm")) == QLatin1String("200"));
  CHECK(p.value(QStringLiteral("out.dry_run")) == QLatin1String("0"));

  // Every state the page can be put in sends the whole table, within its limits.
  panel.setPieces(nine());
  checkDomains(panel.parameters());
  checkDomains(panel.previewParameters());
  panel.setMode(PrintPanel::Figure);
  checkDomains(panel.parameters());
  checkDomains(panel.previewParameters());
  panel.setWall(false, 2.0);
  panel.setRefine(true);
  panel.setSplit(true);
  panel.setBedMm(QVector3D(250, 210, 320));
  panel.setBodyHeightCm(999);        // clamped by the field
  panel.setFigureHeightMm(-5);
  panel.setFinePercent(500);
  checkDomains(panel.parameters());
  panel.setMode(PrintPanel::Wearable);
  checkDomains(panel.parameters());
  CHECK(panel.bodyHeightCm() == 230);
  CHECK(panel.finePercent() == 125);
  CHECK(panel.figureHeightMm() == 20);
}

// --- the two modes ---------------------------------------------------------------------------
void testModes()
{
  PrintPanel panel;
  panel.setPieces(nine());
  panel.setBodyHeightCm(168);
  panel.setFinePercent(104);
  panel.setFigureHeightMm(320);

  QMap<QString, QString> p = panel.parameters();
  CHECK(p.value(QStringLiteral("fit.mode")) == QLatin1String("koerper"));
  CHECK(p.value(QStringLiteral("fit.body_mm")) == QLatin1String("1680"));
  CHECK(p.value(QStringLiteral("fit.fine_pct")) == QLatin1String("104"));
  CHECK(p.value(QStringLiteral("parts.mode")) == QLatin1String("teile"));
  CHECK(p.value(QStringLiteral("parts.slots")) == QLatin1String("0,1,3"));
  CHECK(button(panel, u("Teile exportieren …")) != nullptr);

  panel.setMode(PrintPanel::Figure);
  p = panel.parameters();
  CHECK(panel.mode() == PrintPanel::Figure);
  CHECK(p.value(QStringLiteral("fit.mode")) == QLatin1String("hoehe"));
  CHECK(p.value(QStringLiteral("print.height_mm")) == QLatin1String("320"));
  CHECK(p.value(QStringLiteral("parts.mode")) == QLatin1String("eins"));
  CHECK(p.value(QStringLiteral("parts.slots")).isEmpty());
  // A figure asked for at 320 mm is 320 mm: the fit on a body does not reach into it.
  CHECK(p.value(QStringLiteral("fit.fine_pct")) == QLatin1String("100"));
  CHECK(button(panel, u("Figur exportieren …")) != nullptr);
  // A figure can always be exported, ticks or not.
  panel.setPieces({});
  CHECK(panel.canExport());

  panel.setMode(PrintPanel::Wearable);
  CHECK(panel.parameters().value(QStringLiteral("fit.fine_pct")) == QLatin1String("104"));
  CHECK(!panel.canExport());
}

// --- the piece list ----------------------------------------------------------------------------
void testPieces()
{
  PrintPanel panel;
  CHECK(panel.pieceCount() == 0);
  CHECK(!panel.canExport());            // nothing worn: nothing to export in parts
  QPushButton* exportButton = button(panel, u("Teile exportieren …"));
  QPushButton* handover = button(panel, u("An Formwerk übergeben"));
  CHECK(exportButton && handover);
  if (!exportButton || !handover)
    return;
  CHECK(!exportButton->isEnabled() && !handover->isEnabled());

  panel.setPieces(nine());
  CHECK(panel.pieceCount() == 9);
  // Only a part of its own can be ticked, and starts ticked.
  CHECK(panel.isPieceCheckable(CS_HEAD) && panel.isPieceChecked(CS_HEAD));
  CHECK(panel.isPieceCheckable(CS_SHOULDER) && panel.isPieceChecked(CS_SHOULDER));
  CHECK(panel.isPieceCheckable(CS_BELT) && panel.isPieceChecked(CS_BELT));
  CHECK(!panel.isPieceCheckable(CS_CHEST) && !panel.isPieceChecked(CS_CHEST));
  CHECK(!panel.isPieceCheckable(CS_BRACERS) && !panel.isPieceChecked(CS_BRACERS));
  CHECK(!panel.isPieceCheckable(CS_QUIVER));     // not worn at all
  CHECK(panel.verdict(CS_CHEST) == PrintPanel::NotPrintable);
  CHECK(panel.verdict(CS_BRACERS) == PrintPanel::NotPrintable);
  CHECK(panel.pieceText(CS_CHEST).startsWith(u("Brust · ")));
  CHECK(panel.pieceText(CS_BRACERS).contains(u("nicht druckbar")));
  CHECK(exportButton->isEnabled() && handover->isEnabled());

  // The slots go out as CharSlots numbers, ascending, whatever order the pieces came in.
  CHECK(panel.parameters().value(QStringLiteral("parts.slots")) == QLatin1String("0,1,3"));

  // Ticking what cannot be printed changes nothing.
  panel.setPieceChecked(CS_CHEST, true);
  panel.setPieceChecked(CS_BRACERS, true);
  CHECK(panel.parameters().value(QStringLiteral("parts.slots")) == QLatin1String("0,1,3"));

  panel.setPieceChecked(CS_SHOULDER, false);
  CHECK(!panel.isPieceChecked(CS_SHOULDER));
  CHECK(panel.parameters().value(QStringLiteral("parts.slots")) == QLatin1String("0,3"));
  // The measurement still covers the unticked part: its row shows a size all the same.
  const QMap<QString, QString> preview = panel.previewParameters();
  CHECK(preview.value(QStringLiteral("parts.slots")) == QLatin1String("0,1,3"));
  CHECK(preview.value(QStringLiteral("out.dry_run")) == QLatin1String("1"));

  // A slot the engine does not have is not a row: the exporter refuses the whole recipe for
  // one slot it does not know (0 to 13), and then nothing is exported or measured at all.
  {
    PrintPanel later;
    QVector<PrintPiece> v = nine();
    v.push_back({CS_QUIVER, 900110, u("Köcher"), PrintPanel::OwnModel});
    v.push_back({NUM_CHAR_SLOTS, 900111, u("Neu"), PrintPanel::OwnModel});
    v.push_back({20, 900112, u("Neuer"), PrintPanel::OwnModel});
    later.setPieces(v);
    CHECK(later.pieceCount() == 10);
    CHECK(later.parameters().value(QStringLiteral("parts.slots")) == QLatin1String("0,1,3,13"));
    CHECK(later.previewParameters().value(QStringLiteral("parts.slots"))
          == QLatin1String("0,1,3,13"));
    CHECK(later.pieceText(NUM_CHAR_SLOTS).isEmpty() && later.pieceText(20).isEmpty());
  }

  // The same list again keeps the tick that was taken off ...
  panel.setPieces(nine());
  CHECK(!panel.isPieceChecked(CS_SHOULDER));
  // ... and so does a list in which only another piece changed.
  QVector<PrintPiece> other = nine();
  other[1] = {CS_HEAD, 900201, u("Glutgladiatorenhelm"), PrintPanel::OwnModel};
  panel.setPieces(other);
  CHECK(!panel.isPieceChecked(CS_SHOULDER));
  CHECK(panel.isPieceChecked(CS_HEAD));
  // The tick belongs to the piece, not to the slot: another helmet where an unticked one
  // was starts ticked, or it would be missing from the export without anyone having said so.
  panel.setPieceChecked(CS_HEAD, false);
  CHECK(!panel.isPieceChecked(CS_HEAD));
  other[1] = {CS_HEAD, 900202, u("Helm der Morgenröte"), PrintPanel::OwnModel};
  panel.setPieces(other);
  CHECK(panel.isPieceChecked(CS_HEAD));
  CHECK(!panel.isPieceChecked(CS_SHOULDER));

  // Nothing ticked: the buttons go dead rather than exporting "everything" (an empty slot
  // list means all parts to the exporter).
  panel.setPieceChecked(CS_HEAD, false);
  panel.setPieceChecked(CS_BELT, false);
  CHECK(!panel.canExport());
  CHECK(!exportButton->isEnabled() && !handover->isEnabled());
  panel.setPieceChecked(CS_BELT, true);
  CHECK(panel.canExport() && exportButton->isEnabled());

  // A piece without a name is listed under its slot.
  panel.setPieces({{CS_HAND_RIGHT, 0, QString(), PrintPanel::OwnModel}});
  CHECK(panel.pieceCount() == 1);
  CHECK(panel.isPieceChecked(CS_HAND_RIGHT));
  CHECK(panel.parameters().value(QStringLiteral("parts.slots")) == QLatin1String("9"));

  // A slot has one row, and only a slot has a row. A second piece in the same slot would be
  // a box that ticks its neighbour; a slot of -1 or 99 would go out in parts.slots.
  panel.setPieces({{CS_HAND_RIGHT, 900301, u("Klinge"), PrintPanel::OwnModel},
                   {CS_HAND_RIGHT, 900302, u("Zweite Klinge"), PrintPanel::OwnModel},
                   {-1, 900303, u("Nirgends"), PrintPanel::OwnModel},
                   {99, 900304, u("Jenseits"), PrintPanel::OwnModel}});
  CHECK(panel.pieceCount() == 1);
  CHECK(panel.parameters().value(QStringLiteral("parts.slots")) == QLatin1String("9"));
  CHECK(panel.previewParameters().value(QStringLiteral("parts.slots")) == QLatin1String("9"));
  panel.setPieceChecked(CS_HAND_RIGHT, false);
  CHECK(panel.parameters().value(QStringLiteral("parts.slots")).isEmpty());
  CHECK(!panel.canExport());
  checkDomains(panel.parameters());
  checkDomains(panel.previewParameters());
}

// The list is rebuilt whenever the outfit changes; its boxes must stay where they are drawn
// for the Tab key too, between the scale and the build volume, not after the buttons.
void testTabOrder()
{
  PrintPanel panel;
  panel.setPieces(nine());
  panel.setPieces({{CS_HEAD, 900201, u("Glutgladiatorenhelm"), PrintPanel::OwnModel},
                   {CS_BELT, 900105, u("Gürtel"), PrintPanel::OwnModel}});
  QStringList order;
  QWidget* w = &panel;
  for (int i = 0; i < 200; ++i) {
    w = w->nextInFocusChain();
    if (!w || w == &panel)
      break;
    if (!w->accessibleName().isEmpty())
      order << w->accessibleName();
    else if (auto* b = qobject_cast<QPushButton*>(w))
      order << b->text();
  }
  const int body = order.indexOf(u("Körpergröße in Zentimetern"));
  const int helmet = order.indexOf(u("Glutgladiatorenhelm (Kopf)"));
  const int belt = order.indexOf(u("Gürtel (Gürtel)"));
  const int bed = order.indexOf(u("Druckraum"));
  const int exportButton = order.indexOf(u("Teile exportieren …"));
  CHECK(body >= 0 && helmet >= 0 && belt >= 0 && bed >= 0 && exportButton >= 0);
  CHECK(body < helmet && helmet < belt && belt < bed && bed < exportButton);
}

// --- the settings as parameters ----------------------------------------------------------------
void testSettings()
{
  PrintPanel panel;
  int changes = 0;
  QObject::connect(&panel, &PrintPanel::settingsChanged, [&changes]() { ++changes; });

  // A decimal goes out with a point although the field shows "2,4 mm" (main() sets a German
  // locale, as on the user's machine).
  panel.setWall(true, 2.4);
  CHECK(panel.parameters().value(QStringLiteral("prep.wall_mm")) == QLatin1String("2.4"));
  QDoubleSpinBox* wallField = panel.findChild<QDoubleSpinBox*>();
  CHECK(wallField && wallField->text() == u("2,4 mm"));
  CHECK(changes > 0);

  // Off is 0, whatever the field holds; the value survives being switched off and on.
  panel.setWall(false, 2.4);
  CHECK(!panel.wallEnabled());
  CHECK(panel.parameters().value(QStringLiteral("prep.wall_mm")) == QLatin1String("0"));
  CHECK(wallField && !wallField->isEnabled());
  panel.setWall(true, std::numeric_limits<double>::quiet_NaN());
  CHECK(panel.parameters().value(QStringLiteral("prep.wall_mm")) == QLatin1String("2.4"));

  panel.setRefine(true);
  CHECK(panel.parameters().value(QStringLiteral("prep.refine")) == QLatin1String("1"));
  panel.setSplit(true);
  CHECK(panel.parameters().value(QStringLiteral("prep.split")) == QLatin1String("1"));
  // A measurement is never cut or smoothed, whatever is ticked.
  CHECK(panel.previewParameters().value(QStringLiteral("prep.split")) == QLatin1String("0"));
  CHECK(panel.previewParameters().value(QStringLiteral("prep.refine")) == QLatin1String("0"));
  CHECK(panel.previewParameters().value(QStringLiteral("prep.wall_mm")) == QLatin1String("2.4"));

  // A build volume from the list, one that is not in it, and nonsense.
  panel.setBedMm(QVector3D(220, 220, 250));
  CHECK(panel.parameters().value(QStringLiteral("prep.bed_mm")) == QLatin1String("220x220x250"));
  panel.setBedMm(QVector3D(250, 210, 320));
  CHECK(panel.parameters().value(QStringLiteral("prep.bed_mm")) == QLatin1String("250x210x320"));
  CHECK(panel.bedMm() == QVector3D(250, 210, 320));
  panel.setBedMm(QVector3D(300, 300, 400));     // from one custom volume to the next
  CHECK(panel.parameters().value(QStringLiteral("prep.bed_mm")) == QLatin1String("300x300x400"));
  panel.setBedMm(QVector3D(0, 210, 320));
  panel.setBedMm(QVector3D(250, std::numeric_limits<float>::quiet_NaN(), 320));
  panel.setBedMm(QVector3D(250, 210, 1e9f));
  // Past int, and not numbers at all: refused before anything is rounded (qRound of these
  // is undefined; on x86 it only happens to give a value the range check refuses).
  panel.setBedMm(QVector3D(250, 210, 3e9f));
  panel.setBedMm(QVector3D(-3e9f, 210, 320));
  panel.setBedMm(QVector3D(std::numeric_limits<float>::infinity(), 210, 320));
  panel.setBedMm(QVector3D(250, 210, -std::numeric_limits<float>::infinity()));
  CHECK(panel.parameters().value(QStringLiteral("prep.bed_mm")) == QLatin1String("300x300x400"));
  panel.setBedMm(QVector3D(256, 256, 256));
  CHECK(panel.parameters().value(QStringLiteral("prep.bed_mm")) == QLatin1String("256x256x256"));
}

// --- fitsBed and splitParts --------------------------------------------------------------------
void testBedRules()
{
  const QVector3D cube(256, 256, 256);
  // 5 mm of air on EACH side: 246 mm is the room, not 251.
  CHECK(PrintPanel::fitsBed(QVector3D(246, 246, 246), cube, 5));
  CHECK(!PrintPanel::fitsBed(QVector3D(246.5f, 10, 10), cube, 5));
  CHECK(PrintPanel::fitsBed(QVector3D(250, 10, 10), cube, 3));
  CHECK(PrintPanel::fitsBed(QVector3D(0, 0, 0), cube, 5));
  // A negative margin is no margin, not extra room.
  CHECK(PrintPanel::fitsBed(QVector3D(256, 256, 256), cube, -20));
  CHECK(!PrintPanel::fitsBed(QVector3D(257, 10, 10), cube, -20));

  // A part may be turned: a tall staff fits a low, deep printer lying down ...
  const QVector3D low(220, 320, 150);
  CHECK(PrintPanel::fitsBed(QVector3D(100, 100, 300), low, 5));
  CHECK(PrintPanel::fitsBed(QVector3D(300, 130, 205), low, 5));
  // ... but each axis of the bed is used once.
  CHECK(!PrintPanel::fitsBed(QVector3D(300, 300, 100), low, 5));
  CHECK(!PrintPanel::fitsBed(QVector3D(215, 215, 215), low, 5));

  // No room, no verdict "passt".
  CHECK(!PrintPanel::fitsBed(QVector3D(1, 1, 1), QVector3D(10, 10, 10), 5));
  CHECK(!PrintPanel::fitsBed(QVector3D(1, 1, 1), cube, std::numeric_limits<double>::quiet_NaN()));
  CHECK(!PrintPanel::fitsBed(QVector3D(1, 1, 1),
                             QVector3D(256, std::numeric_limits<float>::infinity(), 256), 5));
  CHECK(!PrintPanel::fitsBed(QVector3D(-1, 1, 1), cube, 5));
  CHECK(!PrintPanel::fitsBed(QVector3D(std::numeric_limits<float>::quiet_NaN(), 1, 1), cube, 5));

  // The cutting plan's count: equal parts, as few as the six ways of turning allow.
  CHECK(PrintPanel::splitParts(QVector3D(246, 246, 246), cube, 5) == 1);
  CHECK(PrintPanel::splitParts(QVector3D(247, 10, 10), cube, 5) == 2);
  CHECK(PrintPanel::splitParts(QVector3D(492, 10, 10), cube, 5) == 2);
  CHECK(PrintPanel::splitParts(QVector3D(493, 10, 10), cube, 5) == 3);
  CHECK(PrintPanel::splitParts(QVector3D(500, 500, 100), cube, 5) == 9);
  // Turned, the 300 mm edge lies along the bed's 310 mm of depth: no cut at all; a 400 mm
  // edge is halved once there, not into three along the 210 mm of width.
  CHECK(PrintPanel::splitParts(QVector3D(100, 100, 300), low, 5) == 1);
  CHECK(PrintPanel::splitParts(QVector3D(400, 100, 100), low, 5) == 2);
  // Metres on a bed in millimetres is a mistake in the numbers, not a plan.
  CHECK(PrintPanel::splitParts(QVector3D(1e6f, 10, 10), cube, 5) == 0);
  CHECK(PrintPanel::splitParts(QVector3D(1, 1, 1), QVector3D(10, 10, 10), 5) == 0);
  CHECK(PrintPanel::splitParts(QVector3D(-1, 1, 1), cube, 5) == 0);

  // The two agree: one part exactly when it fits.
  for (float edge = 200; edge <= 300; edge += 3.5f) {
    const QVector3D box(edge, 120, 244);
    CHECK((PrintPanel::splitParts(box, cube, 5) == 1) == PrintPanel::fitsBed(box, cube, 5));
  }
}

// --- sizes and verdicts ------------------------------------------------------------------------
void testVerdicts()
{
  PrintPanel panel;
  panel.setPieces(nine());
  // Before any report a part has no size and no verdict.
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::Unmeasured);
  CHECK(panel.pieceText(CS_HEAD) == u("Kopf · Größe noch unbekannt"));

  panel.setReport(nineReport());
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::TooLarge);
  CHECK(panel.pieceText(CS_HEAD) == u("Kopf · ca. 31 × 24 × 22 cm · zu groß"));
  // Two shoulders are two parts under one name, judged together, shown by the larger.
  CHECK(panel.verdict(CS_SHOULDER) == PrintPanel::TooLarge);
  CHECK(panel.pieceText(CS_SHOULDER) == u("Schulter · 2 × ca. 27 × 30 × 19 cm · zu groß"));
  // Under 10 cm one decimal, with a comma.
  CHECK(panel.verdict(CS_BELT) == PrintPanel::Fits);
  CHECK(panel.pieceText(CS_BELT) == u("Gürtel · ca. 6,2 × 4,1 × 2,0 cm · passt"));
  // No report can make a painted piece printable.
  CHECK(panel.verdict(CS_CHEST) == PrintPanel::NotPrintable);

  // Cutting switched on: the same sizes, another verdict, with the plan's count
  // (helmet 312 mm against 246 mm of room: two; each shoulder 268 x 301: four).
  panel.setSplit(true);
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::WillSplit);
  CHECK(panel.pieceText(CS_HEAD) == u("Kopf · ca. 31 × 24 × 22 cm · in 2 Teilen"));
  CHECK(panel.verdict(CS_SHOULDER) == PrintPanel::WillSplit);
  CHECK(panel.pieceText(CS_SHOULDER).endsWith(u("in 8 Teilen")));
  CHECK(panel.verdict(CS_BELT) == PrintPanel::Fits);
  panel.setSplit(false);
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::TooLarge);

  // A size there is no cutting plan for (a kilometre on a 256 mm bed, splitParts == 0) stays
  // "zu groß" with cutting switched on: "in 0 Teilen" is not a promise the export can keep.
  panel.setSplit(true);
  panel.setReport(report(QJsonArray{part(CS_HEAD, 900101, 1e6, 100, 100)}));
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::TooLarge);
  CHECK(panel.pieceText(CS_HEAD).endsWith(u(" · zu groß")));
  panel.setSplit(false);
  panel.setReport(nineReport());

  // The advice under the list counts the ticked parts that are too large.
  CHECK(panel.adviceText().startsWith(u("2 Teile sind größer als der Druckraum.")));
  panel.setPieceChecked(CS_SHOULDER, false);
  CHECK(panel.adviceText().startsWith(u("Ein Teil ist größer als der Druckraum.")));
  panel.setPieceChecked(CS_SHOULDER, true);

  // A larger build volume re-judges the sizes it has; the helmet (312 x 244 x 221) now fits.
  panel.setBedMm(QVector3D(350, 320, 325));
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::Fits);
  CHECK(panel.verdict(CS_SHOULDER) == PrintPanel::Fits);
  // Turned: on a 250 x 220 x 330 printer the helmet stands on its side.
  panel.setBedMm(QVector3D(250, 220, 330));
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::TooLarge);    // 244 > 240, 221 > 210
  panel.setBedMm(QVector3D(260, 240, 330));
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::Fits);        // 312 along the 330
  panel.setBedMm(QVector3D(256, 256, 256));

  // A report one click behind the character: the item ids differ, so the old helmet's size
  // does not land on the new helmet, although the slot is the same.
  QVector<PrintPiece> other = nine();
  other[1] = {CS_HEAD, 900201, u("Glutgladiatorenhelm"), PrintPanel::OwnModel};
  panel.setPieces(other);
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::Unmeasured);   // new pieces, sizes gone
  panel.setReport(nineReport());
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::Unmeasured);
  CHECK(panel.pieceText(CS_HEAD) == u("Kopf · Größe nicht ermittelt"));
  CHECK(panel.verdict(CS_BELT) == PrintPanel::Fits);         // the rest is still right

  // An empty report is "no measurement", not a crash and not a stale size.
  panel.setReport(QJsonObject());
  CHECK(panel.verdict(CS_BELT) == PrintPanel::Unmeasured);
  CHECK(!panel.isMeasuring());
}

// The shapes a report may come in: the box, the slot and the pieces of a cut.
void testReportShapes()
{
  PrintPanel panel;
  panel.setPieces({{CS_HEAD, 0, u("Kapuze"), PrintPanel::OwnModel},              // an NPC's
                   {CS_SHOULDER, 900102, u("Schulterstücke"), PrintPanel::OwnModel},
                   {CS_HAND_RIGHT, 900301, u("Klinge"), PrintPanel::OwnModel},
                   {CS_HAND_LEFT, 900301, u("Klinge"), PrintPanel::OwnModel},
                   {CS_BELT, 900105, u("Gürtel"), PrintPanel::OwnModel}});

  QJsonObject plainSize;                        // three numbers, slot as a word
  plainSize[QStringLiteral("slot")] = QStringLiteral("Kopf");
  plainSize[QStringLiteral("huelleMm")] = QJsonArray{120.0, 130.0, 140.0};
  QJsonObject sixNumbers;                       // min and max in one row, slot as "1"
  sixNumbers[QStringLiteral("slot")] = QStringLiteral("1");
  sixNumbers[QStringLiteral("itemId")] = 900102;
  sixNumbers[QStringLiteral("huelleMm")] = QJsonArray{-50.0, 0.0, 10.0, 50.0, 80.0, 70.0};
  QJsonObject xyz;                              // {x, y, z}; the left hand by its slot
  xyz[QStringLiteral("slot")] = int(CS_HAND_LEFT);
  xyz[QStringLiteral("itemId")] = 900301;
  QJsonObject size;
  size[QStringLiteral("x")] = 30.0;
  size[QStringLiteral("y")] = 40.0;
  size[QStringLiteral("z")] = 900.0;
  xyz[QStringLiteral("huelleMm")] = size;
  QJsonObject noBox;                            // a part without a box is not a size of 0
  noBox[QStringLiteral("slot")] = int(CS_BELT);
  noBox[QStringLiteral("itemId")] = 900105;
  QJsonObject badBox = noBox;                   // nor is a box turned inside out
  QJsonObject inverted;
  inverted[QStringLiteral("min")] = QJsonArray{10.0, 10.0, 10.0};
  inverted[QStringLiteral("max")] = QJsonArray{0.0, 20.0, 20.0};
  badBox[QStringLiteral("huelleMm")] = inverted;
  QJsonObject body = part(-1, 0, 400, 300, 1750);   // the body belongs to no row

  panel.setReport(report(QJsonArray{plainSize, sixNumbers, xyz, noBox, badBox, body,
                                    QStringLiteral("not an object"), 17}));
  CHECK(panel.pieceText(CS_HEAD) == u("Kopf · ca. 12 × 13 × 14 cm · passt"));
  CHECK(panel.pieceText(CS_SHOULDER) == u("Schulter · ca. 10 × 8,0 × 6,0 cm · passt"));
  // One sword in each hand: the same item twice, told apart by the slot.
  CHECK(panel.verdict(CS_HAND_LEFT) == PrintPanel::TooLarge);
  CHECK(panel.pieceText(CS_HAND_LEFT).contains(u("ca. 3,0 × 4,0 × 90 cm")));
  CHECK(panel.verdict(CS_HAND_RIGHT) == PrintPanel::Unmeasured);
  CHECK(panel.verdict(CS_BELT) == PrintPanel::Unmeasured);

  // The report of a real export with cutting: only the pieces of the cut are in it.
  panel.setReport(report(QJsonArray{
    part(CS_HAND_LEFT, 900301, 30, 40, 240, "Klinge"),
    part(CS_HAND_LEFT, 900301, 30, 40, 230, "Klinge"),
    part(CS_HAND_LEFT, 900301, 30, 40, 220, "Klinge"),
    part(CS_HAND_LEFT, 900301, 30, 40, 210, "Klinge")}));
  CHECK(panel.verdict(CS_HAND_LEFT) == PrintPanel::Fits);
  CHECK(panel.pieceText(CS_HAND_LEFT)
        == u("Schildhand · 4 Teile, größtes ca. 3,0 × 4,0 × 24 cm · passt"));
  // Pieces that were cut for a larger printer are judged as well: 460 mm is not "passt".
  panel.setReport(report(QJsonArray{
    part(CS_HAND_LEFT, 900301, 30, 40, 240, "Klinge"),
    part(CS_HAND_LEFT, 900301, 30, 40, 460, "Klinge")}));
  CHECK(panel.verdict(CS_HAND_LEFT) == PrintPanel::TooLarge);
  CHECK(panel.pieceText(CS_HAND_LEFT)
        == u("Schildhand · 2 Teile, größtes ca. 3,0 × 4,0 × 46 cm · zu groß"));

  // What marks a piece of a cut. The field's type is not fixed anywhere, so everything a
  // writer may put there for "not cut" reads as not cut; otherwise every part of every
  // measurement would be taken for a piece and no row would ever say "in n Teilen".
  auto beltWith = [&panel](const QJsonValue& cutFrom) {
    QJsonObject o = part(CS_BELT, 900105, 62, 41, 20);
    if (cutFrom.isUndefined())
      o.remove(QStringLiteral("schnittVon"));
    else
      o[QStringLiteral("schnittVon")] = cutFrom;
    panel.setReport(report(QJsonArray{o}));
    return panel.pieceText(CS_BELT);
  };
  const QString whole = u("Gürtel · ca. 6,2 × 4,1 × 2,0 cm · passt");
  CHECK(beltWith(QJsonValue(QJsonValue::Undefined)) == whole);
  CHECK(beltWith(QJsonValue(QJsonValue::Null)) == whole);
  CHECK(beltWith(QString()) == whole);
  CHECK(beltWith(QStringLiteral("  ")) == whole);
  CHECK(beltWith(false) == whole);
  CHECK(beltWith(0) == whole);
  CHECK(beltWith(-1) == whole);
  // One piece is "1 Teil", and there is no "largest" of one.
  const QString piece = u("Gürtel · 1 Teil, ca. 6,2 × 4,1 × 2,0 cm · passt");
  CHECK(beltWith(QStringLiteral("Gürtel")) == piece);
  CHECK(beltWith(2) == piece);

  // A report that is not one at all leaves every part unmeasured.
  QJsonObject junk;
  junk[QStringLiteral("teile")] = QStringLiteral("viele");
  junk[QStringLiteral("hinweise")] = 3;
  panel.setReport(junk);
  CHECK(panel.verdict(CS_HAND_LEFT) == PrintPanel::Unmeasured);
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::Unmeasured);
}

// --- the exporter's remarks --------------------------------------------------------------------
void testHints()
{
  PrintPanel panel;
  panel.setPieces(nine());
  CHECK(panel.hintsText().isEmpty());

  // Seven remarks: the first five as they are, then a line that counts the other two.
  QJsonArray seven;
  for (int i = 1; i <= 7; ++i)
    seven.append(u("Bemerkung %1").arg(i));
  QJsonObject r = nineReport();
  r[QStringLiteral("hinweise")] = seven;
  panel.setReport(r);
  QStringList lines = panel.hintsText().split(QLatin1Char('\n'));
  CHECK(lines.size() == 6);
  for (int i = 0; i < 5 && i < lines.size(); ++i)
    CHECK(lines[i].endsWith(u("Bemerkung %1").arg(i + 1)));
  CHECK(lines.last() == u("… und 2 weitere im Bericht neben dem Export."));
  CHECK(!panel.hintsText().contains(u("Bemerkung 6")));
  QWidget* remarks = shows(panel, panel.hintsText());
  CHECK(remarks && remarks->isVisibleTo(&panel));

  // Five are five, with no count. What is not a sentence is not a remark.
  r[QStringLiteral("hinweise")] = QJsonArray{u("eins"), 17, u("   "), u("zwei"), QJsonObject(),
                                             u("drei"), u("vier"), u(" fünf ")};
  panel.setReport(r);
  lines = panel.hintsText().split(QLatin1Char('\n'));
  CHECK(lines.size() == 5);
  CHECK(lines.size() == 5 && lines[1].endsWith(u("zwei")) && lines[4].endsWith(u("fünf")));

  // One remark the length of a file does not push the others off the page.
  r[QStringLiteral("hinweise")] = QJsonArray{QString(50000, QLatin1Char('a')), u("danach")};
  panel.setReport(r);
  lines = panel.hintsText().split(QLatin1Char('\n'));
  CHECK(lines.size() == 2 && lines[0].size() < 500 && lines[1].endsWith(u("danach")));

  // None: nothing shown.
  panel.setReport(nineReport());
  CHECK(panel.hintsText().isEmpty());

  // A figure has no list of pieces, but what the exporter remarks about it is shown all the
  // same, and so is the advice when it does not fit.
  panel.setMode(PrintPanel::Figure);
  CHECK(panel.hintsText().isEmpty() && panel.adviceText().isEmpty());
  panel.setReport(report(QJsonArray{part(-1, 0, 197, 128, 420)},
                         QJsonArray{u("Figur: 212 offene Kanten, nicht wasserdicht.")}));
  CHECK(panel.hintsText().endsWith(u("Figur: 212 offene Kanten, nicht wasserdicht.")));
  remarks = shows(panel, panel.hintsText());
  CHECK(remarks && remarks->isVisibleTo(&panel));
  CHECK(panel.figureVerdict() == PrintPanel::TooLarge);
  CHECK(panel.adviceText().startsWith(u("Die Figur ist größer als der Druckraum.")));
  QWidget* advice = shows(panel, panel.adviceText());
  CHECK(advice && advice->isVisibleTo(&panel));
  panel.setSplit(true);
  CHECK(panel.figureVerdict() == PrintPanel::WillSplit);
  CHECK(panel.adviceText().startsWith(u("Die Figur wird beim Export")));
  // On a printer 450 mm tall the 420 mm stand upright (440 mm of room), and then there is
  // nothing left to advise.
  panel.setBedMm(QVector3D(256, 256, 450));
  CHECK(panel.figureVerdict() == PrintPanel::Fits);
  CHECK(panel.adviceText().isEmpty());
}

// --- the report of a real export ---------------------------------------------------------------
// The application hands the page the report of the export it has just made. That report is
// about the files: the ticked parts only, a cut part as its pieces. The rows are about the
// parts whole, and must go on saying what they said.
void testExportReport()
{
  PrintPanel panel;
  int previews = 0;
  QObject::connect(&panel, &PrintPanel::previewRequested, [&previews]() { ++previews; });
  panel.setPieces(nine());
  panel.setSplit(true);
  panel.resize(384, 900);
  panel.show();
  wait(kSettle);
  CHECK(previews == 1);
  panel.setReport(nineReport());                    // the measurement
  CHECK(panel.pieceText(CS_HEAD) == u("Kopf · ca. 31 × 24 × 22 cm · in 2 Teilen"));
  panel.setPieceChecked(CS_SHOULDER, false);

  // The export: the helmet in two halves of 156 mm, the belt whole and a wall thicker, the
  // unticked shoulders not at all.
  const QJsonObject written = report(
    QJsonArray{part(CS_HEAD, 900101, 156, 244, 221, "Krone"),
               part(CS_HEAD, 900101, 156, 244, 221, "Krone"),
               part(CS_BELT, 900105, 64, 43, 22)},
    QJsonArray{u("Krone: in 2 Teile geschnitten.")});
  panel.setReport(written);
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::WillSplit);
  CHECK(panel.pieceText(CS_HEAD) == u("Kopf · ca. 31 × 24 × 22 cm · in 2 Teilen"));
  CHECK(panel.pieceText(CS_SHOULDER) == u("Schulter · 2 × ca. 27 × 30 × 19 cm · in 8 Teilen"));
  // What the export knows whole it may correct, and its remarks are the ones shown.
  CHECK(panel.pieceText(CS_BELT) == u("Gürtel · ca. 6,4 × 4,3 × 2,2 cm · passt"));
  CHECK(panel.hintsText().endsWith(u("Krone: in 2 Teile geschnitten.")));

  // Cutting switched off again: the next export writes the helmet whole, 312 mm, and that
  // does not fit. With the halves on the row it would still say "passt".
  panel.setSplit(false);
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::TooLarge);
  CHECK(panel.pieceText(CS_HEAD) == u("Kopf · ca. 31 × 24 × 22 cm · zu groß"));
  // A smaller printer with cutting on: cut anew, 170 mm of room on each axis, 2 x 2 x 2.
  panel.setSplit(true);
  panel.setBedMm(QVector3D(180, 180, 180));
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::WillSplit);
  CHECK(panel.pieceText(CS_HEAD).endsWith(u("in 8 Teilen")));
  panel.setBedMm(QVector3D(256, 256, 256));
  // None of this needed a new measurement: the sizes were good all along.
  wait(kSettle);
  CHECK(previews == 1);

  // An empty report takes the sizes away, asked for or not.
  panel.setReport(QJsonObject());
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::Unmeasured);
  CHECK(panel.verdict(CS_BELT) == PrintPanel::Unmeasured);
  panel.setReport(nineReport());

  // The answer to a measurement is another matter: it replaces. After a change of scale a
  // part the answer leaves out has no size -- not the one it had at the old scale.
  panel.setBodyHeightCm(190);
  wait(kSettle);
  CHECK(previews == 2);
  panel.setReport(report(QJsonArray{part(CS_HEAD, 900101, 339, 265, 240)}));
  CHECK(panel.pieceText(CS_HEAD).startsWith(u("Kopf · ca. 34 × 27 × 24 cm")));
  CHECK(panel.verdict(CS_SHOULDER) == PrintPanel::Unmeasured);
  CHECK(panel.verdict(CS_BELT) == PrintPanel::Unmeasured);

  // Pieces are all the page knows (the answer itself came cut, or the export ran before any
  // measurement): it says what it has, and asks for the part whole as soon as the build
  // volume or the cutting changes -- against those the old pieces mean nothing.
  panel.setBodyHeightCm(175);
  wait(kSettle);
  CHECK(previews == 3);
  panel.setReport(written);
  CHECK(panel.pieceText(CS_HEAD) == u("Kopf · 2 Teile, größtes ca. 16 × 24 × 22 cm · passt"));
  wait(kSettle);
  CHECK(previews == 3);                             // a report never asks by itself
  panel.setSplit(false);
  wait(kSettle);
  CHECK(previews == 4);
  panel.setReport(nineReport());
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::TooLarge);
  // With whole sizes on the page the build volume is judged here again, without a run.
  panel.setBedMm(QVector3D(350, 320, 325));
  wait(kSettle);
  CHECK(previews == 4);
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::Fits);

  // The same for a figure: its cut export leaves "in 2 Teilen" on the size line.
  panel.setBedMm(QVector3D(256, 256, 256));
  panel.setSplit(true);
  panel.setMode(PrintPanel::Figure);
  wait(kSettle);
  CHECK(previews == 5);
  panel.setReport(report(QJsonArray{part(-1, 0, 197, 128, 420)}));
  CHECK(panel.figureText() == u("Ergibt ca. 20 × 13 × 42 cm · in 2 Teilen"));
  panel.setReport(report(QJsonArray{part(-1, 0, 197, 128, 210, "Figur"),
                                    part(-1, 0, 197, 128, 210, "Figur")}));
  CHECK(panel.figureText() == u("Ergibt ca. 20 × 13 × 42 cm · in 2 Teilen"));
  panel.setSplit(false);
  CHECK(panel.figureVerdict() == PrintPanel::TooLarge);
}

void testFigure()
{
  PrintPanel panel;
  panel.setMode(PrintPanel::Figure);
  CHECK(panel.figureVerdict() == PrintPanel::Unmeasured);

  // In one piece the report's single part is the figure, whatever slot it names.
  panel.setReport(report(QJsonArray{part(-1, 0, 94, 61, 200)}));
  CHECK(panel.figureVerdict() == PrintPanel::Fits);
  CHECK(panel.figureText() == u("Ergibt ca. 9,4 × 6,1 × 20 cm · passt"));

  QJsonObject named = part(-1, 0, 197, 128, 420);
  named[QStringLiteral("slot")] = QStringLiteral("figur");
  panel.setReport(report(QJsonArray{named}));
  CHECK(panel.figureVerdict() == PrintPanel::TooLarge);
  panel.setSplit(true);
  CHECK(panel.figureVerdict() == PrintPanel::WillSplit);
  CHECK(panel.figureText().endsWith(u("in 2 Teilen")));

  // Sizes measured for a figure are not sizes of wearable parts, and the other way round.
  panel.setMode(PrintPanel::Wearable);
  panel.setMode(PrintPanel::Figure);
  CHECK(panel.figureVerdict() == PrintPanel::Unmeasured);
}

// --- asking for a measurement --------------------------------------------------------------------
void testPreview()
{
  PrintPanel panel;
  int previews = 0;
  bool answerAtOnce = false;
  QObject::connect(&panel, &PrintPanel::previewRequested, [&]() {
    ++previews;
    if (answerAtOnce)
      panel.setReport(nineReport());
  });

  // Hidden: the outfit may change as often as it likes, nothing is measured ...
  panel.setPieces(nine());
  wait(kSettle);
  CHECK(previews == 0);
  // ... until the page is looked at; then once.
  panel.resize(384, 900);
  panel.show();
  wait(kSettle);
  CHECK(previews == 1);
  CHECK(panel.isMeasuring());
  CHECK(panel.pieceText(CS_HEAD) == u("Kopf · Größe wird ermittelt …"));

  // The answer ends the wait and does not ask again: measuring must not feed itself.
  panel.setReport(nineReport());
  CHECK(!panel.isMeasuring());
  wait(kSettle);
  CHECK(previews == 1);

  // The same pieces again (the application reports them on every change of the character):
  // no new measurement, and the sizes stay.
  panel.setPieces(nine());
  wait(kSettle);
  CHECK(previews == 1);
  CHECK(panel.verdict(CS_BELT) == PrintPanel::Fits);

  // Holding the arrow key of the body height asks once, after the last step.
  for (int cm = 160; cm <= 170; ++cm)
    panel.setBodyHeightCm(cm);
  CHECK(previews == 1);
  wait(kSettle);
  CHECK(previews == 2);
  panel.setReport(nineReport());

  // What changes a size asks; what is judged on the page does not.
  panel.setFinePercent(105);
  wait(kSettle);
  CHECK(previews == 3);
  panel.setWall(true, 3.0);
  wait(kSettle);
  CHECK(previews == 4);
  panel.setReport(nineReport());
  panel.setSplit(true);
  panel.setRefine(true);
  panel.setBedMm(QVector3D(220, 220, 250));
  panel.setPieceChecked(CS_HEAD, false);
  wait(kSettle);
  CHECK(previews == 4);

  // A receiver that answers from inside the signal: its report is what the rows show.
  answerAtOnce = true;
  panel.requestPreview();
  wait(kSettle);
  CHECK(previews == 5);
  CHECK(!panel.isMeasuring());
  CHECK(panel.verdict(CS_BELT) == PrintPanel::Fits);
  answerAtOnce = false;

  // An error instead of a report ends the wait as well.
  panel.requestPreview();
  wait(kSettle);
  CHECK(previews == 6 && panel.isMeasuring());
  const QString before = panel.noticeText();
  panel.setNotice(u("Der STL-Exporter fehlt."), true);
  CHECK(!panel.isMeasuring());
  CHECK(panel.pieceText(CS_BELT) == u("Gürtel · Größe nicht ermittelt"));
  // The reason stands under the rows it explains, not under the buttons far below: a
  // refused body height used to read "Größe nicht ermittelt" with no reason in sight.
  CHECK(panel.adviceText() == u("Der STL-Exporter fehlt."));
  CHECK(panel.noticeText() == before);
  // A report that comes takes the reason away.
  panel.setReport(QJsonObject());
  CHECK(!panel.adviceText().contains(u("STL-Exporter")));

  // New pieces are measured; pieces without a part of their own are not worth a run.
  panel.setPieces({{CS_HEAD, 900201, u("Glutgladiatorenhelm"), PrintPanel::OwnModel}});
  wait(kSettle);
  CHECK(previews == 7);
  panel.setPieces({{CS_CHEST, 900103, u("Brustplatte"), PrintPanel::BodySurface}});
  wait(kSettle);
  CHECK(previews == 7);
  CHECK(!panel.isMeasuring());
  // A figure is measured even with nothing on.
  panel.setMode(PrintPanel::Figure);
  wait(kSettle);
  CHECK(previews == 8);
}

// Leaving the page within the 300 ms after a change: the measurement waits until somebody
// looks at the list again, instead of running the exporter for a page nobody sees.
void testLeaving()
{
  PrintPanel panel;
  int previews = 0;
  QObject::connect(&panel, &PrintPanel::previewRequested, [&previews]() { ++previews; });
  panel.resize(384, 900);
  panel.show();
  wait(50);
  panel.setPieces(nine());
  wait(100);
  panel.hide();
  wait(kSettle);
  CHECK(previews == 0);
  CHECK(!panel.isMeasuring());
  panel.show();
  wait(kSettle);
  CHECK(previews == 1);
  CHECK(panel.isMeasuring());
}

// --- the buttons and the notice -----------------------------------------------------------------
void testActions()
{
  PrintPanel panel;
  int exports = 0, handovers = 0;
  QObject::connect(&panel, &PrintPanel::exportRequested, [&](bool handover) {
    ++(handover ? handovers : exports);
  });
  QPushButton* exportButton = button(panel, u("Teile exportieren …"));
  QPushButton* handover = button(panel, u("An Formwerk übergeben"));
  CHECK(exportButton && handover);
  if (!exportButton || !handover)
    return;

  // Dead buttons send nothing.
  exportButton->click();
  handover->click();
  CHECK(exports == 0 && handovers == 0);

  panel.setPieces(nine());
  exportButton->click();
  CHECK(exports == 1 && handovers == 0);
  handover->click();
  CHECK(exports == 1 && handovers == 1);

  // The notice: shown as given, an error told apart, an empty one gone.
  CHECK(panel.noticeText().isEmpty() && !panel.noticeIsError());
  panel.setNotice(u("3 Teile geschrieben."), false);
  CHECK(panel.noticeText() == u("3 Teile geschrieben.") && !panel.noticeIsError());
  panel.setNotice(u("Kein Modell geladen."), true);
  CHECK(panel.noticeText() == u("Kein Modell geladen.") && panel.noticeIsError());
  // An item name is text, not markup.
  panel.setNotice(u("<b>Helm</b> <img src=x>"), false);
  CHECK(panel.noticeText() == u("<b>Helm</b> <img src=x>"));
  panel.setNotice(QString(), true);
  CHECK(panel.noticeText().isEmpty() && !panel.noticeIsError());
}

// Words that are not ours -- a path, an item name, a file name in the exporter's remarks --
// must not widen the page: the inspector does not scroll sideways, so a page that is wider
// than the column loses the right-hand end of every row.
void testLongWords()
{
  PrintPanel panel;
  panel.setPieces(nine());
  panel.setReport(nineReport());
  const int before = panel.minimumSizeHint().width();
  CHECK(before > 0 && before <= 318);       // fits the narrowest inspector (350 less margins)

  const QString path = u("C:\\Users\\Du\\Documents\\MViewer\\")
                       + QString(300, QLatin1Char('W')) + u("\\manifest.json");
  panel.setNotice(path, false);
  CHECK(panel.minimumSizeHint().width() == before);

  QVector<PrintPiece> longNames = nine();
  longNames[1].name = QString(300, QLatin1Char('M'));
  panel.setPieces(longNames);
  QJsonObject r = nineReport();
  r[QStringLiteral("hinweise")] = QJsonArray{QString(300, QLatin1Char('_')) + u(".stl: offen")};
  panel.setReport(r);
  CHECK(panel.minimumSizeHint().width() == before);

  // The notice cannot be marked with the mouse; its context menu copies it whole, unbroken.
  QAction* copy = nullptr;
  for (QAction* a : panel.findChildren<QAction*>())
    if (a->text() == u("Kopieren") && a->parentWidget()
        && a->parentWidget()->accessibleName() == path)
      copy = a;
  CHECK(copy != nullptr);
  if (copy) {
    QGuiApplication::clipboard()->clear();
    copy->trigger();
    CHECK(QGuiApplication::clipboard()->text() == path);
  }

  // An error that brings a whole file along. Laid out in full it froze the page for seconds
  // (megabytes: minutes), on every resize; the page shows the beginning and copies it all.
  const QString blob = u("Fehler beim Lesen: ") + QString(300000, QLatin1Char('#'));
  panel.setNotice(blob, true);
  CHECK(panel.noticeText() == blob);
  QWidget* notice = nullptr;
  for (QWidget* w : panel.findChildren<QWidget*>())
    if (w->accessibleName().startsWith(u("Fehler beim Lesen: ")))
      notice = w;
  CHECK(notice != nullptr);
  if (notice) {
    CHECK(notice->accessibleName().size() <= 4100);     // a page of it, not a file
    CHECK(notice->accessibleName().endsWith(u(" …")));
    panel.resize(350, 900);
    panel.grab();                                    // lays the text out, as a paint would
    CHECK(notice->heightForWidth(318) > 0);
    QGuiApplication::clipboard()->clear();
    for (QAction* a : notice->actions())
      if (a->text() == u("Kopieren"))
        a->trigger();
    CHECK(QGuiApplication::clipboard()->text() == blob);
  }
  CHECK(panel.minimumSizeHint().width() == before);
}

// --- load and save -----------------------------------------------------------------------------
void testStore(const QString& dir)
{
  const QString file = QDir(dir).filePath(QStringLiteral("print.ini"));
  QMap<QString, QString> saved;
  {
    PrintPanel panel;
    panel.setMode(PrintPanel::Figure);
    panel.setBodyHeightCm(182);
    panel.setFigureHeightMm(310);
    panel.setFinePercent(96);
    panel.setBedMm(QVector3D(250, 210, 320));
    panel.setWall(false, 1.6);
    panel.setRefine(true);
    panel.setSplit(true);
    saved = panel.parameters();
    QSettings ini(file, QSettings::IniFormat);
    panel.save(ini);
  }
  {
    PrintPanel panel;
    int changes = 0, previews = 0;
    QObject::connect(&panel, &PrintPanel::settingsChanged, [&changes]() { ++changes; });
    QObject::connect(&panel, &PrintPanel::previewRequested, [&previews]() { ++previews; });
    panel.show();
    wait(kSettle);
    previews = 0;
    QSettings ini(file, QSettings::IniFormat);
    panel.load(ini);
    CHECK(panel.parameters() == saved);
    CHECK(panel.mode() == PrintPanel::Figure);
    CHECK(panel.bodyHeightCm() == 182 && panel.finePercent() == 96);
    CHECK(!panel.wallEnabled() && std::fabs(panel.wallMm() - 1.6) < 1e-9);
    CHECK(panel.refine() && panel.split());
    // One announcement and one measurement for the lot, not one per field.
    CHECK(changes == 1);
    wait(kSettle);
    CHECK(previews == 1);
    // Saving what was loaded changes nothing.
    QSettings again(QDir(dir).filePath(QStringLiteral("again.ini")), QSettings::IniFormat);
    panel.save(again);
    PrintPanel third;
    third.load(again);
    CHECK(third.parameters() == saved);
  }
  {
    // Nothing stored: the page keeps its defaults.
    PrintPanel fresh, loaded;
    QSettings none(QDir(dir).filePath(QStringLiteral("none.ini")), QSettings::IniFormat);
    loaded.load(none);
    CHECK(loaded.parameters() == fresh.parameters());
  }
  {
    // A file edited by hand, or damaged: every value still within the exporter's table.
    QSettings bad(QDir(dir).filePath(QStringLiteral("bad.ini")), QSettings::IniFormat);
    bad.setValue(QStringLiteral("print/mode"), QStringLiteral("'; DROP"));
    bad.setValue(QStringLiteral("print/bodyCm"), 99999);
    bad.setValue(QStringLiteral("print/figureMm"), QStringLiteral("riesig"));
    bad.setValue(QStringLiteral("print/finePct"), -3);
    bad.setValue(QStringLiteral("print/bed"), QStringLiteral("1x1x1"));
    bad.setValue(QStringLiteral("print/wallMm"), QStringLiteral("nan"));
    bad.setValue(QStringLiteral("print/wallOn"), QStringLiteral("vielleicht"));
    bad.sync();
    PrintPanel panel;
    panel.load(bad);
    checkDomains(panel.parameters());
    CHECK(panel.mode() == PrintPanel::Wearable);
    CHECK(panel.bodyHeightCm() == 230);
    CHECK(panel.finePercent() == 80);
    CHECK(panel.figureHeightMm() == 200);    // not a number: the default, not the minimum
    CHECK(panel.wallEnabled() && std::fabs(panel.wallMm() - 2.0) < 1e-9);
    CHECK(panel.parameters().value(QStringLiteral("prep.bed_mm")) == QLatin1String("256x256x256"));
  }
  {
    // A wall that is a word, and one typed the German way ("2,4" is a list of two to the ini
    // format): the default of 2,0 mm, not the 0,8 mm the field would make of a zero.
    QSettings word(QDir(dir).filePath(QStringLiteral("word.ini")), QSettings::IniFormat);
    word.setValue(QStringLiteral("print/wallMm"), QStringLiteral("dick"));
    word.sync();
    PrintPanel panel;
    panel.setWall(true, 3.4);
    panel.load(word);
    CHECK(std::fabs(panel.wallMm() - 2.0) < 1e-9);
    CHECK(panel.parameters().value(QStringLiteral("prep.wall_mm")) == QLatin1String("2"));

    const QString typed = QDir(dir).filePath(QStringLiteral("typed.ini"));
    QFile f(typed);
    CHECK(f.open(QIODevice::WriteOnly));
    f.write("[print]\nwallMm=2,4\nbodyCm=181\n");
    f.close();
    QSettings comma(typed, QSettings::IniFormat);
    PrintPanel second;
    second.setWall(true, 3.4);
    second.load(comma);
    CHECK(second.bodyHeightCm() == 181);            // the file was read
    CHECK(std::fabs(second.wallMm() - 2.0) < 1e-9);
    // A number is still taken as one, and clamped to the field.
    word.setValue(QStringLiteral("print/wallMm"), QStringLiteral("3.6"));
    word.sync();
    panel.load(word);
    CHECK(std::fabs(panel.wallMm() - 3.6) < 1e-9);
    word.setValue(QStringLiteral("print/wallMm"), 0.1);
    word.sync();
    panel.load(word);
    CHECK(std::fabs(panel.wallMm() - 0.8) < 1e-9);
  }
}

// --- the words -----------------------------------------------------------------------------------
void testWords()
{
  // The panel does not include the engine, so its slot names are a table of its own; this
  // is where the table meets the engine's numbering.
  CHECK(PrintPanel::slotLabel(CS_HEAD) == u("Kopf"));
  CHECK(PrintPanel::slotLabel(CS_SHOULDER) == u("Schulter"));
  CHECK(PrintPanel::slotLabel(CS_BOOTS) == u("Füße"));
  CHECK(PrintPanel::slotLabel(CS_BELT) == u("Gürtel"));
  CHECK(PrintPanel::slotLabel(CS_SHIRT) == u("Hemd"));
  CHECK(PrintPanel::slotLabel(CS_PANTS) == u("Beine"));
  CHECK(PrintPanel::slotLabel(CS_CHEST) == u("Brust"));
  CHECK(PrintPanel::slotLabel(CS_BRACERS) == u("Armschienen"));
  CHECK(PrintPanel::slotLabel(CS_GLOVES) == u("Hände"));
  CHECK(PrintPanel::slotLabel(CS_HAND_RIGHT) == u("Waffe"));
  CHECK(PrintPanel::slotLabel(CS_HAND_LEFT) == u("Schildhand"));
  CHECK(PrintPanel::slotLabel(CS_CAPE) == u("Umhang"));
  CHECK(PrintPanel::slotLabel(CS_TABARD) == u("Wappenrock"));
  CHECK(PrintPanel::slotLabel(CS_QUIVER) == u("Köcher"));
  // A slot the engine gains later is named by its number rather than by a neighbour's word.
  CHECK(NUM_CHAR_SLOTS == 14);
  CHECK(PrintPanel::slotLabel(NUM_CHAR_SLOTS) == u("Slot 14"));
  CHECK(PrintPanel::slotLabel(-1) == u("Slot -1"));

  CHECK(PrintPanel::badgeText(PrintPanel::OwnModel) == u("Druckteil"));
  CHECK(PrintPanel::badgeText(PrintPanel::BodySurface) == u("Körperfläche"));
  CHECK(PrintPanel::badgeText(PrintPanel::TextureOnly) == u("nur Textur"));
}

// --- the wheel ---------------------------------------------------------------------------------
// A failed measurement is answered with an error notice. The page must stay where the user
// is typing: with a scale the exporter refuses (a mount), every change at the top asks again,
// and each answer used to pull the page down to the notice.
void testNoticeScroll()
{
  QScrollArea area;
  auto* panel = new PrintPanel;
  area.setWidget(panel);
  area.setWidgetResizable(true);
  area.resize(380, 400);
  area.show();
  wait(50);
  panel->setPieces(nine());
  // The exporter names the scale it refused, so the text differs from one answer to the next.
  int previews = 0;
  QObject::connect(panel, &PrintPanel::previewRequested, [&]() {
    ++previews;
    panel->setNotice(u("Maßstab %1 mm je Einheit liegt außerhalb 200–2500.").arg(1800 + previews),
                     true);
  });
  wait(kSettle);
  CHECK(previews == 1);
  QScrollBar* bar = area.verticalScrollBar();
  CHECK(bar->maximum() > 0);            // the page does scroll at this height
  for (int i = 0; i < 3; ++i) {
    bar->setValue(0);
    panel->setBodyHeightCm(170 + i);
    wait(kSettle);
    CHECK(previews == 2 + i);
    CHECK(bar->value() == 0);
  }

  // The answer to a button is shown: the page goes down to it ...
  QObject::disconnect(panel, &PrintPanel::previewRequested, nullptr, nullptr);
  bar->setValue(0);
  panel->setNotice(u("3 Teile geschrieben."), false);
  wait(50);
  CHECK(bar->value() > 0);
  // ... once; the same message again does not pull the page back down.
  bar->setValue(0);
  panel->setNotice(u("3 Teile geschrieben."), false);
  wait(50);
  CHECK(bar->value() == 0);
}

// A size of any finite number in the report is shown, without an int in between.
void testHugeSize()
{
  PrintPanel panel;
  panel.setPieces(nine());
  panel.setReport(report(QJsonArray{part(CS_HEAD, 900101, 1e30, 3e9, 240)}));
  CHECK(panel.verdict(CS_HEAD) == PrintPanel::TooLarge);
  CHECK(panel.pieceText(CS_HEAD).contains(u(" × 24 cm")));
  CHECK(panel.pieceText(CS_HEAD).contains(u("300000000 × ")));
}

void testWheel()
{
  // Scrolling the page with the pointer over a field must not change the field: a body
  // height that moved by accident rescales every part of the set.
  PrintPanel panel;
  panel.resize(384, 900);
  panel.show();
  wait(50);
  QSpinBox* body = nullptr;
  for (QSpinBox* s : panel.findChildren<QSpinBox*>())
    if (s->value() == 175 && s->suffix() == u(" cm"))
      body = s;
  CHECK(body != nullptr);
  if (!body)
    return;
  CHECK(!body->hasFocus());
  const QPointF at(body->width() / 2.0, body->height() / 2.0);
  QWheelEvent turn(at, body->mapToGlobal(at.toPoint()), QPoint(), QPoint(0, 120), Qt::NoButton,
                   Qt::NoModifier, Qt::NoScrollPhase, false);
  QApplication::sendEvent(body, &turn);
  CHECK(panel.bodyHeightCm() == 175);
  CHECK(!body->hasFocus());             // and the wheel does not hand it the focus either

  // With the keyboard focus the wheel is meant, and works as in any spin box.
  panel.activateWindow();
  body->setFocus();
  wait(50);
  CHECK(body->hasFocus());
  QWheelEvent meant(at, body->mapToGlobal(at.toPoint()), QPoint(), QPoint(0, 120), Qt::NoButton,
                    Qt::NoModifier, Qt::NoScrollPhase, false);
  QApplication::sendEvent(body, &meant);
  CHECK(panel.bodyHeightCm() == 176);
}

}  // namespace

int main(int argc, char** argv)
{
  QApplication app(argc, argv);
  // As on the user's machine. Parameters must come out the same under any locale.
  QLocale::setDefault(QLocale(QLocale::German, QLocale::Germany));
  typo::loadFonts();
  app.setStyleSheet(Theme::sheet());

  QTemporaryDir dir;
  CHECK(dir.isValid());

  testKeyTable();
  testModes();
  testPieces();
  testTabOrder();
  testSettings();
  testBedRules();
  testVerdicts();
  testReportShapes();
  testHints();
  testExportReport();
  testFigure();
  testPreview();
  testLeaving();
  testActions();
  testLongWords();
  testStore(dir.path());
  testWords();
  testWheel();
  testNoticeScroll();
  testHugeSize();

  if (failures == 0)
    std::printf("printpaneltest: all checks passed\n");
  else
    std::printf("printpaneltest: %d check(s) FAILED\n", failures);
  return failures;
}
