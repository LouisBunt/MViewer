#include "PrintPanel.h"

#include <algorithm>
#include <cmath>
#include <functional>

#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonValue>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QShowEvent>
#include <QSpinBox>
#include <QTextLayout>
#include <QTextOption>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "Theme.h"
#include "UiKit.h"

namespace {

QString utf8(const char* s) { return QString::fromUtf8(s); }

// Air kept between a part and each wall of the build volume. Fixed: nobody tunes it, and a
// second number beside the build volume would only invite the question which of the two to
// change.
const double kMarginMm = 5.0;

// One model unit is a yard (PrintMesh::MM_PER_MODEL_UNIT). The panel never chooses the
// "faktor" mode, but the key is sent every time, and it carries a value that is valid
// whichever way the exporter checks it.
const double kUnitMm = 914.4;

// The exporter's own two constants (PrintCut.cpp): a size that is "exactly the bed" after a
// float multiplication must not cost a cut, and a plan of more parts than this is a mistake
// in the numbers, not a plan.
const double kFitSlack = 1e-6;
const int kMaxSplitParts = 512;

// Long enough that holding an arrow key of a spin box asks once, short enough to feel live.
const int kPreviewDelayMs = 300;

// One past the largest slot a row or a report may name: the engine's CharSlots
// (NUM_CHAR_SLOTS). The exporter rejects the whole recipe for one slot it does not know, so a
// slot beyond these must not reach parts.slots, or neither export nor measurement runs.
const int kSlotLimit = 14;

// The exporter's remarks are a summary on the page: so many of them, each so long, and so
// much text in one message. The report beside the export has the rest; "Kopieren" has all of
// a message.
const int kHintsShown = 5;
const int kHintChars = 400;
const int kShownChars = 1500;

const int kBodyDefaultCm = 175;
const int kFigureDefaultMm = 200;   // the old export tab's default, for the same reason
const double kWallDefaultMm = 2.0;

// Build volumes of widespread printers, by size; 256 mm cubed is the default.
struct Bed { int x, y, z; };
const Bed kBeds[] = {
  {180, 180, 180}, {250, 210, 210}, {220, 220, 250},
  {256, 256, 256}, {250, 220, 270}, {350, 320, 325}
};
const int kDefaultBed = 3;
const int kBedCount = (int)(sizeof(kBeds) / sizeof(kBeds[0]));

// The six ways to match the axes of a part to those of the bed, as PrintCut tries them.
const int kTurns[6][3] = {{0, 1, 2}, {1, 0, 2}, {0, 2, 1}, {2, 1, 0}, {1, 2, 0}, {2, 0, 1}};

bool roomOnBed(const QVector3D& bedMm, double marginMm, double room[3])
{
  if (!std::isfinite(marginMm))
    return false;
  const double margin = marginMm > 0.0 ? marginMm : 0.0;
  for (int k = 0; k < 3; ++k) {
    const double side = bedMm[k];
    if (!std::isfinite(side))
      return false;
    room[k] = side - 2.0 * margin;
    if (!(room[k] > 0.0))
      return false;
  }
  return true;
}

bool sizeIsValid(const QVector3D& sizeMm)
{
  for (int k = 0; k < 3; ++k)
    if (!std::isfinite(sizeMm[k]) || sizeMm[k] < 0.0f)
      return false;
  return true;
}

// How many equal parts a length needs to fit into the room; 0 for "too many to be meant".
int partsAlong(double length, double room)
{
  const double ratio = length / room;
  if (ratio <= 1.0 + kFitSlack)
    return 1;
  if (!(ratio <= double(kMaxSplitParts)))
    return 0;
  return (int)std::ceil(ratio - kFitSlack);
}

// A parameter value: plain digits and a point, whatever the system's locale says, because
// the plug-in reads it with the C library.
QString number(double v)
{
  return QString::number(v, 'g', 10);
}

QString flag(bool on)
{
  return on ? QStringLiteral("1") : QStringLiteral("0");
}

QString bedString(const QVector3D& bedMm)
{
  return QString::fromLatin1("%1x%2x%3")
    .arg(qRound(bedMm.x())).arg(qRound(bedMm.y())).arg(qRound(bedMm.z()));
}

bool parseBed(const QString& text, QVector3D* bedMm)
{
  const QStringList f = text.split(QLatin1Char('x'));
  if (f.size() != 3)
    return false;
  int v[3];
  for (int k = 0; k < 3; ++k) {
    bool ok = false;
    v[k] = f[k].trimmed().toInt(&ok);
    if (!ok || v[k] < 50 || v[k] > 2000)
      return false;
  }
  *bedMm = QVector3D((float)v[0], (float)v[1], (float)v[2]);
  return true;
}

// One edge in centimetres, the German way: whole numbers once a decimal no longer matters.
QString centimetres(double mm)
{
  QLocale de(QLocale::German, QLocale::Germany);
  de.setNumberOptions(QLocale::OmitGroupSeparator);
  const double cm = mm / 10.0;
  if (cm < 9.95)
    return de.toString(cm, 'f', 1);
  // Not qRound: a size from the report may be any finite number, and one past int is
  // undefined there.
  return de.toString(std::round(cm), 'f', 0);
}

QString boxText(const QVector3D& sizeMm)
{
  return utf8("ca. %1 × %2 × %3 cm")
    .arg(centimetres(sizeMm.x()), centimetres(sizeMm.y()), centimetres(sizeMm.z()));
}

// The first so many characters of a text and an ellipsis, never half of a surrogate pair.
QString shortened(const QString& text, int chars)
{
  if (text.size() <= chars)
    return text;
  int cut = chars;
  if (cut > 0 && text.at(cut - 1).isHighSurrogate())
    --cut;
  return text.left(cut) + utf8(" …");
}

double longestEdge(const QVector3D& s)
{
  return qMax(qMax(s.x(), s.y()), s.z());
}

QVector3D largest(const QVector<QVector3D>& sizes)
{
  QVector3D best;
  for (const QVector3D& s : sizes)
    if (longestEdge(s) > longestEdge(best))
      best = s;
  return best;
}

// --- reading the parts report ------------------------------------------------------------------

bool vec3At(const QJsonArray& a, int first, QVector3D* out)
{
  if (a.size() < first + 3)
    return false;
  float v[3];
  for (int k = 0; k < 3; ++k) {
    if (!a.at(first + k).isDouble())
      return false;
    v[k] = (float)a.at(first + k).toDouble();
  }
  *out = QVector3D(v[0], v[1], v[2]);
  return true;
}

// The size of a part from its "huelleMm". The exporter's report is written by another
// package, so every shape a bounding box is commonly given in is read: {min:[..],max:[..]},
// [[min],[max]], six numbers, a plain size of three numbers, or {x,y,z}.
bool sizeFromJson(const QJsonValue& v, QVector3D* sizeMm)
{
  QVector3D lo, hi;
  bool box = false, plain = false;
  if (v.isObject()) {
    const QJsonObject o = v.toObject();
    if (o.value(QLatin1String("min")).isArray() && o.value(QLatin1String("max")).isArray()) {
      box = vec3At(o.value(QLatin1String("min")).toArray(), 0, &lo)
            && vec3At(o.value(QLatin1String("max")).toArray(), 0, &hi);
    } else if (o.value(QLatin1String("x")).isDouble() && o.value(QLatin1String("y")).isDouble()
               && o.value(QLatin1String("z")).isDouble()) {
      hi = QVector3D((float)o.value(QLatin1String("x")).toDouble(),
                     (float)o.value(QLatin1String("y")).toDouble(),
                     (float)o.value(QLatin1String("z")).toDouble());
      plain = true;
    }
  } else if (v.isArray()) {
    const QJsonArray a = v.toArray();
    if (a.size() == 2 && a.at(0).isArray() && a.at(1).isArray())
      box = vec3At(a.at(0).toArray(), 0, &lo) && vec3At(a.at(1).toArray(), 0, &hi);
    else if (a.size() == 6)
      box = vec3At(a, 0, &lo) && vec3At(a, 3, &hi);
    else if (a.size() == 3)
      plain = vec3At(a, 0, &hi);
  }
  if (!box && !plain)
    return false;
  const QVector3D size = box ? hi - lo : hi;
  if (!sizeIsValid(size))
    return false;
  *sizeMm = size;
  return true;
}

// A slot in the report: the CharSlots number, or, should the exporter write a name, the
// names a slot goes by. -1 for anything else (the body, an unknown word).
int slotFromJson(const QJsonValue& v)
{
  if (v.isDouble()) {
    const double d = v.toDouble();
    return d >= 0.0 && d < double(kSlotLimit) && d == std::floor(d) ? (int)d : -1;
  }
  if (!v.isString())
    return -1;
  const QString raw = v.toString().trimmed();
  bool ok = false;
  const int n = raw.toInt(&ok);
  if (ok)
    return n >= 0 && n < kSlotLimit ? n : -1;

  QString key;
  for (const QChar c : raw.toLower()) {
    if (c == QChar(0x00E4)) key += QLatin1String("ae");
    else if (c == QChar(0x00F6)) key += QLatin1String("oe");
    else if (c == QChar(0x00FC)) key += QLatin1String("ue");
    else if (c == QChar(0x00DF)) key += QLatin1String("ss");
    else if (c.isLetterOrNumber()) key += c;
  }
  static const struct { const char* word; int slot; } kNames[] = {
    {"kopf", 0}, {"head", 0}, {"helm", 0},
    {"schulter", 1}, {"shoulder", 1},
    {"fuesse", 2}, {"stiefel", 2}, {"boots", 2}, {"feet", 2},
    {"guertel", 3}, {"belt", 3}, {"hemd", 4}, {"shirt", 4},
    {"beine", 5}, {"hose", 5}, {"pants", 5}, {"legs", 5},
    {"brust", 6}, {"chest", 6}, {"armschienen", 7}, {"bracers", 7},
    {"haende", 8}, {"handschuhe", 8}, {"gloves", 8}, {"hands", 8},
    {"handrechts", 9}, {"handright", 9}, {"mainhand", 9}, {"waffe", 9},
    {"handlinks", 10}, {"handleft", 10}, {"offhand", 10}, {"schildhand", 10},
    {"nebenhand", 10}, {"schild", 10},
    {"umhang", 11}, {"cape", 11}, {"cloak", 11},
    {"wappenrock", 12}, {"tabard", 12}, {"koecher", 13}, {"quiver", 13}
  };
  for (const auto& name : kNames)
    if (key.startsWith(QLatin1String(name.word)))
      return name.slot;
  return -1;
}

// Whether a part of the report is a piece of a cut, from its "schnittVon". The plan fixes the
// field's name, not its type. A piece names what it was cut from: a text that is not empty,
// or a number above zero. Nothing, "", false, 0 and -1 all read as "not cut" -- taking a
// whole part for a piece would cost every row its "in n Teilen", on every measurement.
bool cutFromJson(const QJsonValue& v)
{
  if (v.isString())
    return !v.toString().trimmed().isEmpty();
  return v.isDouble() && v.toDouble() > 0.0;
}

// --- the row's two small widgets -----------------------------------------------------------------

// What a piece is, as a tinted tag: a signal colour as a 14 % tint with the word in the
// colour itself, never a row fill (Theme.h, "Signals").
class Pill : public QWidget
{
public:
  Pill(const QString& text, const QColor& colour, QWidget* parent = nullptr)
    : QWidget(parent), text_(text), colour_(colour)
  {
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAccessibleName(text);
  }

  QSize sizeHint() const override
  {
    const QFontMetrics fm(typo::font(typo::Caption));
    return QSize(fm.horizontalAdvance(text_) + 2 * met::sp(met::Gap), ui::px(18));
  }
  QSize minimumSizeHint() const override { return sizeHint(); }

protected:
  void paintEvent(QPaintEvent*) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    QColor tint = colour_;
    tint.setAlphaF(0.14);
    p.setPen(Qt::NoPen);
    p.setBrush(tint);
    p.drawRoundedRect(rect(), met::rCtl(), met::rCtl());
    p.setPen(colour_);
    p.setFont(typo::font(typo::Caption));
    p.drawText(rect(), Qt::AlignCenter | Qt::TextSingleLine, text_);
  }

private:
  QString text_;
  QColor colour_;
};

// A row that ticks its box wherever it is clicked. The box alone is a 15 px target, and the
// name beside it cannot be the box's own text: a check box does not shorten a long item name,
// it widens the panel.
class PieceRow : public QWidget
{
public:
  std::function<void()> clicked;

protected:
  void mouseReleaseEvent(QMouseEvent* e) override
  {
    if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && clicked)
      clicked();
    QWidget::mouseReleaseEvent(e);
  }
};

QLabel* hint(const QString& text)
{
  auto* l = new QLabel(text);
  l->setFont(typo::font(typo::Small));
  l->setProperty("role", "hint");
  l->setWordWrap(true);
  // Item names and the exporter's hints end up in these; none of it is markup.
  l->setTextFormat(Qt::PlainText);
  return l;
}

void setState(QLabel* label, const char* state)
{
  if (label->property("state").toString() == QLatin1String(state))
    return;
  label->setProperty("state", QLatin1String(state));
  Theme::repolish(label);
}

}  // namespace

// =================================================================================================
// text from outside
// =================================================================================================

// A message whose words are not ours: the path of an export, a file name out of the report.
//
// A word-wrapping QLabel is at least as wide as its longest word, and a path is one word. One
// long folder name would widen the whole page past the inspector and cut every row off at the
// right. This breaks a line inside a word when it has to, and takes whatever width it is
// given. It cannot be marked with the mouse; instead the context menu copies the whole text,
// unbroken, which is what a path is wanted for.
class PrintPanelText : public QWidget
{
public:
  explicit PrintPanelText(typo::Style style, QWidget* parent = nullptr)
    : QWidget(parent), font_(typo::font(style)), colour_(tok::fgMuted)
  {
    // Preferred, as a QLabel: a fixed height would be taken from sizeHint(), which is asked
    // before the width is known, and the layout would then cut the last lines off.
    QSizePolicy policy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    auto* copy = new QAction(utf8("Kopieren"), this);
    QObject::connect(copy, &QAction::triggered, this,
                     [this]() { QGuiApplication::clipboard()->setText(text_); });
    addAction(copy);
    setContextMenuPolicy(Qt::ActionsContextMenu);
  }

  QString text() const { return text_; }
  void setText(const QString& text)
  {
    if (text == text_)
      return;
    text_ = text;
    // An error that carries a whole file with it: laying out a line that long takes seconds,
    // megabytes take minutes, and it happens on every resize. The page shows the beginning;
    // "Kopieren" still hands out all of it.
    shown_ = shortened(text, kShownChars);
    laidWidth_ = -1;
    setAccessibleName(shown_);
    updateGeometry();
    update();
  }
  void setColour(const QColor& colour)
  {
    colour_ = colour;
    update();
  }

  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int w) const override
  {
    // A layout asks this several times over for the same width.
    if (w != laidWidth_) {
      laidHeight_ = lay(w, nullptr);
      laidWidth_ = w;
    }
    return laidHeight_;
  }
  QSize sizeHint() const override
  {
    const int w = width() > 0 ? width() : ui::px(200);
    return QSize(w, heightForWidth(w));
  }
  QSize minimumSizeHint() const override { return QSize(0, 0); }

protected:
  void paintEvent(QPaintEvent*) override
  {
    QPainter p(this);
    p.setPen(colour_);
    lay(width(), &p);
  }

private:
  // Breaks the text into lines of the given width and returns the height they take; with a
  // painter, draws them as well. One routine for both, so that what is measured is what is
  // drawn.
  int lay(int lineWidth, QPainter* painter) const
  {
    if (shown_.isEmpty() || lineWidth <= 0)
      return 0;
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    qreal y = 0.0;
    const QStringList paragraphs = shown_.split(QLatin1Char('\n'));
    for (const QString& paragraph : paragraphs) {
      if (paragraph.isEmpty()) {
        y += QFontMetricsF(font_).lineSpacing();
        continue;
      }
      QTextLayout layout(paragraph, font_);
      layout.setTextOption(option);
      layout.beginLayout();
      for (;;) {
        QTextLine line = layout.createLine();
        if (!line.isValid())
          break;
        line.setLineWidth(lineWidth);
        line.setPosition(QPointF(0.0, y));
        y += line.height();
      }
      layout.endLayout();
      if (painter)
        layout.draw(painter, QPointF(0.0, 0.0));
    }
    return (int)std::ceil(y);
  }

  QString text_;    // all of it, for "Kopieren"
  QString shown_;   // what is drawn
  QFont font_;
  QColor colour_;
  mutable int laidWidth_ = -1;   // the width laidHeight_ was worked out for
  mutable int laidHeight_ = 0;
};

// =================================================================================================
// the rules that need no widget
// =================================================================================================

QStringList PrintPanel::parameterKeys()
{
  return {
    QStringLiteral("fit.body_mm"), QStringLiteral("fit.fine_pct"),
    QStringLiteral("fit.mm_per_unit"), QStringLiteral("fit.mode"),
    QStringLiteral("out.dry_run"), QStringLiteral("parts.mode"), QStringLiteral("parts.slots"),
    QStringLiteral("prep.bed_mm"), QStringLiteral("prep.margin_mm"),
    QStringLiteral("prep.refine"), QStringLiteral("prep.split"), QStringLiteral("prep.wall_mm"),
    QStringLiteral("print.height_mm")
  };
}

bool PrintPanel::fitsBed(QVector3D sizeMm, QVector3D bedMm, double marginMm)
{
  double room[3];
  if (!roomOnBed(bedMm, marginMm, room) || !sizeIsValid(sizeMm))
    return false;
  for (int t = 0; t < 6; ++t) {
    bool fits = true;
    for (int k = 0; k < 3; ++k)
      if (double(sizeMm[k]) > room[kTurns[t][k]] * (1.0 + kFitSlack))
        fits = false;
    if (fits)
      return true;
  }
  return false;
}

int PrintPanel::splitParts(QVector3D sizeMm, QVector3D bedMm, double marginMm)
{
  double room[3];
  if (!roomOnBed(bedMm, marginMm, room) || !sizeIsValid(sizeMm))
    return 0;
  // The fewest parts over the six ways of laying the piece down, as PrintCut::planSplit.
  int best = 0;
  for (int t = 0; t < 6; ++t) {
    int total = 1;
    for (int k = 0; k < 3 && total > 0; ++k)
      total *= partsAlong(sizeMm[k], room[kTurns[t][k]]);
    if (total > 0 && (best == 0 || total < best))
      best = total;
  }
  return best > kMaxSplitParts ? 0 : best;
}

QString PrintPanel::slotLabel(int slot)
{
  // In the order of the engine's CharSlots (wow_enums.h); the words are the equipment
  // list's (CharacterPanel.cpp). printpaneltest holds the two together.
  static const char* const kLabels[] = {
    "Kopf", "Schulter", "Füße", "Gürtel", "Hemd", "Beine", "Brust", "Armschienen",
    "Hände", "Waffe", "Schildhand", "Umhang", "Wappenrock", "Köcher"
  };
  const int count = (int)(sizeof(kLabels) / sizeof(kLabels[0]));
  if (slot >= 0 && slot < count)
    return utf8(kLabels[slot]);
  return utf8("Slot %1").arg(slot);
}

QString PrintPanel::badgeText(int kind)
{
  switch (kind) {
    case OwnModel:    return utf8("Druckteil");
    case BodySurface: return utf8("Körperfläche");
    default:          return utf8("nur Textur");
  }
}

// =================================================================================================
// construction
// =================================================================================================

PrintPanel::PrintPanel(QWidget* parent) : QWidget(parent)
{
  setAttribute(Qt::WA_StyledBackground, true);
  setProperty("role", "panel");

  quiet_ = true;

  previewTimer_ = new QTimer(this);
  previewTimer_->setSingleShot(true);
  previewTimer_->setInterval(kPreviewDelayMs);
  connect(previewTimer_, &QTimer::timeout, this, &PrintPanel::firePreview);

  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(met::sp(met::Gap));

  buildScale(col);
  col->addSpacing(met::sp(met::Gap));
  buildPieces(col);
  col->addSpacing(met::sp(met::Gap));
  buildBed(col);
  col->addSpacing(met::sp(met::Gap));
  buildPrep(col);
  col->addSpacing(met::sp(met::Gap));
  buildActions(col);
  col->addStretch(1);

  quiet_ = false;
  applyMode();
  refresh();
}

void PrintPanel::buildScale(QVBoxLayout* col)
{
  col->addWidget(uikit::sectionLabel(utf8("MASSSTAB")));

  modeBar_ = new SegmentedBar(SegmentedBar::Radio);
  modeBar_->addSegment(utf8("Tragbar"), QString(),
                       utf8("Tragbar (Körpergröße cm): alle Teile in einem Maßstab, passend "
                            "zu dir"));
  modeBar_->addSegment(utf8("Figur"), QString(),
                       utf8("Figur (Höhe mm): die ganze Figur in einem Stück"));
  modeBar_->setAccessibleName(utf8("Art des Drucks"));
  // The two halves share the column's width; left to their own size they float in the middle.
  for (QToolButton* b : modeBar_->findChildren<QToolButton*>())
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  connect(modeBar_, &SegmentedBar::activated, this,
          [this](int index) { setMode(index == 1 ? Figure : Wearable); });
  col->addWidget(modeBar_);

  const QString lBody = utf8("Körpergröße");
  const QString lFine = utf8("Feinanpassung");
  const QString lHeight = utf8("Höhe");
  const int column = PropertyRow::measureColumn(
    {lBody, lFine, lHeight, utf8("Druckraum"), utf8("B × T × H")});

  // A spin box in a scrolling page changes under the wheel while the page is being scrolled,
  // and a body height that moved by accident spoils every part of a set without a word. So
  // the wheel only reaches a box that has the keyboard focus (eventFilter).
  auto guard = [this](QWidget* w) {
    w->setFocusPolicy(Qt::StrongFocus);
    w->installEventFilter(this);
  };

  body_ = new QSpinBox;
  body_->setRange(80, 230);
  body_->setValue(kBodyDefaultCm);
  body_->setSuffix(utf8(" cm"));
  body_->setAccessibleName(utf8("Körpergröße in Zentimetern"));
  body_->setToolTip(utf8("Deine Körpergröße. Daraus ergibt sich ein Maßstab für alle Teile: "
                         "die Figur im Fenster wird so groß gerechnet wie du."));
  guard(body_);
  connect(body_, QOverload<int>::of(&QSpinBox::valueChanged), this,
          [this]() { settingChanged(true); });
  bodyRow_ = new PropertyRow(lBody, body_, column);
  col->addWidget(bodyRow_);

  fine_ = new QSpinBox;
  fine_->setRange(80, 125);
  fine_->setValue(100);
  fine_->setSuffix(utf8(" %"));
  fine_->setAccessibleName(utf8("Feinanpassung in Prozent"));
  fine_->setToolTip(utf8("Alle Teile etwas größer oder kleiner, etwa für Polster unter dem "
                         "Helm. 100 % lässt den Maßstab, wie er ist."));
  guard(fine_);
  connect(fine_, QOverload<int>::of(&QSpinBox::valueChanged), this,
          [this]() { settingChanged(true); });
  fineRow_ = new PropertyRow(lFine, fine_, column);
  col->addWidget(fineRow_);

  height_ = new QSpinBox;
  // The range of the old export tab; the exporter itself takes 10 to 2000 mm.
  height_->setRange(20, 600);
  height_->setSingleStep(10);
  height_->setValue(kFigureDefaultMm);
  height_->setSuffix(utf8(" mm"));
  height_->setAccessibleName(utf8("Höhe der Figur in Millimetern"));
  guard(height_);
  connect(height_, QOverload<int>::of(&QSpinBox::valueChanged), this,
          [this]() { settingChanged(true); });
  heightRow_ = new PropertyRow(lHeight, height_, column);
  col->addWidget(heightRow_);

  figureRow_ = new QWidget;
  auto* fr = new QHBoxLayout(figureRow_);
  fr->setContentsMargins(0, 0, 0, 0);
  fr->setSpacing(met::sp(met::Snug));
  figureLabel_ = new ElidedLabel;
  figureLabel_->setFont(typo::font(typo::Small));
  figureLabel_->setProperty("role", "hint");
  fr->addWidget(figureLabel_, 1);
  figureVerdictLabel_ = new QLabel;
  figureVerdictLabel_->setFont(typo::font(typo::Small));
  figureVerdictLabel_->setProperty("role", "hint");
  fr->addWidget(figureVerdictLabel_);
  col->addWidget(figureRow_);

  scaleHint_ = hint(QString());
  col->addWidget(scaleHint_);
}

void PrintPanel::buildPieces(QVBoxLayout* col)
{
  piecesSection_ = new QWidget;
  auto* pc = new QVBoxLayout(piecesSection_);
  pc->setContentsMargins(0, 0, 0, 0);
  pc->setSpacing(met::sp(met::Gap));

  auto* head = new QHBoxLayout;
  head->setContentsMargins(0, 0, 0, 0);
  head->setSpacing(met::sp(met::Gap));
  head->addWidget(uikit::sectionLabel(utf8("TEILE")));
  head->addStretch(1);
  piecesCount_ = new QLabel;
  piecesCount_->setFont(typo::font(typo::Caption));
  piecesCount_->setProperty("role", "caption");
  head->addWidget(piecesCount_);
  pc->addLayout(head);

  rowsLayout_ = new QVBoxLayout;
  rowsLayout_->setContentsMargins(0, 0, 0, 0);
  rowsLayout_->setSpacing(met::sp(met::Tight));
  pc->addLayout(rowsLayout_);

  // The empty state says what to do next; a blank list under a heading says nothing.
  emptyState_ = new QWidget;
  auto* ec = new QVBoxLayout(emptyState_);
  ec->setContentsMargins(0, met::sp(met::Snug), 0, met::sp(met::Snug));
  ec->setSpacing(met::sp(met::Snug));
  auto* emptyTitle = new QLabel(utf8("Noch nichts angelegt"));
  emptyTitle->setFont(typo::font(typo::Strong));
  ec->addWidget(emptyTitle);
  ec->addWidget(hint(utf8("Wähle links unter „Items“ ein Set oder ein einzelnes Teil. Hier "
                          "steht dann, was davon ein eigenes Druckteil ist und wie groß es "
                          "wird.")));
  pc->addWidget(emptyState_);

  col->addWidget(piecesSection_);

  figureNote_ = hint(utf8("Die Figur wird so geschrieben, wie sie im Fenster steht: Körper "
                          "und alles Angelegte in einem Stück, in dieser Pose."));
  col->addWidget(figureNote_);

  // In the page's column, not in the list's: a figure has no list, and what the exporter
  // remarks about a figure ("nicht wasserdicht") matters as much as about a helmet.
  advice_ = hint(QString());
  col->addWidget(advice_);
  hintsLabel_ = new PrintPanelText(typo::Small);
  col->addWidget(hintsLabel_);
}

void PrintPanel::buildBed(QVBoxLayout* col)
{
  col->addWidget(uikit::sectionLabel(utf8("DRUCKRAUM")));

  bed_ = uikit::wideCombo();
  for (const Bed& b : kBeds)
    bed_->addItem(utf8("%1 × %2 × %3 mm").arg(b.x).arg(b.y).arg(b.z));
  bed_->addItem(utf8("Eigene Maße …"));
  bed_->setCurrentIndex(kDefaultBed);
  bed_->setAccessibleName(utf8("Druckraum"));
  bed_->setToolTip(utf8("Der Bauraum deines Druckers: Breite × Tiefe × Höhe. Gerechnet wird "
                        "mit 5 mm Luft zu jeder Seite; ein Teil darf dabei gedreht liegen."));
  bed_->setFocusPolicy(Qt::StrongFocus);
  bed_->installEventFilter(this);
  col->addWidget(bed_);

  customRow_ = new QWidget;
  auto* cr = new QHBoxLayout(customRow_);
  cr->setContentsMargins(0, 0, 0, 0);
  cr->setSpacing(met::sp(met::Snug));
  auto axis = [this, cr](const char* name, int value) {
    auto* s = new QSpinBox;
    s->setRange(50, 2000);
    s->setSingleStep(10);
    s->setValue(value);
    s->setAccessibleName(utf8("%1 des Druckraums in Millimetern").arg(utf8(name)));
    s->setToolTip(utf8("%1 in mm").arg(utf8(name)));
    s->setFocusPolicy(Qt::StrongFocus);
    s->installEventFilter(this);
    connect(s, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this]() { settingChanged(false); });
    cr->addWidget(s, 1);
    return s;
  };
  bedX_ = axis("Breite", kBeds[kDefaultBed].x);
  bedY_ = axis("Tiefe", kBeds[kDefaultBed].y);
  bedZ_ = axis("Höhe", kBeds[kDefaultBed].z);
  auto* unit = new QLabel(utf8("mm"));
  unit->setFont(typo::font(typo::Small));
  unit->setProperty("role", "hint");
  cr->addWidget(unit);
  customRow_->setVisible(false);
  col->addWidget(customRow_);

  lastBed_ = bedMm();
  connect(bed_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
    const bool custom = index >= kBedCount;
    if (custom) {
      // The three fields start from the build volume that was showing, not from whatever
      // they held the last time: the usual case is "like that one, but taller".
      const bool was = quiet_;
      quiet_ = true;
      bedX_->setValue(qRound(lastBed_.x()));
      bedY_->setValue(qRound(lastBed_.y()));
      bedZ_->setValue(qRound(lastBed_.z()));
      quiet_ = was;
    } else {
      lastBed_ = bedMm();
    }
    customRow_->setVisible(custom);
    settingChanged(false);
  });
}

void PrintPanel::buildPrep(QVBoxLayout* col)
{
  col->addWidget(uikit::sectionLabel(utf8("AUFBEREITUNG")));

  auto* wallRow = new QHBoxLayout;
  wallRow->setContentsMargins(0, 0, 0, 0);
  wallRow->setSpacing(met::sp(met::Gap));
  wallOn_ = new QCheckBox(utf8("Wandstärke"));
  wallOn_->setChecked(true);
  wallOn_->setToolTip(utf8("Offene Teile sind hauchdünne Flächen und so nicht druckbar. "
                           "Sie bekommen nach innen eine Wand dieser Stärke. Geschlossene "
                           "Teile bleiben, wie sie sind."));
  wallRow->addWidget(wallOn_, 1);
  wall_ = new QDoubleSpinBox;
  // "2,0 mm", not "2.0 mm"; the parameter is written with a point regardless (number()).
  wall_->setLocale(QLocale(QLocale::German, QLocale::Germany));
  wall_->setDecimals(1);
  wall_->setRange(0.8, 6.0);
  wall_->setSingleStep(0.2);
  wall_->setValue(kWallDefaultMm);
  wall_->setSuffix(utf8(" mm"));
  wall_->setAccessibleName(utf8("Wandstärke in Millimetern"));
  wall_->setFixedWidth(ui::px(104));
  wall_->setFocusPolicy(Qt::StrongFocus);
  wall_->installEventFilter(this);
  wallRow->addWidget(wall_);
  col->addLayout(wallRow);
  // Said on the page, not only in a tooltip: a helmet that is already a closed body comes
  // out exactly as thick as it was, and nobody should wait for a wall that is not coming.
  auto* wallNote = new QHBoxLayout;
  wallNote->setContentsMargins(0, 0, 0, 0);
  wallNote->setSpacing(0);
  wallNote->addSpacing(ui::px(15) + met::sp(met::Gap));   // under the text, past the box
  wallNote->addWidget(hint(utf8("Gilt nur für offene Teile.")), 1);
  col->addLayout(wallNote);
  connect(wallOn_, &QCheckBox::toggled, this, [this](bool on) {
    wall_->setEnabled(on);
    settingChanged(true);
  });
  connect(wall_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
          [this]() { settingChanged(true); });

  refine_ = new QCheckBox(utf8("Glätten (erfindet kein Detail)"));
  refine_->setToolTip(utf8("Unterteilt die Flächen und rundet die Kanten alter, grober "
                           "Modelle. Was nur aufgemalt ist, wird dadurch nicht plastisch."));
  connect(refine_, &QCheckBox::toggled, this, [this]() { settingChanged(false); });
  col->addWidget(refine_);

  split_ = new QCheckBox(utf8("Auf Druckraum zerteilen"));
  split_->setToolTip(utf8("Teile, die größer sind als der Druckraum, werden mit geraden "
                          "Schnitten in gleich große Stücke geteilt. Zapfen und Passstifte "
                          "setzt der Slicer oder Formwerk."));
  connect(split_, &QCheckBox::toggled, this, [this]() { settingChanged(false); });
  col->addWidget(split_);
}

void PrintPanel::buildActions(QVBoxLayout* col)
{
  export_ = new QPushButton(utf8("Teile exportieren …"));
  export_->setProperty("variant", "primary");
  export_->setCursor(Qt::PointingHandCursor);
  connect(export_, &QPushButton::clicked, this, [this]() { emit exportRequested(false); });
  col->addWidget(export_);

  handover_ = new QPushButton(utf8("An Formwerk übergeben"));
  handover_->setCursor(Qt::PointingHandCursor);
  handover_->setToolTip(utf8("Schreibt die Teile mit einer Übergabedatei in einen eigenen "
                             "Ordner, den Formwerk einliest."));
  connect(handover_, &QPushButton::clicked, this, [this]() { emit exportRequested(true); });
  col->addWidget(handover_);

  notice_ = new PrintPanelText(typo::Body);
  notice_->setVisible(false);
  col->addWidget(notice_);
}

// =================================================================================================
// the pieces
// =================================================================================================

void PrintPanel::setPieces(const QVector<PrintPiece>& worn)
{
  // One row per slot, and only slots the exporter's list can name. A row is found by its
  // slot and sent as its slot (parts.slots): a second piece in one would be a box that ticks
  // its neighbour. The character panel sends neither; another caller might.
  QVector<PrintPiece> pieces;
  pieces.reserve(worn.size());
  for (const PrintPiece& p : worn) {
    bool listed = p.slot < 0 || p.slot >= kSlotLimit;
    for (const PrintPiece& q : pieces)
      listed = listed || q.slot == p.slot;
    if (!listed)
      pieces.push_back(p);
  }

  bool same = pieces.size() == rows_.size();
  for (int i = 0; same && i < pieces.size(); ++i) {
    const PrintPiece& a = pieces[i];
    const PrintPiece& b = rows_[i].piece;
    same = a.slot == b.slot && a.itemId == b.itemId && a.kind == b.kind && a.name == b.name;
  }
  if (same)
    return;

  QVector<Row> next;
  next.reserve(pieces.size());
  for (const PrintPiece& p : pieces) {
    Row r;
    r.piece = p;
    r.checked = p.kind == OwnModel;
    // A tick the user took off stays off while the piece itself stays.
    for (const Row& old : rows_)
      if (old.piece.slot == p.slot && old.piece.itemId == p.itemId && old.piece.kind == p.kind)
        r.checked = old.checked;
    next.push_back(r);
  }

  for (Row& old : rows_)
    if (old.widget) {
      rowsLayout_->removeWidget(old.widget);
      old.widget->hide();
      old.widget->deleteLater();
    }
  rows_ = next;

  // Sizes belong to the pieces they were measured on.
  clearSizes();
  attempted_ = false;
  pending_ = false;

  rebuildRows();
  refresh();
  requestPreview();
}

void PrintPanel::rebuildRows()
{
  for (int i = 0; i < rows_.size(); ++i) {
    Row& r = rows_[i];
    const bool part = r.piece.kind == OwnModel;
    const int slot = r.piece.slot;
    const QString name = r.piece.name.trimmed().isEmpty() ? slotLabel(slot) : r.piece.name;

    auto* row = new PieceRow;
    row->setAttribute(Qt::WA_StyledBackground, true);
    row->setProperty("role", "panel");
    row->setMinimumHeight(met::hRow2());
    auto* rr = new QHBoxLayout(row);
    rr->setContentsMargins(0, met::sp(met::Tight), 0, met::sp(met::Tight));
    rr->setSpacing(met::sp(met::Gap));

    r.box = new QCheckBox;
    r.box->setChecked(part && r.checked);
    r.box->setEnabled(part);
    r.box->setAccessibleName(utf8("%1 (%2)").arg(name, slotLabel(slot)));
    r.box->setToolTip(part ? utf8("Dieses Teil exportieren")
                           : utf8("Kein eigenes Teil, das sich einzeln drucken ließe"));
    rr->addWidget(r.box);
    connect(r.box, &QCheckBox::toggled, this, [this, slot](bool on) {
      const int at = rowOf(slot);
      if (at < 0 || rows_[at].checked == on)
        return;
      rows_[at].checked = on;
      refresh();
    });
    if (part) {
      QCheckBox* box = r.box;
      row->clicked = [box]() { box->toggle(); };
      row->setCursor(Qt::PointingHandCursor);
    }

    auto* text = new QVBoxLayout;
    text->setContentsMargins(0, 0, 0, 0);
    text->setSpacing(0);

    auto* top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 0, 0);
    top->setSpacing(met::sp(met::Gap));
    auto* nameLabel = new ElidedLabel(name);
    nameLabel->setFont(typo::font(typo::Strong));
    if (r.piece.itemId > 0)
      nameLabel->setTooltipSuffix(utf8("Item %1").arg(r.piece.itemId));
    top->addWidget(nameLabel, 1);
    const QColor tagColour = part ? QColor(tok::ok)
                             : r.piece.kind == BodySurface ? QColor(tok::fgSoft)
                                                           : QColor(tok::warn);
    top->addWidget(new Pill(badgeText(r.piece.kind), tagColour));
    text->addLayout(top);

    auto* bottom = new QHBoxLayout;
    bottom->setContentsMargins(0, 0, 0, 0);
    bottom->setSpacing(met::sp(met::Snug));
    r.detailLabel = new ElidedLabel;
    r.detailLabel->setFont(typo::font(typo::Small));
    r.detailLabel->setProperty("role", "hint");
    bottom->addWidget(r.detailLabel, 1);
    r.verdictLabel = new QLabel;
    r.verdictLabel->setFont(typo::font(typo::Small));
    r.verdictLabel->setProperty("role", "hint");
    bottom->addWidget(r.verdictLabel);
    text->addLayout(bottom);

    rr->addLayout(text, 1);
    r.widget = row;
    rowsLayout_->addWidget(row);
  }

  // New widgets join the end of the focus chain, which would put the list after the export
  // buttons for anyone using Tab. It belongs where it is drawn: between scale and bed.
  QWidget* before = height_;
  for (const Row& r : rows_)
    if (r.box) {
      setTabOrder(before, r.box);
      before = r.box;
    }
  setTabOrder(before, bed_);
}

int PrintPanel::rowOf(int slot) const
{
  for (int i = 0; i < rows_.size(); ++i)
    if (rows_[i].piece.slot == slot)
      return i;
  return -1;
}

bool PrintPanel::isPieceCheckable(int slot) const
{
  const int at = rowOf(slot);
  return at >= 0 && rows_[at].piece.kind == OwnModel;
}

bool PrintPanel::isPieceChecked(int slot) const
{
  const int at = rowOf(slot);
  return at >= 0 && rows_[at].piece.kind == OwnModel && rows_[at].checked;
}

void PrintPanel::setPieceChecked(int slot, bool on)
{
  const int at = rowOf(slot);
  if (at < 0 || rows_[at].piece.kind != OwnModel)
    return;
  if (rows_[at].box)
    rows_[at].box->setChecked(on);   // the toggled handler does the rest
}

PrintPanel::Verdict PrintPanel::verdict(int slot) const
{
  const int at = rowOf(slot);
  return at < 0 ? NotPrintable : rows_[at].verdict;
}

QString PrintPanel::pieceText(int slot) const
{
  const int at = rowOf(slot);
  if (at < 0)
    return QString();
  const Row& r = rows_[at];
  return r.verdictText.isEmpty() ? r.detail : r.detail + utf8(" · ") + r.verdictText;
}

QString PrintPanel::figureText() const
{
  return figureVerdictText_.isEmpty() ? figureDetail_
                                      : figureDetail_ + utf8(" · ") + figureVerdictText_;
}

QString PrintPanel::adviceText() const
{
  return advice_->text();
}

QString PrintPanel::hintsText() const
{
  return hintsLabel_->text();
}

// =================================================================================================
// the report
// =================================================================================================

void PrintPanel::setReport(const QJsonObject& report)
{
  // Asked for (pending_) or due (stale_): the sizes on the page are out of date and the
  // report takes their place. Otherwise they still hold, and this is a report nobody asked
  // the page for -- that of a real export.
  const bool unasked = !pending_ && !stale_;
  // An answer has come, whatever is in it; the rows stop saying "wird ermittelt".
  pending_ = false;
  attempted_ = true;
  measureError_.clear();

  QVector<Part> parts;
  hints_.clear();

  const QJsonArray teile = report.value(QLatin1String("teile")).toArray();
  for (const QJsonValue& v : teile) {
    if (!v.isObject())
      continue;
    const QJsonObject o = v.toObject();
    Part p;
    if (!sizeFromJson(o.value(QLatin1String("huelleMm")), &p.sizeMm))
      continue;
    p.slot = slotFromJson(o.value(QLatin1String("slot")));
    p.itemId = o.value(QLatin1String("itemId")).toInt(0);
    // A part that names the part it was cut from is already a piece of a plan.
    p.isCut = cutFromJson(o.value(QLatin1String("schnittVon")));
    parts.push_back(p);
  }
  const QJsonArray hinweise = report.value(QLatin1String("hinweise")).toArray();
  for (const QJsonValue& v : hinweise)
    if (v.isString() && !v.toString().trimmed().isEmpty())
      hints_ << v.toString().trimmed();

  // A report without one readable part is "no measurement" however it came.
  applyReport(parts, unasked && !parts.isEmpty());
  refresh();
}

void PrintPanel::clearSizes()
{
  for (Row& r : rows_)
    r.measure = Measure();
  figure_ = Measure();
  hints_.clear();
  measureError_.clear();
}

void PrintPanel::applyReport(const QVector<Part>& parts, bool adds)
{
  QVector<Measure> fresh(rows_.size());
  Measure figure;

  for (const Part& p : parts) {
    // In one piece the report's parts ARE the figure, whichever slot they name.
    (p.isCut ? figure.cut : figure.whole).push_back(p.sizeMm);

    // The item id decides when both sides have one: a report that is one click behind the
    // character must not put its helmet's size on the new helmet. Two rows with the same
    // item (one sword in each hand) are told apart by the slot; a piece without an id (an
    // NPC's outfit) goes by the slot alone.
    int exact = -1, byItem = -1, bySlot = -1;
    for (int i = 0; i < rows_.size(); ++i) {
      const PrintPiece& piece = rows_[i].piece;
      if (piece.kind != OwnModel)
        continue;
      const bool item = p.itemId > 0 && piece.itemId == p.itemId;
      const bool slot = p.slot >= 0 && piece.slot == p.slot;
      if (item && slot)
        exact = i;
      if (item && byItem < 0)
        byItem = i;
      if (slot && (p.itemId <= 0 || piece.itemId <= 0))
        bySlot = i;
    }
    const int at = exact >= 0 ? exact : byItem >= 0 ? byItem : bySlot;
    if (at >= 0)
      (p.isCut ? fresh[at].cut : fresh[at].whole).push_back(p.sizeMm);
  }

  // The report of a real export lists what was written: the ticked parts only, and a part
  // that was cut as its pieces. The verdict of a row is about the part whole -- "in 2 Teilen"
  // must not turn into "passt" because the two halves fit, and stay so when cutting is
  // switched off again. So a report that adds leaves alone what it does not mention and what
  // it knows only in pieces.
  auto take = [adds](Measure& held, const Measure& got) {
    const bool mentioned = !got.whole.isEmpty() || !got.cut.isEmpty();
    const bool saysMore = got.cut.isEmpty() || held.whole.isEmpty();
    if (!adds || (mentioned && saysMore))
      held = got;
  };
  for (int i = 0; i < rows_.size(); ++i)
    take(rows_[i].measure, fresh[i]);
  take(figure_, figure);
}

bool PrintPanel::knowsOnlyCutPieces() const
{
  auto piecesOnly = [](const Measure& m) { return m.whole.isEmpty() && !m.cut.isEmpty(); };
  if (mode_ == Figure)
    return piecesOnly(figure_);
  for (const Row& r : rows_)
    if (r.piece.kind == OwnModel && piecesOnly(r.measure))
      return true;
  return false;
}

QString PrintPanel::sizeText(const Measure& m, Verdict* verdict, QString* verdictText) const
{
  const QVector3D bed = bedMm();
  *verdictText = QString();
  if (!m.whole.isEmpty()) {
    QString text = boxText(largest(m.whole));
    // A pair of shoulders is two parts under one name; the size is that of the larger.
    if (m.whole.size() > 1)
      text = utf8("%1 × %2").arg(m.whole.size()).arg(text);
    int total = 0;
    bool allFit = true, plan = true;
    for (const QVector3D& s : m.whole) {
      const int n = splitParts(s, bed, kMarginMm);
      allFit = allFit && n == 1;
      plan = plan && n > 0;
      total += n;
    }
    if (allFit) {
      *verdict = Fits;
      *verdictText = utf8("passt");
    } else if (split() && plan) {
      *verdict = WillSplit;
      *verdictText = utf8("in %1 Teilen").arg(total);
    } else {
      *verdict = TooLarge;
      *verdictText = utf8("zu groß");
    }
    return text;
  }
  if (!m.cut.isEmpty()) {
    // Only the pieces of a cut are known (the report of a real export, and no measurement
    // before it): say how many, and judge the largest.
    bool allFit = true;
    for (const QVector3D& s : m.cut)
      allFit = allFit && fitsBed(s, bed, kMarginMm);
    *verdict = allFit ? Fits : TooLarge;
    *verdictText = allFit ? utf8("passt") : utf8("zu groß");
    if (m.cut.size() == 1)
      return utf8("1 Teil, %1").arg(boxText(m.cut.first()));
    return utf8("%1 Teile, größtes %2").arg(m.cut.size()).arg(boxText(largest(m.cut)));
  }
  *verdict = Unmeasured;
  return pending_ ? utf8("Größe wird ermittelt …")
                  : attempted_ ? utf8("Größe nicht ermittelt") : utf8("Größe noch unbekannt");
}

// =================================================================================================
// what the page shows
// =================================================================================================

void PrintPanel::refresh()
{
  auto put = [](QLabel* label, const QString& text, Verdict v) {
    label->setText(text);
    label->setVisible(!text.isEmpty());
    setState(label, v == Fits ? "ok" : v == TooLarge ? "warn" : "");
  };

  int parts = 0, ticked = 0, tooLarge = 0, willSplit = 0;
  for (Row& r : rows_) {
    const QString slot = slotLabel(r.piece.slot);
    // A piece without a name already shows the slot as its name.
    const QString lead = r.piece.name.trimmed().isEmpty() ? QString() : slot + utf8(" · ");
    if (r.piece.kind == OwnModel) {
      ++parts;
      r.detail = lead + sizeText(r.measure, &r.verdict, &r.verdictText);
      if (r.checked) {
        ++ticked;
        tooLarge += r.verdict == TooLarge ? 1 : 0;
        willSplit += r.verdict == WillSplit ? 1 : 0;
      }
    } else {
      r.verdict = NotPrintable;
      r.verdictText = QString();
      r.detail = lead + (r.piece.kind == BodySurface
                           ? utf8("kein eigenes Teil, liegt auf dem Körper")
                           : utf8("nur aufgemalt, nicht druckbar"));
    }
    if (r.detailLabel)
      r.detailLabel->setFullText(r.detail);
    if (r.verdictLabel)
      put(r.verdictLabel, r.verdictText, r.verdict);
  }

  emptyState_->setVisible(rows_.isEmpty());
  if (rows_.isEmpty())
    piecesCount_->setText(QString());
  else if (parts == 0)
    piecesCount_->setText(utf8("kein Druckteil"));
  else
    piecesCount_->setText(utf8("%1 von %2 gewählt").arg(ticked).arg(parts));

  figureDetail_ = sizeText(figure_, &figureVerdict_, &figureVerdictText_);
  if (figureVerdict_ != Unmeasured)
    figureDetail_ = utf8("Ergibt ") + figureDetail_;
  figureLabel_->setFullText(figureDetail_);
  put(figureVerdictLabel_, figureVerdictText_, figureVerdict_);

  QString advice;
  bool warn = false;
  if (!measureError_.isEmpty()) {
    // The reason the sizes above are missing comes first: nothing else can be judged.
    warn = true;
    advice = measureError_;
  } else if (mode_ == Figure) {
    // A figure has no row to carry the advice; it is one part, and says so.
    if (figureVerdict_ == TooLarge) {
      warn = true;
      advice = utf8("Die Figur ist größer als der Druckraum. „Auf Druckraum zerteilen“ "
                    "einschalten, die Höhe verringern oder die Figur in Formwerk zerlegen.");
    } else if (figureVerdict_ == WillSplit) {
      advice = utf8("Die Figur wird beim Export mit geraden Schnitten zerteilt; die Stücke "
                    "haben ebene Klebeflächen.");
    }
  } else if (tooLarge > 0) {
    warn = true;
    advice = tooLarge == 1
      ? utf8("Ein Teil ist größer als der Druckraum. „Auf Druckraum zerteilen“ einschalten "
             "oder das Teil in Formwerk zerlegen.")
      : utf8("%1 Teile sind größer als der Druckraum. „Auf Druckraum zerteilen“ einschalten "
             "oder die Teile in Formwerk zerlegen.").arg(tooLarge);
  } else if (willSplit > 0) {
    advice = utf8("Zu große Teile werden beim Export mit geraden Schnitten zerteilt; die "
                  "Stücke haben ebene Klebeflächen.");
  } else if (!rows_.isEmpty() && parts == 0) {
    advice = utf8("Nichts von dem, was die Figur trägt, hat eine eigene Form. Helme, "
                  "Schultern und Waffen sind fast immer Druckteile.");
  }
  advice_->setText(advice);
  advice_->setVisible(!advice.isEmpty());
  setState(advice_, warn ? "warn" : "");

  // The exporter's own remarks, a handful at most: the page is a summary, the file beside
  // the export has them all.
  QStringList lines;
  const int shown = qMin(hints_.size(), kHintsShown);
  // A bullet and a no-break space, so that a remark that starts with a long file name does
  // not leave its bullet alone on a line.
  const QString bullet = QString(QChar(0x2022)) + QChar(0x00A0);
  for (int i = 0; i < shown; ++i)
    lines << bullet + shortened(hints_[i], kHintChars);
  if (hints_.size() > shown)
    lines << utf8("… und %1 weitere im Bericht neben dem Export.").arg(hints_.size() - shown);
  hintsLabel_->setText(lines.join(QLatin1Char('\n')));
  hintsLabel_->setVisible(!lines.isEmpty());

  const bool live = canExport();
  export_->setEnabled(live);
  handover_->setEnabled(live);
  export_->setToolTip(live ? QString() : utf8("Kein Druckteil gewählt."));
}

void PrintPanel::applyMode()
{
  const bool wearable = mode_ == Wearable;
  modeBar_->setCurrent(wearable ? 0 : 1);
  bodyRow_->setVisible(wearable);
  fineRow_->setVisible(wearable);
  heightRow_->setVisible(!wearable);
  figureRow_->setVisible(!wearable);
  piecesSection_->setVisible(wearable);
  figureNote_->setVisible(!wearable);
  // A figure needs no advice on the scale: the number IS the height (figureNote_ says the rest).
  scaleHint_->setText(utf8("Für Maße am besten Mensch wählen – andere Völker haben andere "
                           "Proportionen, und die Teile wachsen mit."));
  scaleHint_->setVisible(wearable);
  export_->setText(wearable ? utf8("Teile exportieren …") : utf8("Figur exportieren …"));
}

bool PrintPanel::canExport() const
{
  if (mode_ == Figure)
    return true;
  for (const Row& r : rows_)
    if (r.piece.kind == OwnModel && r.checked)
      return true;
  return false;
}

void PrintPanel::setNotice(const QString& text, bool error)
{
  // A notice while a measurement is awaited is its answer (a failed dry run), not the result
  // of a button. It must not move the page: the user is typing at the top, and every change
  // there asks again.
  const bool answersPreview = pending_;
  if (answersPreview && error && !text.isEmpty()) {
    // Shown next to the rows it explains, not far below them: the user is looking at the
    // pieces and the settings, and a refused scale (a body height the exporter will not take)
    // would otherwise read as "Größe nicht ermittelt" with no reason in sight.
    pending_ = false;
    clearSizes();
    measureError_ = text;
    refresh();
    return;
  }
  const bool news = text != notice_->text() || (error && !text.isEmpty()) != noticeError_;
  noticeError_ = error && !text.isEmpty();
  notice_->setText(text);
  notice_->setColour(QColor(error ? tok::danger : tok::ok));
  notice_->setVisible(!text.isEmpty());

  // An error instead of a report ends the wait for one, or the rows would say "wird
  // ermittelt" for good. The sizes of the run before go with it: they were measured under
  // other settings, and nothing on the row would say so.
  if (noticeError_ && pending_) {
    pending_ = false;
    clearSizes();
    refresh();
  }
  if (text.isEmpty() || answersPreview || !news)
    return;
  // The buttons sit at the end of a scrolling page; a message that appears just below the
  // fold has not been given. Once at once and once more a moment later: a long notice wraps
  // onto more lines, and the page grows by them only after the layouts of every level above
  // have caught up -- the first pass alone left its last lines under the edge.
  const auto reveal = [this]() {
    for (QWidget* p = parentWidget(); p; p = p->parentWidget())
      if (auto* area = qobject_cast<QScrollArea*>(p)) {
        area->ensureWidgetVisible(notice_, 0, met::sp(met::Edge));
        break;
      }
  };
  QTimer::singleShot(0, this, reveal);
  QTimer::singleShot(150, this, reveal);
}

QString PrintPanel::noticeText() const
{
  return notice_->text();
}

// =================================================================================================
// settings
// =================================================================================================

void PrintPanel::setMode(Mode mode)
{
  if (mode != Wearable && mode != Figure)
    return;
  if (mode == mode_) {
    modeBar_->setCurrent(mode == Wearable ? 0 : 1);
    return;
  }
  mode_ = mode;
  // What was measured belongs to the other mode's scale.
  clearSizes();
  attempted_ = false;
  pending_ = false;
  applyMode();
  settingChanged(true);
}

int PrintPanel::bodyHeightCm() const { return body_->value(); }
void PrintPanel::setBodyHeightCm(int cm) { body_->setValue(cm); }
int PrintPanel::figureHeightMm() const { return height_->value(); }
void PrintPanel::setFigureHeightMm(int mm) { height_->setValue(mm); }
int PrintPanel::finePercent() const { return fine_->value(); }
void PrintPanel::setFinePercent(int percent) { fine_->setValue(percent); }

QVector3D PrintPanel::bedMm() const
{
  const int index = bed_->currentIndex();
  if (index >= 0 && index < kBedCount)
    return QVector3D((float)kBeds[index].x, (float)kBeds[index].y, (float)kBeds[index].z);
  return QVector3D((float)bedX_->value(), (float)bedY_->value(), (float)bedZ_->value());
}

void PrintPanel::setBedMm(QVector3D bedMm)
{
  // Checked before anything is rounded: qRound of NaN, infinity or a number past int is
  // undefined, and the range check below only happened to catch what x86 makes of it.
  for (int k = 0; k < 3; ++k)
    if (!std::isfinite(bedMm[k]) || bedMm[k] < 0.0f || bedMm[k] > 1.0e6f)
      return;
  QVector3D checked;
  if (!parseBed(bedString(bedMm), &checked))
    return;
  const int x = qRound(checked.x()), y = qRound(checked.y()), z = qRound(checked.z());
  for (int i = 0; i < kBedCount; ++i)
    if (kBeds[i].x == x && kBeds[i].y == y && kBeds[i].z == z) {
      bed_->setCurrentIndex(i);
      return;
    }
  // Not one of the list. Switching to "Eigene Maße" fills the three fields from lastBed_.
  lastBed_ = QVector3D((float)x, (float)y, (float)z);
  if (bed_->currentIndex() != kBedCount) {
    bed_->setCurrentIndex(kBedCount);
    return;
  }
  const bool was = quiet_;
  quiet_ = true;
  bedX_->setValue(x);
  bedY_->setValue(y);
  bedZ_->setValue(z);
  quiet_ = was;
  settingChanged(false);
}

bool PrintPanel::wallEnabled() const { return wallOn_->isChecked(); }
double PrintPanel::wallMm() const { return wall_->value(); }

void PrintPanel::setWall(bool on, double mm)
{
  if (std::isfinite(mm))
    wall_->setValue(mm);
  wallOn_->setChecked(on);
}

bool PrintPanel::refine() const { return refine_->isChecked(); }
void PrintPanel::setRefine(bool on) { refine_->setChecked(on); }
bool PrintPanel::split() const { return split_->isChecked(); }
void PrintPanel::setSplit(bool on) { split_->setChecked(on); }

void PrintPanel::settingChanged(bool affectsSize)
{
  if (quiet_)
    return;
  refresh();
  emit settingsChanged();
  // Pieces of a cut were cut for the build volume as it was. Against another one, or with
  // cutting switched off, they say nothing about the next export; only the part whole does.
  if (affectsSize || knowsOnlyCutPieces())
    requestPreview();
}

void PrintPanel::load(QSettings& settings)
{
  // One announcement and one measurement for the whole lot, not one per field.
  quiet_ = true;
  settings.beginGroup(QStringLiteral("print"));
  const QString mode = settings.value(QStringLiteral("mode")).toString();
  const Mode wanted = mode == QLatin1String("figur") ? Figure : Wearable;
  // A hand-edited file: what is not a number is the default, and the spin boxes clamp what
  // is one to their own range.
  auto whole = [&settings](const char* key, int fallback) {
    bool ok = false;
    const int v = settings.value(QLatin1String(key), fallback).toInt(&ok);
    return ok ? v : fallback;
  };
  body_->setValue(whole("bodyCm", kBodyDefaultCm));
  height_->setValue(whole("figureMm", kFigureDefaultMm));
  fine_->setValue(whole("finePct", 100));
  QVector3D bed;
  if (parseBed(settings.value(QStringLiteral("bed")).toString(), &bed))
    setBedMm(bed);
  // toDouble() alone answers 0 for a word, which the field would clamp to its thinnest wall.
  bool wallOk = false;
  const double wall = settings.value(QStringLiteral("wallMm"), kWallDefaultMm).toDouble(&wallOk);
  setWall(settings.value(QStringLiteral("wallOn"), true).toBool(),
          wallOk && std::isfinite(wall) ? wall : kWallDefaultMm);
  refine_->setChecked(settings.value(QStringLiteral("refine"), false).toBool());
  split_->setChecked(settings.value(QStringLiteral("split"), false).toBool());
  settings.endGroup();
  wall_->setEnabled(wallOn_->isChecked());
  customRow_->setVisible(bed_->currentIndex() >= kBedCount);
  quiet_ = false;

  if (wanted != mode_) {
    setMode(wanted);   // refreshes, announces and asks for a measurement itself
    return;
  }
  refresh();
  emit settingsChanged();
  requestPreview();
}

void PrintPanel::save(QSettings& settings) const
{
  settings.beginGroup(QStringLiteral("print"));
  settings.setValue(QStringLiteral("mode"),
                    mode_ == Figure ? QStringLiteral("figur") : QStringLiteral("tragbar"));
  settings.setValue(QStringLiteral("bodyCm"), body_->value());
  settings.setValue(QStringLiteral("figureMm"), height_->value());
  settings.setValue(QStringLiteral("finePct"), fine_->value());
  settings.setValue(QStringLiteral("bed"), bedString(bedMm()));
  settings.setValue(QStringLiteral("wallOn"), wallOn_->isChecked());
  settings.setValue(QStringLiteral("wallMm"), wall_->value());
  settings.setValue(QStringLiteral("refine"), refine_->isChecked());
  settings.setValue(QStringLiteral("split"), split_->isChecked());
  settings.endGroup();
}

// =================================================================================================
// parameters
// =================================================================================================

QString PrintPanel::slotList(bool all) const
{
  QVector<int> slots_;
  for (const Row& r : rows_)
    if (r.piece.kind == OwnModel && (all || r.checked) && !slots_.contains(r.piece.slot))
      slots_.push_back(r.piece.slot);
  std::sort(slots_.begin(), slots_.end());
  QStringList out;
  for (int s : slots_)
    out << QString::number(s);
  return out.join(QLatin1Char(','));
}

QMap<QString, QString> PrintPanel::parameters() const
{
  const bool wearable = mode_ == Wearable;
  QMap<QString, QString> p;
  p[QStringLiteral("fit.mode")] = wearable ? QStringLiteral("koerper") : QStringLiteral("hoehe");
  p[QStringLiteral("print.height_mm")] = number(height_->value());
  p[QStringLiteral("fit.body_mm")] = number(body_->value() * 10.0);
  // The fine adjustment is for the fit on a body. A figure asked for at 200 mm is 200 mm.
  p[QStringLiteral("fit.fine_pct")] = number(wearable ? fine_->value() : 100);
  p[QStringLiteral("fit.mm_per_unit")] = number(kUnitMm);
  p[QStringLiteral("parts.mode")] = wearable ? QStringLiteral("teile") : QStringLiteral("eins");
  // The ticked parts by CharSlots number. A figure is everything; so the list is empty.
  p[QStringLiteral("parts.slots")] = wearable ? slotList(false) : QString();
  p[QStringLiteral("prep.wall_mm")] = number(wallOn_->isChecked() ? wall_->value() : 0.0);
  p[QStringLiteral("prep.refine")] = flag(refine_->isChecked());
  p[QStringLiteral("prep.split")] = flag(split_->isChecked());
  p[QStringLiteral("prep.bed_mm")] = bedString(bedMm());
  p[QStringLiteral("prep.margin_mm")] = number(kMarginMm);
  p[QStringLiteral("out.dry_run")] = flag(false);
  return p;
}

QMap<QString, QString> PrintPanel::previewParameters() const
{
  QMap<QString, QString> p = parameters();
  p[QStringLiteral("out.dry_run")] = flag(true);
  p[QStringLiteral("prep.split")] = flag(false);
  p[QStringLiteral("prep.refine")] = flag(false);
  if (mode_ == Wearable)
    p[QStringLiteral("parts.slots")] = slotList(true);
  return p;
}

// =================================================================================================
// measuring
// =================================================================================================

bool PrintPanel::wantsPreview() const
{
  if (mode_ == Figure)
    return true;
  for (const Row& r : rows_)
    if (r.piece.kind == OwnModel)
      return true;
  return false;
}

void PrintPanel::requestPreview()
{
  if (quiet_)
    return;
  stale_ = true;
  // A hidden page measures nothing: every change of the outfit would run the exporter for a
  // list nobody is looking at. showEvent catches up.
  if (isVisible())
    previewTimer_->start();
}

void PrintPanel::firePreview()
{
  if (!stale_)
    return;
  // The page was left while the timer ran: nobody is looking at the list any more. stale_
  // stays set, and showEvent starts the timer again.
  if (!isVisible())
    return;
  stale_ = false;
  if (!wantsPreview())
    return;
  // Before the signal, not after: a receiver that answers at once calls setReport() from
  // inside the emit, and its answer must not be overwritten with "wird ermittelt".
  pending_ = true;
  attempted_ = true;
  measureError_.clear();
  refresh();
  emit previewRequested();
}

void PrintPanel::showEvent(QShowEvent* e)
{
  QWidget::showEvent(e);
  if (stale_)
    previewTimer_->start();
}

bool PrintPanel::eventFilter(QObject* obj, QEvent* e)
{
  if (e->type() == QEvent::Wheel) {
    auto* w = qobject_cast<QWidget*>(obj);
    if (w && !w->hasFocus()) {
      // Not for this box: left unaccepted, the wheel goes on to the scrolling page.
      e->ignore();
      return true;
    }
  }
  return QWidget::eventFilter(obj, e);
}
