#include "ExportController.h"

#include <algorithm>
#include <string>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#ifdef Q_OS_LINUX
#include "LinuxPlatform.h"
#endif

#include "PrintPanel.h"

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
  //
  // The plugin keeps every value it was ever given, and since 2.0 the STL exporter knows
  // twelve more keys (exportPrint). An export from here must not inherit those of a print
  // export that ran before it: each is reset to "" -- its default -- so this stays the export
  // of 1.x, byte for byte.
  for (const QString& key : PrintPanel::parameterKeys())
    if (key != QLatin1String("print.height_mm"))
      f.plugin->setParameter(key.toStdWString(), std::wstring());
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

int ExportController::printFormatIndex() const
{
  for (size_t i = 0; i < formats_.size(); ++i)
    if (formats_[i].label.compare(QLatin1String("stl"), Qt::CaseInsensitive) == 0 ||
        formats_[i].filter.contains(QLatin1String("*.stl"), Qt::CaseInsensitive))
      return (int)i;
  return -1;
}

QString ExportController::askPrintTarget(QWidget* parent, const QString& suggestedName)
{
  // Remembered on both systems: these are the user's own files, and the program folder (where
  // a bare name would open the dialog on Windows) is the last place they belong.
  QSettings dirs(QStringLiteral("userSettings/qt-frontend.ini"), QSettings::IniFormat);
  QString folder = dirs.value(QStringLiteral("dirs/print")).toString();
#ifdef Q_OS_LINUX
  folder = linuxplatform::dialogFolder(folder);
#else
  if (folder.isEmpty() || !QDir(folder).exists())
    folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
#endif
  const QString suggested = QDir(folder).filePath(suggestedName);
  const QString title = QString::fromUtf8("Teile für den Druck exportieren");
  // 3MF first: one file that a slicer and Formwerk open as one project with every part named.
  const QString filter = QString::fromUtf8("3MF (*.3mf);;STL (*.stl)");
#ifdef Q_OS_LINUX
  const QString path = linuxplatform::saveFileName(parent, title, suggested + ".3mf", filter);
#else
  const QString path = QFileDialog::getSaveFileName(parent, title, suggested + ".3mf", filter);
#endif
  if (!path.isEmpty())
    dirs.setValue(QStringLiteral("dirs/print"), QFileInfo(path).absolutePath());
  return path;
}

QString ExportController::exportPrint(WoWModel* model, const QString& target,
                                      const QMap<QString, QString>& parameters,
                                      QJsonObject* report)
{
  if (report)
    *report = QJsonObject();
  lastReport_.clear();
  if (!model)
    return QObject::tr("Kein Modell geladen.");
  const int index = printFormatIndex();
  if (index < 0)
    return QString::fromUtf8("Der STL-Exporter fehlt. Liegt er im Ordner \"plugins\" neben "
                             "der Anwendung?");
  ExporterPlugin* plugin = formats_[index].plugin;

  // A measurement writes only <base>.teile.json, into a folder of its own that goes away
  // with this function.
  QTemporaryDir scratch;
  QString path = target;
  QMap<QString, QString> values = parameters;
  if (path.isEmpty()) {
    if (!scratch.isValid())
      return QString::fromUtf8("Für die Messung ließ sich kein temporärer Ordner anlegen.");
    path = scratch.filePath(QStringLiteral("vorschau.3mf"));
    values.insert(QStringLiteral("out.dry_run"), QStringLiteral("1"));
  }

  // Geometry only, as the old print button did: STL and 3MF carry no skeleton and no motion.
  plugin->setExportOptions(true, false, false, false);
  plugin->setAnimationsToExport(std::vector<int>());
  for (const QString& key : PrintPanel::parameterKeys()) {
    QString value = values.value(key);
    // The one key that has no empty default (PrintRecipe.h): the height of 1.x.
    if (key == QLatin1String("print.height_mm") && value.isEmpty())
      value = QString::number(options_.printHeightMm);
    plugin->setParameter(key.toStdWString(), value.toStdWString());
  }

  if (!plugin->exportModel(model, QDir::toNativeSeparators(path).toStdWString())) {
    const QString why = QString::fromStdWString(plugin->lastError());
    return why.isEmpty() ? QObject::tr("Export fehlgeschlagen (kein Grund gemeldet).") : why;
  }
  lastReport_ = QString::fromStdWString(plugin->lastReport());

  // The parts report lies next to the target, named after it.
  const QFileInfo info(path);
  QFile file(info.absoluteDir().filePath(info.completeBaseName() + ".teile.json"));
  if (!file.open(QIODevice::ReadOnly))
    return QString::fromUtf8("Der Export lief, aber sein Teilebericht fehlt: %1")
             .arg(QDir::toNativeSeparators(file.fileName()));
  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject())
    return QString::fromUtf8("Der Teilebericht des Exports ist nicht lesbar: %1")
             .arg(QDir::toNativeSeparators(file.fileName()));
  if (report)
    *report = doc.object();
  return QString();
}
