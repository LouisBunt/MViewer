#ifndef PRINTPANEL_H
#define PRINTPANEL_H

// The print workbench: the "Druck" page of the inspector.
//
// Until 2.0 printing was one number in the export tab, the height of the figure. For a costume
// that number is the wrong question: every piece of a set has to come out at ONE scale, the one
// at which it fits its wearer, and before a twenty-hour print the wearer wants to know how big
// the helmet gets and whether it fits the printer at all. So this page asks for the body height
// once, lists what the character wears with a plain statement per piece -- a part of its own,
// a surface of the body, or only painted on -- and shows each part's size against the build
// volume.
//
// The panel knows nothing of the engine. It is fed plain values (setPieces, setReport), hands
// out the exporter's parameters as a string map (parameters) and asks for work through two
// signals; whoever owns the model does the exporting. That is what lets tests/printpaneltest
// drive it offscreen, without game data.

#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QVector3D>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSettings;
class QSpinBox;
class QTimer;
class QVBoxLayout;
class ElidedLabel;
class SegmentedBar;
class PrintPanelText;

// One worn piece, as CharacterPanel::wornPieces() reports it. slot is the engine's CharSlots
// value, itemId 0 for a piece without one; kind is 0 own model, 1 body surface, 2 texture only.
struct PrintPiece { int slot; int itemId; QString name; int kind; };

class PrintPanel : public QWidget
{
  Q_OBJECT

public:
  // Wearable: every piece at the scale that fits a wearer of the given body height.
  // Figure: the whole character in one piece, as tall as asked -- what the export tab did.
  enum Mode { Wearable = 0, Figure = 1 };

  enum Kind { OwnModel = 0, BodySurface = 1, TextureOnly = 2 };

  // What a row says about its piece against the build volume.
  enum Verdict {
    NotPrintable,   // no geometry of its own (kind 1 or 2), or no such piece
    Unmeasured,     // a part, but no size is known for it yet
    Fits,
    TooLarge,       // does not fit and will not be cut
    WillSplit       // does not fit; the export cuts it into parts that do
  };

  explicit PrintPanel(QWidget* parent = nullptr);

  // What the character wears. The ticks of pieces that stay (same slot, same item) are kept;
  // a new part starts ticked. The same list twice is a no-op, so this may be called on every
  // change of the character without starting a measurement each time. A slot has one row: a
  // second piece for a slot already listed is left out, and so is one whose slot is not a
  // slot at all.
  void setPieces(const QVector<PrintPiece>& pieces);

  // The exporter's parts report (<base>.teile.json, format "mviewer-teile"): sizes per part
  // and its hints. The answer to previewRequested() replaces every size on the page. A
  // report that comes unasked while those sizes still hold -- the one of a real export --
  // only adds to them: it lists the ticked parts alone, and a part that was cut as its
  // pieces, and neither is a reason to forget what a part measures whole. An empty object
  // means "no measurement"; it ends the wait for one and takes the sizes away.
  void setReport(const QJsonObject& report);

  // The outcome of an export or a hand-over, shown under the buttons. Empty text hides it.
  // An error while a measurement is awaited is that measurement's answer: it is shown under
  // the pieces (adviceText()), where the rows say "Größe nicht ermittelt", and the notice
  // under the buttons stays as it was.
  void setNotice(const QString& text, bool error);

  // The page's settings, in the group "print" of the given store.
  void load(QSettings& settings);
  void save(QSettings& settings) const;

  // The exporter's parameters for what the page shows now: exactly the keys of
  // parameterKeys(), every one of them every time, because the plug-in keeps the values it
  // was given last. out.dry_run is 0.
  QMap<QString, QString> parameters() const;

  // The same for a measurement: a dry run over every part the character wears, ticked or
  // not, uncut and unsmoothed. Cutting is judged here (fitsBed, splitParts) and smoothing
  // does not change a size worth showing, so neither is paid for on every keystroke.
  QMap<QString, QString> previewParameters() const;

  // The thirteen keys of the exporter's table, sorted.
  static QStringList parameterKeys();

  // True when a box of sizeMm fits the build volume bedMm with marginMm of air on each
  // side, turned whichever way suits it. The rule the exporter cuts by (PrintCut::fitsBed).
  static bool fitsBed(QVector3D sizeMm, QVector3D bedMm, double marginMm);

  // The number of equal parts the exporter's cutting plan makes of a box that size: 1 when
  // it fits, 0 when there is no plan (no room on the bed, or more than 512 parts).
  static int splitParts(QVector3D sizeMm, QVector3D bedMm, double marginMm);

  // "Kopf", "Schulter" ... for a CharSlots value.
  static QString slotLabel(int slot);
  // "Druckteil", "Körperfläche", "nur Textur".
  static QString badgeText(int kind);

  // --- the state, for whoever restores it from a command line, and for the tests -----------
  Mode mode() const { return mode_; }
  void setMode(Mode mode);
  int bodyHeightCm() const;
  void setBodyHeightCm(int cm);
  int figureHeightMm() const;
  void setFigureHeightMm(int mm);
  int finePercent() const;
  void setFinePercent(int percent);
  QVector3D bedMm() const;
  void setBedMm(QVector3D bedMm);
  bool wallEnabled() const;
  double wallMm() const;
  void setWall(bool on, double mm);
  bool refine() const;
  void setRefine(bool on);
  bool split() const;
  void setSplit(bool on);

  int pieceCount() const { return rows_.size(); }
  bool isPieceCheckable(int slot) const;
  bool isPieceChecked(int slot) const;
  void setPieceChecked(int slot, bool on);
  Verdict verdict(int slot) const;
  // The second line of a piece's row as shown, verdict included:
  // "Kopf · ca. 31 × 24 × 22 cm · passt".
  QString pieceText(int slot) const;
  // The size line of the figure mode.
  QString figureText() const;
  Verdict figureVerdict() const { return figureVerdict_; }
  // What the page advises under the list (a part too large, a figure that will be cut), and
  // the exporter's remarks as shown: at most five, then a line that counts the rest.
  QString adviceText() const;
  QString hintsText() const;

  QString noticeText() const;
  bool noticeIsError() const { return noticeError_; }
  // Whether the two buttons are live: a figure always, parts only when one is ticked.
  bool canExport() const;
  // Whether a measurement has been asked for and neither a report nor an error came back.
  bool isMeasuring() const { return pending_; }

public slots:
  // Asks for a new measurement, a moment later and only while the page is visible (a hidden
  // page asks when it is shown). For changes the panel cannot see: another race, a new pose.
  void requestPreview();

signals:
  // The sizes are out of date: run the exporter with previewParameters() and answer with
  // setReport(). Never emitted from inside setReport().
  void previewRequested();
  // One of the two buttons: export with parameters(), then hand the folder to Formwerk
  // when handover is true.
  void exportRequested(bool handover);
  // A setting that save() stores has changed.
  void settingsChanged();

protected:
  void showEvent(QShowEvent* e) override;
  bool eventFilter(QObject* obj, QEvent* e) override;

private:
  struct Measure
  {
    QVector<QVector3D> whole;   // sizes in mm of the parts as they are
    QVector<QVector3D> cut;     // sizes of parts that are already the result of a cut
  };
  struct Row
  {
    PrintPiece piece;
    bool checked = false;
    Measure measure;
    Verdict verdict = NotPrintable;
    QString detail;         // "Kopf · ca. 31 × 24 × 22 cm"
    QString verdictText;    // "passt"
    QWidget* widget = nullptr;
    QCheckBox* box = nullptr;
    ElidedLabel* detailLabel = nullptr;
    QLabel* verdictLabel = nullptr;
  };

  void buildScale(QVBoxLayout* col);
  void buildPieces(QVBoxLayout* col);
  void buildBed(QVBoxLayout* col);
  void buildPrep(QVBoxLayout* col);
  void buildActions(QVBoxLayout* col);

  struct Part { int slot; int itemId; QVector3D sizeMm; bool isCut; };

  void rebuildRows();
  void applyReport(const QVector<Part>& parts, bool adds);
  void clearSizes();
  bool knowsOnlyCutPieces() const;
  void refresh();
  void applyMode();
  void settingChanged(bool affectsSize);
  bool wantsPreview() const;
  void firePreview();
  int rowOf(int slot) const;
  QString sizeText(const Measure& m, Verdict* verdict, QString* verdictText) const;
  QString slotList(bool all) const;

  Mode mode_ = Wearable;
  QVector<Row> rows_;

  // The sizes of the last report live in the rows (Row::measure) and in figure_, as sizes,
  // so that a change of the build volume re-judges them without a new run.
  QStringList hints_;
  Measure figure_;
  Verdict figureVerdict_ = Unmeasured;
  QString figureDetail_;
  QString figureVerdictText_;
  bool attempted_ = false;   // a report was asked for or given since the pieces changed
  bool pending_ = false;
  bool stale_ = false;
  bool quiet_ = false;       // while building or loading: no signals, no measurement
  bool noticeError_ = false;
  // Why the last measurement failed (the exporter's sentence), shown under the pieces it is
  // about instead of under the buttons, which are usually below the fold.
  QString measureError_;

  QTimer* previewTimer_ = nullptr;

  SegmentedBar* modeBar_ = nullptr;
  QSpinBox* body_ = nullptr;
  QSpinBox* fine_ = nullptr;
  QSpinBox* height_ = nullptr;
  QWidget* bodyRow_ = nullptr;
  QWidget* fineRow_ = nullptr;
  QWidget* heightRow_ = nullptr;
  QWidget* figureRow_ = nullptr;
  ElidedLabel* figureLabel_ = nullptr;
  QLabel* figureVerdictLabel_ = nullptr;
  QLabel* scaleHint_ = nullptr;

  QWidget* piecesSection_ = nullptr;
  QLabel* piecesCount_ = nullptr;
  QVBoxLayout* rowsLayout_ = nullptr;
  QWidget* emptyState_ = nullptr;
  QLabel* advice_ = nullptr;
  PrintPanelText* hintsLabel_ = nullptr;
  QLabel* figureNote_ = nullptr;

  QComboBox* bed_ = nullptr;
  QVector3D lastBed_;        // what "Eigene Maße" starts from: the volume shown before it
  QWidget* customRow_ = nullptr;
  QSpinBox* bedX_ = nullptr;
  QSpinBox* bedY_ = nullptr;
  QSpinBox* bedZ_ = nullptr;

  QCheckBox* wallOn_ = nullptr;
  QDoubleSpinBox* wall_ = nullptr;
  QCheckBox* refine_ = nullptr;
  QCheckBox* split_ = nullptr;

  QPushButton* export_ = nullptr;
  QPushButton* handover_ = nullptr;
  PrintPanelText* notice_ = nullptr;
};

#endif  // PRINTPANEL_H
