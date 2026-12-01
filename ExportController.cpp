#include "ExportController.h"

#include <algorithm>
#include <string>

#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QSaveFile>
#ifdef Q_OS_LINUX
#include <QSettings>
#include <QStandardPaths>

#include "LinuxPlatform.h"
#endif

#include "ExporterPlugin.h"
#include "PluginManager.h"
#include "WoWModel.h"

namespace {
// Where the Blender add-on's "Letzten MViewer-Export importieren" button looks. The path
// is the whole contract -- no IPC, both sides just hardcode it (add-on counterpart:
// blender_addon/io_import_wmv_fbx/__init__.py, _last_export_path()). wow.export has
// shipped this exact mechanism for years. The folder keeps the program's old name on purpose:
// an add-on installed into Blender before the rename looks there and nowhere else.
QString lastExportFilePath()
{
#ifdef Q_OS_LINUX
  // No folder of its own in the home directory there: with the program's other data, in
  // $XDG_DATA_HOME/MViewer, where the add-on looks first on Linux. Not the working directory --
  // MVIEWER_DATA_HOME can move that, and the add-on could not know where to.
  return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
         + "/MViewer/last_export.txt";
#else
  QString base = qEnvironmentVariable("LOCALAPPDATA");
  if (base.isEmpty())
    base = QDir::homePath();
  return base + "/WMVMidnight/last_export.txt";
#endif
}

// One "FBX:<absolute path>" line. QSaveFile so the add-on can never read a half-written
// file: the content appears atomically or not at all.
void recordLastExport(const QString& fbxPath)
{
  const QString file = lastExportFilePath();
  QDir().mkpath(QFileInfo(file).absolutePath());
  QSaveFile out(file);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
    return;                       // a missing handshake only costs the one-click import
  out.write(("FBX:" + QFileInfo(fbxPath).absoluteFilePath() + "\n").toUtf8());
  out.commit();
}
}

ExportController::ExportController(QObject* parent) : QObject(parent)
{
}

int ExportController::loadPlugins()
{
  formats_.clear();

#ifdef Q_OS_LINUX
  // The working directory is the per-user data folder there; the plugins stay with the program.
  PLUGINMANAGER.init((QCoreApplication::applicationDirPath() + "/plugins").toStdString());
#else
  PLUGINMANAGER.init("./plugins");
#endif

  for (auto it = PLUGINMANAGER.begin(); it != PLUGINMANAGER.end(); ++it) {
    auto* exporter = dynamic_cast<ExporterPlugin*>(*it);
    if (!exporter)
      continue;

    Format f;
    // menuLabel() is something like "OBJ..." -- strip the ellipsis for a button.
    f.label = QString::fromStdWString(exporter->menuLabel());
    while (f.label.endsWith('.'))
      f.label.chop(1);
    f.filter = QString::fromStdWString(exporter->fileSaveFilter());
    f.plugin = exporter;
    formats_.push_back(f);
  }

  // PLUGINMANAGER hands the plugins back in directory-walk order, which is not the same
  // from one run to the next; with three exporters that put STL ahead of FBX in the combo
  // box on some starts. Sort by label so the box, the menu, the status bar and --export
  // all see FBX · OBJ · STL every time.
  std::sort(formats_.begin(), formats_.end(), [](const Format& a, const Format& b) {
    return a.label.compare(b.label, Qt::CaseInsensitive) < 0;
  });

  return (int)formats_.size();
}

QString ExportController::exportModel(WoWModel* model, int formatIndex, QWidget* parent)
{
  if (!model)
    return QObject::tr("Kein Modell geladen.");
  if (formatIndex < 0 || formatIndex >= (int)formats_.size())
    return QObject::tr("Kein Exportformat gewählt.");

  Format& f = formats_[formatIndex];

  // A cancelled dialog must not leave the previous export's report standing.
  lastReport_.clear();

#ifdef Q_OS_LINUX
  // A bare file name makes the dialog open in the working directory, and on Linux that is the
  // program's own data folder. Start where the last export went, or in the home folder.
  QSettings dirs(QStringLiteral("userSettings/qt-frontend.ini"), QSettings::IniFormat);
  const QString suggested =
    QDir(linuxplatform::dialogFolder(dirs.value(QStringLiteral("dirs/export")).toString()))
      .filePath(QFileInfo(model->name()).baseName());
  // And with the extension seen to, which the Windows dialog does by itself.
  const QString path = linuxplatform::saveFileName(
    parent, QString::fromStdWString(f.plugin->fileSaveTitle()), suggested, f.filter);
#else
  const QString suggested = QFileInfo(model->name()).baseName();
  const QString path = QFileDialog::getSaveFileName(
    parent, QString::fromStdWString(f.plugin->fileSaveTitle()), suggested, f.filter);
#endif
  if (path.isEmpty())
    return QString();          // cancelled -- not an error
#ifdef Q_OS_LINUX
  dirs.setValue(QStringLiteral("dirs/export"), QFileInfo(path).absolutePath());
#endif

  return exportTo(model, formatIndex, path);
}

QString ExportController::exportTo(WoWModel* model, int formatIndex, const QString& path)
{
  if (!model)
    return QObject::tr("Kein Modell geladen.");
  if (formatIndex < 0 || formatIndex >= (int)formats_.size())
    return QObject::tr("Kein Exportformat gewählt.");
  if (path.isEmpty())
    return QObject::tr("Kein Zielpfad angegeben.");

  Format& f = formats_[formatIndex];

  // Was hardcoded to (mesh, no skeleton, skinning, no animation), which made the four
  // checkboxes in the Export tab decoration. Now it is whatever was actually chosen.
  //
  // Note that "no skeleton" never really held: the FBX exporter forces skeleton on when
  // skinning is requested, so the armature was being written regardless of the flag.
  f.plugin->setExportOptions(options_.mesh, options_.skeleton,
                             options_.skinning, options_.animation);
  f.plugin->setAnimationsToExport(options_.clips);

  // Exporter-specific settings travel as named parameters (ExporterPlugin::setParameter). A
  // plugin that does not know the key ignores it, so every plugin gets every key.
  f.plugin->setParameter(L"print.height_mm", std::to_wstring(options_.printHeightMm));

  lastReport_.clear();
  if (!f.plugin->exportModel(model, path.toStdWString())) {
    const QString why = QString::fromStdWString(f.plugin->lastError());
    return why.isEmpty() ? QObject::tr("Export fehlgeschlagen (kein Grund gemeldet).") : why;
  }
  lastReport_ = QString::fromStdWString(f.plugin->lastReport());

  // FBX only: the handshake exists for the Blender add-on, and that imports FBX. Done
  // here rather than in a caller because every export route -- dialog, character tab,
  // --export -- funnels through this function.
  if (f.label.contains("fbx", Qt::CaseInsensitive) ||
      f.filter.contains("fbx", Qt::CaseInsensitive))
    recordLastExport(path);

  return QString();
}
