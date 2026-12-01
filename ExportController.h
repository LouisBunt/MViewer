#ifndef EXPORTCONTROLLER_H
#define EXPORTCONTROLLER_H

#include <vector>

#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QString>

class ExporterPlugin;
class WoWModel;
class QWidget;

// Drives the exporter plugins.
//
// The plugin API in Source/core is already Qt (QPluginLoader, Q_DECLARE_INTERFACE)
// and knows nothing about the toolkit above it, so this is mostly a matter of
// loading the directory and calling exportModel().
//
// Only in-process export is handled here. The wx front-end runs FBX in a child
// process because the FBX SDK is not thread-safe and mutates process globals -- see
// ExportJobManager. That machinery is not ported yet; FBX therefore runs in-process
// too, which is fine for a single export but loses the crash isolation.
class ExportController : public QObject
{
  Q_OBJECT

public:
  explicit ExportController(QObject* parent = nullptr);

  // Loads ./plugins. Returns how many exporters were found.
  int loadPlugins();

  struct Format { QString label; QString filter; ExporterPlugin* plugin; };
  const std::vector<Format>& formats() const { return formats_; }

  // What goes into the file. The exporter enforces its own dependencies on top of this
  // (skinning implies mesh + skeleton, animation implies skeleton), so an inconsistent
  // combination is corrected rather than silently dropped -- see FBXExporter::exportModel.
  //
  // `clips` are model animation indices; empty means no animation is written even when
  // `animation` is set, which is exactly how the FBX exporter reads it.
  struct Options {
    bool mesh = true;
    bool skeleton = true;
    bool skinning = true;
    bool animation = false;
    std::vector<int> clips;

    // STL only: the printed height in millimetres -- the one number the Export tab's
    // 3D-print section asks for. Handed to every plugin as the parameter "print.height_mm";
    // the others do not know the key and ignore it.
    double printHeightMm = 200.0;
  };

  void setOptions(const Options& o) { options_ = o; }
  const Options& options() const { return options_; }

  // What the last successful export has to say about itself (ExporterPlugin::lastReport):
  // the STL exporter reports the measured size, the footprint and the parts without
  // thickness. Empty after a failure, a cancelled dialog, or an exporter with nothing to say.
  const QString& lastReport() const { return lastReport_; }

  // Asks for a path and exports. Returns an empty string on success, otherwise the
  // reason.
  QString exportModel(WoWModel* model, int formatIndex, QWidget* parent);

  // Same thing without the file dialog, so an export can be proven from a headless
  // run instead of only being assumed to work.
  QString exportTo(WoWModel* model, int formatIndex, const QString& path);

  // --- 2.0: the print export (the "Druck" tab, --handover) ---------------------------------
  //
  // Runs the STL exporter with the print keys of PrintRecipe.h (PrintPanel::parameters()).
  // Every one of the thirteen keys is handed over every time, a missing one as "" (its
  // default), because the plugin keeps whatever it was given last. `target` ends in .3mf (one
  // file with an object per part) or .stl (one file, or <base>_<nn>_<slot>.stl per part when
  // parts.mode is "teile"). An empty target is a measurement: the export runs as a dry run in
  // a temporary folder and writes no geometry. On success *report (may be null) holds the
  // exporter's parts report, <base>.teile.json, and the empty string comes back; otherwise
  // the reason. The item view should be off first: hidden parts are not exported.
  QString exportPrint(WoWModel* model, const QString& target,
                      const QMap<QString, QString>& parameters, QJsonObject* report);

  // Asks where a print export goes: 3MF or STL, in the folder the last one went to (the
  // documents folder the first time). Empty when cancelled.
  QString askPrintTarget(QWidget* parent, const QString& suggestedName);

  // Index into formats() of the STL exporter, which also writes 3MF; -1 when it is missing.
  int printFormatIndex() const;

private:
  std::vector<Format> formats_;
  Options options_;
  QString lastReport_;
};

#endif
