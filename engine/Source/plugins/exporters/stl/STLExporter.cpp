/*----------------------------------------------------------------------*\
| This file is part of WoW Model Viewer                                  |
|                                                                        |
| WoW Model Viewer is free software: you can redistribute it and/or      |
| modify it under the terms of the GNU General Public License as         |
| published by the Free Software Foundation, either version 3 of the     |
| License, or (at your option) any later version.                        |
|                                                                        |
| WoW Model Viewer is distributed in the hope that it will be useful,    |
| but WITHOUT ANY WARRANTY; without even the implied warranty of         |
| MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the          |
| GNU General Public License for more details.                           |
|                                                                        |
| You should have received a copy of the GNU General Public License      |
| along with WoW Model Viewer.                                           |
| If not, see <http://www.gnu.org/licenses/>.                            |
\*----------------------------------------------------------------------*/

/*
 * STLExporter.cpp -- see STLExporter.h for what this plugin does and deliberately leaves out.
 */

#define _STLEXPORTER_CPP_
#include "STLExporter.h"
#undef _STLEXPORTER_CPP_

// Includes / class Declarations
//--------------------------------------------------------------------
// STL
#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Qt
#include <QFileInfo>
#include <QLocale>
#include <QString>

// Externals
#include "glm/glm.hpp"
#include "glm/gtc/matrix_transform.hpp"
#include "glm/gtc/quaternion.hpp"

// Other libraries
#include "Bone.h"
#include "ModelRenderPass.h"
#include "WoWItem.h"
#include "WoWModel.h"

#include "GlobalSettings.h"
#include "logger/Logger.h"

// Current library
#include "PartsReport.h"
#include "PrintMesh.h"
#include "PrintPipeline.h"
#include "PrintRecipe.h"

// Namespaces used
//--------------------------------------------------------------------

// Beginning of implementation
//--------------------------------------------------------------------
namespace
{
  // This plugin is compiled with /utf-8 (its CMakeLists), so the umlauts and symbols in the
  // wide literals below arrive intact; QString::fromWCharArray reads them as they are.
  QString W(const wchar_t * s) { return QString::fromWCharArray(s); }

  // The report is read by a German user; "1,83 m" and "84.213 Dreiecke" are what they expect.
  QString num(double v, int decimals = 0)
  {
    return QLocale(QLocale::German, QLocale::Germany).toString(v, 'f', decimals);
  }

  // The sentences PrintRecipe and PrintPipeline hand back are UTF-8.
  std::wstring fromUtf8(const std::string & s)
  {
    return QString::fromUtf8(s.data(), (int)s.size()).toStdWString();
  }

  // Above this the figure does not fit the Z of widespread printers (MK3S 210 mm,
  // CORE One 270 mm) without being cut -- which is the slicer's job, not ours.
  const double COMMON_BUILD_HEIGHT_MM = 250.0;
  // Below this many triangles an open part is trim, not a sheet worth a warning.
  const size_t OPEN_SHEET_MIN_TRIANGLES = 50;

  // Light, not matter. Mirrors _is_effect_plane() in the Blender add-on -- an unlit pass that
  // blends or adds is a particle/glow billboard, frozen into a flat quad -- and goes one step
  // further for the printer: an ADDITIVE pass is dropped even when it is lit, because whatever
  // it contributes is brightness, and brightness has no volume. Alpha-tested cut-outs (hair
  // cards, cloth edges, blend 1) are geometry and stay, as flat cards; the concept lists
  // rebuilding hair from the alpha texture under "what we do not build".
  bool isEffectPlane(const ModelRenderPass * p)
  {
    const bool additive = (p->blendmode == 3 || p->blendmode == 4);
    const bool blended = (p->blendmode >= 2);   // alpha blend, additive, modulate, modulate2x
    return additive || (p->unlit && blended);
  }

  // What a warning calls a part: the character geoset group ("Cloak", "Skirt") where there is
  // one, otherwise model and geoset id.
  QString partLabel(WoWModel * model, const ModelGeosetHD * g)
  {
    if (model->modelType == MT_CHAR)
    {
      const QString group = WoWModel::getCGGroupName((CharGeosets)(g->id / 100));
      if (!group.isEmpty())
        return group;
    }
    return QString("%1 (Geoset %2)").arg(QFileInfo(model->name()).baseName()).arg(g->id);
  }

  // Replicates Bone::calcMatrix, which wow.dll does not export, the way the FBX exporter's
  // srcBoneWorld does: m = T(pivot) * T(animTrans) * R * S * T(-pivot), world = parent * m.
  // Memoised per call. Billboarding is left out; skeleton bones do not use it.
  glm::mat4 boneWorld(WoWModel * mdl, int b, ssize_t anim, size_t time,
                      std::vector<glm::mat4> & cache, std::vector<char> & done)
  {
    if (b < 0 || b >= (int)mdl->bones.size())
      return glm::mat4(1.0f);
    if (done[b])
      return cache[b];
    done[b] = 1;
    Bone & bone = mdl->bones[b];
    glm::mat4 mm(1.0f);
    if (bone.rot.uses(anim) || bone.scale.uses(anim) || bone.trans.uses(anim))
    {
      mm = glm::translate(mm, bone.pivot);
      if (bone.trans.uses(anim)) mm = glm::translate(mm, bone.trans.getValue(anim, time));
      if (bone.rot.uses(anim))   mm = mm * glm::mat4_cast(bone.rot.getValue(anim, time));
      if (bone.scale.uses(anim)) mm = glm::scale(mm, bone.scale.getValue(anim, time));
      mm = glm::translate(mm, bone.pivot * -1.0f);
    }
    cache[b] = (bone.parent > -1) ? boneWorld(mdl, bone.parent, anim, time, cache, done) * mm : mm;
    return cache[b];
  }

  // The bone matrices to skin with: the ones the viewport last rendered (Bone::mat), or --
  // when no frame has been drawn yet, which is the case for a headless --export that runs
  // before the window shows -- the same matrices computed here for the model's current clip
  // and time. WoWModel::calcBones is private and Bone::calcMatrix is not exported, hence the
  // replica. What it leaves out is what only a running animation manager sets (secondary
  // clip, mouth clip, closed fists), and a run that has drawn no frame has none of those.
  // Bone::calc is what tells the two cases apart: initV3 clears it, calcMatrix sets it.
  std::vector<glm::mat4> boneMatrices(WoWModel * model)
  {
    std::vector<glm::mat4> out(model->bones.size(), glm::mat4(1.0f));
    bool posed = false;
    for (const Bone & b : model->bones)
      if (b.calc) { posed = true; break; }
    if (posed)
    {
      for (size_t i = 0; i < model->bones.size(); i++)
        out[i] = model->bones[i].mat;
      return out;
    }
    std::vector<char> done(model->bones.size(), 0);
    for (size_t b = 0; b < model->bones.size(); b++)
      boneWorld(model, (int)b, (ssize_t)model->anim, model->animtime, out, done);
    return out;
  }

  // Open a std::fstream on a path that arrives as std::wstring. MSVC takes the wide path
  // directly; elsewhere the plugin API's wstring is narrowed like the OBJ exporter does.
  template <typename Stream> void openBinary(Stream & s, const std::wstring & path, std::ios::openmode mode)
  {
#ifdef _WIN32
    s.open(path.c_str(), mode | std::ios::binary);
#else
    s.open(QString::fromStdWString(path).toLocal8Bit().constData(), mode | std::ios::binary);
#endif
  }

  // The files of one export: everything PrintPipeline writes lies next to the target, under
  // names it derives from the target's. This is the only place where those names meet a disk.
  class TargetFolder : public PrintPipeline::Files
  {
    public:
      explicit TargetFolder(const QFileInfo & target) : m_folder(target.path()) {}

      std::unique_ptr<std::ostream> create(const std::string & name) override
      {
        std::unique_ptr<std::ofstream> out(new std::ofstream);
        openBinary(*out, pathOf(name), std::ios::out | std::ios::trunc);
        if (!*out)
          return std::unique_ptr<std::ostream>();
        return std::unique_ptr<std::ostream>(out.release());
      }

      std::unique_ptr<std::istream> open(const std::string & name) override
      {
        std::unique_ptr<std::ifstream> in(new std::ifstream);
        openBinary(*in, pathOf(name), std::ios::in);
        if (!*in)
          return std::unique_ptr<std::istream>();
        return std::unique_ptr<std::istream>(in.release());
      }

    private:
      std::wstring pathOf(const std::string & name) const
      {
        return (m_folder + "/" + QString::fromUtf8(name.data(), (int)name.size())).toStdWString();
      }

      QString m_folder;
  };

  // The side of a piece that has no attachment point of its own (merged into the mesh): only
  // the two hand slots say one.
  PartsReport::Side sideOfSlot(CharSlots slot)
  {
    if (slot == CS_HAND_RIGHT)
      return PartsReport::Right;
    if (slot == CS_HAND_LEFT)
      return PartsReport::Left;
    return PartsReport::Middle;
  }

  // Which side of the body a piece sits on. The two hand slots say it themselves, wherever
  // the weapon hangs while sheathed; everything else goes by its attachment point.
  PartsReport::Side sideOf(CharSlots slot, POSITION_SLOTS at)
  {
    if (slot == CS_HAND_RIGHT || slot == CS_HAND_LEFT)
      return sideOfSlot(slot);
    switch (at)
    {
      case ATT_LEFT_WRIST:
      case ATT_LEFT_PALM:
      case ATT_LEFT_ELBOW:
      case ATT_LEFT_SHOULDER:
      case ATT_LEFT_KNEE:
      case ATT_LEFT_HIP:
      case ATT_LEFT_SHOULDER_HORIZONTAL:
      case ATT_LEFT_PALM2:
      case ATT_LEFT_BACK_SHEATH:
      case ATT_LEFT_BACK:
      case ATT_LEFT_HIP_SHEATH:
      case ATT_LEFT_FOOT:
      case ATT_ALTERED_SHOULDER_L:
        return PartsReport::Left;
      case ATT_RIGHT_PALM:
      case ATT_RIGHT_ELBOW:
      case ATT_RIGHT_SHOULDER:
      case ATT_RIGHT_KNEE:
      case ATT_RIGHT_HIP:
      case ATT_RIGHT_SHOULDER_HORIZONTAL:
      case ATT_RIGHT_PALM2:
      case ATT_RIGHT_BACK_SHEATH:
      case ATT_RIGHT_BACK:
      case ATT_RIGHT_HIP_SHEATH:
      case ATT_RIGHT_FOOT:
      case ATT_ALTERED_SHOULDER_R:
        return PartsReport::Right;
      default:
        return PartsReport::Middle;
    }
  }

  // The height of a character's body in model units: what a wearer's body height is divided
  // by to get the scale of a costume. Measured on the skin alone and in the bind pose, in which
  // every character stands upright -- hair, a helmet, a raised weapon or a bow in the current
  // pose must not make the wearer "taller" and every piece smaller. The skin is geoset 0 plus
  // the shown torso (22xx) and head shape (32xx): on the HD models geoset 0 ends at the neck
  // (human male 1.72 units, with the head 2.02; an orc 2.05 and 2.30, measured on the live
  // models). Only the character's own geosets count, before the first merged range, so
  // neither a merged helmet's nor a customisation model's geosets do. The model stands on
  // z = 0; the skin may end above it where the feet are a geoset of their own, so the ground
  // counts as the lower end. 0 when there is no skin to measure.
  double bodyHeight(WoWModel * model)
  {
    size_t own = model->geosets.size();
    for (const auto & r : model->mergedGeosetRanges)
      own = (std::min)(own, (size_t)r.second.first);
    bool any = false;
    float top = 0.0f, bottom = 0.0f;
    for (size_t gi = 0; gi < own; gi++)
    {
      const ModelGeosetHD * g = model->geosets[gi];
      if (!g)
        continue;
      const int group = (int)(g->id / 100);
      const bool skin = g->id == 0 || (g->display && (group == CG_TORSO || group == CG_FACE));
      if (!skin)
        continue;
      const size_t end = (std::min)((size_t)g->vstart + g->vcount, model->origVertices.size());
      for (size_t v = g->vstart; v < end; v++)
      {
        const float z = model->origVertices[v].pos.z;
        top = any ? (std::max)(top, z) : z;
        bottom = any ? (std::min)(bottom, z) : z;
        any = true;
      }
    }
    if (!any)
      return 0.0;
    return (double)top - (double)(std::min)(bottom, 0.0f);
  }

  // A left-hand weapon whose item asks for it is drawn mirrored in its own frame
  // (WoWItem.cpp sets mirrored_, WoWModel::drawModel flips Y). The file has to show it the
  // same way, or a curved off-hand blade comes out as a second main-hand one.
  glm::mat4 itemMirror(const WoWModel * item)
  {
    return item->mirrored_ ? glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, -1.0f, 1.0f))
                           : glm::mat4(1.0f);
  }

  // The character's items in a fixed order: by slot, then by item. WoWModel keeps them in
  // an unordered set of pointers, whose order follows heap addresses and so changes from run
  // to run. Walked in that order, the parts were numbered differently each time
  // ("_01_kopf" once, "_03_kopf" the next) and the triangles of the old STL export came in
  // another order. One item per slot, so the order is complete.
  std::vector<WoWItem *> itemsInOrder(WoWModel * model)
  {
    std::vector<WoWItem *> list;
    for (WoWModel::iterator it = model->begin(); it != model->end(); ++it)
      if (*it)
        list.push_back(*it);
    std::stable_sort(list.begin(), list.end(), [](WoWItem * a, WoWItem * b) {
      if ((int)a->slot() != (int)b->slot())
        return (int)a->slot() < (int)b->slot();
      return a->id() < b->id();
    });
    return list;
  }

  std::string utf8(const QString & s)
  {
    const QByteArray b = s.toUtf8();
    return std::string(b.constData(), (size_t)b.size());
  }

  // A model from the game's item folders ("item/objectcomponents/head/..."): a piece of
  // equipment even when nobody wears it, as opposed to a creature or a building.
  bool isItemModel(const WoWModel * model)
  {
    return QString::fromStdString(model->modelname).toLower().replace('\\', '/')
             .startsWith(QLatin1String("item/"));
  }

  // The export target as PrintPipeline names its files after it.
  PrintPipeline::Target targetOf(const QFileInfo & target)
  {
    PrintPipeline::Target t;
    t.fileName = utf8(target.fileName());
    t.base = utf8(target.completeBaseName());
    t.threeMf = target.suffix().compare("3mf", Qt::CaseInsensitive) == 0;
    t.producer = utf8(QString("%1 %2").arg(QString::fromStdWString(GLOBALSETTINGS.appName()))
                                      .arg(QString::fromStdWString(GLOBALSETTINGS.appVersion())));
    return t;
  }
}


// Constructors
//--------------------------------------------------------------------


// Destructor
//--------------------------------------------------------------------


// Public methods
//--------------------------------------------------------------------
std::wstring STLExporter::menuLabel() const
{
  // "STL", not "STL (3D-Druck)": ExportController turns this into the format label, and
  // --export <Format>,<Pfad> matches that label verbatim.
  return L"STL...";
}

std::wstring STLExporter::fileSaveTitle() const
{
  return L"STL für den 3D-Druck speichern";
}

std::wstring STLExporter::fileSaveFilter() const
{
  return L"STL files (*.stl)|*.stl";
}

bool STLExporter::exportModel(Model * m, std::wstring target)
{
  m_lastError.clear();
  m_lastReport.clear();

  WoWModel * model = dynamic_cast<WoWModel *>(m);
  if (!model)
  {
    m_lastError = L"Kein WoW-Modell geladen.";
    return false;
  }

  // What was asked for. Anything unparseable or absurd is refused rather than silently
  // replaced: a 20 mm figure written where 200 was meant looks like success in the dialog.
  PrintRecipe::Recipe recipe;
  {
    std::string why;
    if (!PrintRecipe::parse(m_parameters, recipe, &why))
    {
      m_lastError = fromUtf8(why);
      return false;
    }
  }
  const QFileInfo targetInfo(QString::fromStdWString(target));
  const bool threeMf = targetOf(targetInfo).threeMf;
  // Nothing 2.0 added is asked for, so the file is the one 1.x wrote, to the byte. A .3mf
  // target is never that: 1.x knew no 3MF and would have put STL bytes under that name.
  const bool legacy = PrintRecipe::isLegacy(recipe) && !threeMf;
  const double heightMm = recipe.heightMm;

  if (legacy)
    LOG_INFO << "Exporting" << model->modelname.c_str() << "as STL for printing, height"
             << heightMm << "mm, to" << QString::fromStdWString(target);
  else
    LOG_INFO << "Exporting" << model->modelname.c_str() << "for printing (fit"
             << (int)recipe.fit << ", parts" << (int)recipe.parts << ", wall" << recipe.wallMm
             << "mm, refine" << recipe.refine << ", split" << recipe.split << ", dry run"
             << recipe.dryRun << ") to" << QString::fromStdWString(target);

  // --- the geometry, part by part -------------------------------------------------------------
  PrintPipeline::Input in;
  in.modelName = utf8(QFileInfo(model->name()).baseName());
  in.character = (model->modelType == MT_CHAR);
  in.bodyShown = model->showModel;
  // ChrRaces ids are small positive numbers. Anything else is a race the engine did not
  // resolve, and the report is better without it than with a wrong one.
  if (in.character && model->infos.raceID > 0 && model->infos.raceID < 1000)
  {
    in.raceId = model->infos.raceID;
    if (model->infos.sexID == 0 || model->infos.sexID == 1)
      in.sex = model->infos.sexID;
  }
  in.bodyHeightUnits = in.character ? bodyHeight(model) : 0.0;

  QStringList sheets;
  Counters counters;

  // The viewport's mirror is part of what the user sees, so it is part of what gets printed
  // (PrintMesh::appendTriangle fixes the winding). The uniform scale_ is not: the figure is
  // rescaled to the requested size regardless.
  glm::mat4 bodyWorld(1.0f);
  if (model->mirrored_)
    bodyWorld = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, -1.0f, 1.0f));

  // Which of the character's geosets belong to an equipment piece: the "collections" models
  // merged into its mesh. Everything else is the body (customisation models included).
  Destination bodyTo;
  if (in.character)
  {
    bodyTo.partOfGeoset.assign(model->geosets.size(), -1);
    for (WoWItem * item : itemsInOrder(model))
    {
      if (!item || !item->mergedModel())
        continue;
      const auto range = model->mergedGeosetRanges.find(item->mergedModel());
      if (range == model->mergedGeosetRanges.end())
        continue;
      const size_t part = PrintPipeline::partFor(in, PrintPipeline::Merged, (int)item->slot(),
                                                 sideOfSlot(item->slot()),
                                                 (std::max)(item->id(), 0), std::string());
      for (size_t g = range->second.first;
           g < (size_t)range->second.first + range->second.second && g < bodyTo.partOfGeoset.size(); g++)
        bodyTo.partOfGeoset[g] = (int)part;
    }
  }

  // The body's bone matrices are needed whether or not the body is shown: the attachments
  // below hang off them even when the body itself is hidden (item view).
  const std::vector<glm::mat4> bodyBones = boneMatrices(model);
  collect(model, bodyWorld, bodyBones, bodyTo, in, sheets, counters);

  // Attachments: the same walk as FBXExporter::createMeshes() and the OBJ exporter, the same
  // world transform WMV renders with (ModelAttachment::setup: bone.mat, then the attachment
  // offset, then the item's own mirror), and the same rule -- what the viewport hides, the
  // export leaves out.
  size_t items = 0;
  for (WoWItem * worn : itemsInOrder(model))
  {
    std::map<POSITION_SLOTS, WoWModel *> itemModels = worn->models();
    for (auto & slot : itemModels)
    {
      WoWModel * item = slot.second;
      if (!item || !item->showModel)
        continue;

      glm::mat4 world = bodyWorld;
      const int l = model->attLookup[slot.first];
      if (l > -1 && l < (int)model->atts.size())
      {
        const int b = model->atts[l].bone;
        if (b >= 0 && b < (int)bodyBones.size())
          world = bodyWorld * bodyBones[b] * glm::translate(glm::mat4(1.0f), model->atts[l].pos);
      }
      world = world * itemMirror(item);

      Destination to;
      to.fixedPart = (int)PrintPipeline::partFor(in, PrintPipeline::Attached, (int)worn->slot(),
                                                 sideOf(worn->slot(), slot.first),
                                                 (std::max)(worn->id(), 0), std::string());
      const std::vector<glm::mat4> itemBones = boneMatrices(item);
      if (collect(item, world, itemBones, to, in, sheets, counters) > 0)
        items++;
    }
  }
  in.effectPasses = counters.effectPasses;

  if (!legacy)
    return exportPrint(in, recipe, targetInfo);

  // --- the export of 1.x ------------------------------------------------------------------------
  PrintMesh::Triangles tris = PrintPipeline::flatten(in);
  if (tris.empty())
  {
    m_lastError = W(L"Nichts zu exportieren: kein sichtbares Teil mit druckbarer Geometrie. "
                    L"Modell oder Teil einblenden.").toStdWString();
    return false;
  }

  // Scale: from the model's own units (yards) to the requested millimetres, measured on the
  // kept geometry -- a gnome and a tauren are a factor two apart, so nothing is hardcoded.
  // Which extent the number applies to is PrintPipeline::legacyFit's business: the height of
  // a standing figure, the long side of anything else.
  const bool bodyShown = model->showModel;
  const bool figure = (model->modelType == MT_CHAR) && bodyShown;
  PrintPipeline::LegacyFit fit;
  switch (PrintPipeline::legacyFit(tris, figure, heightMm, fit))
  {
    case PrintPipeline::LegacyNoExtent:
      m_lastError = W(L"Das Modell hat keine Ausdehnung -- nichts zu skalieren.").toStdWString();
      return false;
    case PrintPipeline::LegacyNothingLeft:
      m_lastError = W(L"Nach dem Entfernen entarteter Dreiecke bleibt keine Geometrie.").toStdWString();
      return false;
    default:
      break;
  }
  const int axis = fit.axis;
  const double realSizeMm = fit.realSizeMm;

  // Write.
  {
    std::ofstream out;
    openBinary(out, target, std::ios::out | std::ios::trunc);
    if (!out)
    {
      m_lastError = W(L"Datei kann nicht geschrieben werden: %1")
                      .arg(QString::fromStdWString(target)).toStdWString();
      return false;
    }
    const QString header = QString("%1 %2 STL mm height=%3")
                             .arg(QString::fromStdWString(GLOBALSETTINGS.appName()))
                             .arg(QString::fromStdWString(GLOBALSETTINGS.appVersion()))
                             .arg(heightMm);
    if (!PrintMesh::writeBinarySTL(out, tris, header.toLatin1().constData()))
    {
      m_lastError = W(L"Fehler beim Schreiben von %1").arg(QString::fromStdWString(target)).toStdWString();
      return false;
    }
    out.close();
    if (!out)
    {
      m_lastError = W(L"Fehler beim Schreiben von %1").arg(QString::fromStdWString(target)).toStdWString();
      return false;
    }
  }

  // Read back. The acceptance is the file on disk, not the buffer that was handed to the
  // writer -- and the height in the file is the one number a unit mistake would corrupt.
  PrintMesh::STLInfo info;
  {
    std::ifstream in;
    openBinary(in, target, std::ios::in);
    if (!in || !PrintMesh::readBinarySTL(in, info, PrintMesh::CONTACT_SLAB_MM))
    {
      m_lastError = W(L"Geschrieben, aber nicht als binäre STL lesbar: %1")
                      .arg(QString::fromStdWString(target)).toStdWString();
      return false;
    }
  }
  const glm::vec3 size = info.bounds.size();
  if (info.triangles != tris.size() ||
      std::fabs(size[axis] - heightMm) > std::max(0.5, 0.01 * heightMm))
  {
    m_lastError = W(L"Geschrieben, aber die Datei misst %1 mm statt %2 mm (%3 von %4 Dreiecken). "
                    L"Nicht drucken.")
                    .arg(num(size[axis], 1)).arg(num(heightMm)).arg(num((double)info.triangles))
                    .arg(num((double)tris.size())).toStdWString();
    return false;
  }

  // The report: what was written, in the numbers the slicer will show, plus the warnings the
  // slicer would otherwise be the first to raise. The box is given as X × Y × Z, the axes
  // every slicer labels the same way; a WoW model faces +X and stands along Z.
  QStringList lines;
  // The warnings among them go to the parts report as well: the print page and the hand-over
  // read their hints from there, not from this dialog text.
  QStringList hints;
  QString what;
  if (model->modelType != MT_CHAR)
    what = W(L"Modell");
  else if (!bodyShown)
    what = W(L"Nur Teil (Körper ausgeblendet): %1 Anhänge").arg(items);
  else if (items > 0)
    what = W(L"Ganze Figur mit %1 Anhängen").arg(items);
  else
    what = W(L"Ganze Figur");
  lines << W(L"%1 · %2 Dreiecke · %3 %4 mm · Box %5 × %6 × %7 mm (X × Y × Z)")
             .arg(what).arg(num((double)info.triangles))
             .arg(axis == 2 ? W(L"Höhe") : W(L"längste Seite")).arg(num(heightMm))
             .arg(num(size.x)).arg(num(size.y)).arg(num(size.z));
  // The scale line only means something for a thing that stands: a figure's model height is
  // its in-game height. A lone weapon's model is drawn at whatever size the artist chose
  // and is rescaled per wearer, so "aus 2,86 m" for a sword would be a number without a
  // meaning.
  if (axis == 2 && realSizeMm > 0.0)
    lines << W(L"Maßstab etwa 1:%1 — aus %2 m werden %3 mm.")
               .arg(num(realSizeMm / heightMm, 1)).arg(num(realSizeMm / 1000.0, 2)).arg(num(heightMm));

  const float contact = std::min(info.contact.x, info.contact.y);
  if (contact < PrintMesh::CONTACT_MIN_MM)
  {
    hints << W(L"Standfläche nur %1 × %2 mm — das Teil berührt die Platte kaum. "
               L"Im Slicer auf eine Fläche legen (PrusaSlicer: Taste F) oder Raft/Brim "
               L"einschalten, sonst wird es abgewiesen.")
               .arg(num(info.contact.x, 1)).arg(num(info.contact.y, 1));
    lines << W(L"⚠ ") + hints.last();
  }
  else
    lines << W(L"Standfläche %1 × %2 mm.").arg(num(info.contact.x)).arg(num(info.contact.y));

  if (heightMm > COMMON_BUILD_HEIGHT_MM)
  {
    hints << W(L"%1 mm passt auf die meisten Drucker nicht — im Slicer zerteilen "
               L"(PrusaSlicer: Taste C).").arg(num(heightMm));
    lines << W(L"⚠ ") + hints.last();
  }

  if (!sheets.isEmpty())
  {
    hints << W(L"Ohne Dicke: %1 — solche Flächen druckt der Slicer nicht. "
               L"Vor dem Druck in Blender verdicken (Add-on „MViewer FBX“, „3D-Druck“).")
               .arg(sheets.join(", "));
    lines << W(L"⚠ ") + hints.last();
  }

  if (counters.effectPasses > 0)
  {
    hints << W(L"%1 Effektflächen (Glühen, Partikel-Ebenen) weggelassen.")
               .arg((int)counters.effectPasses);
    lines << hints.last();
  }

  lines << (figure
              ? W(L"Die Datei ist maßstabsgerecht und steht auf der Platte. Wasserdicht "
                  L"(Nähte an Hals, Handgelenk, Knöchel) macht sie erst der Blender-Schritt.")
              : W(L"Die Datei ist maßstabsgerecht und liegt auf der Platte. Offene Kanten und "
                  L"dünne Flächen schließt erst der Blender-Schritt."));

  // The parts report beside it, as after every print export: the print page and the hand-over
  // read the sizes from there. The STL above is complete and checked without it, so a report
  // that cannot be written is a remark, not a failed export.
  {
    const PrintPipeline::Target t = targetOf(targetInfo);
    TargetFolder folder(targetInfo);
    std::string why;
    std::vector<std::string> reportHints;
    for (const QString & hint : hints)
    {
      const QByteArray utf8 = hint.toUtf8();
      reportHints.push_back(std::string(utf8.constData(), (size_t)utf8.size()));
    }
    const PartsReport::Report report =
      PrintPipeline::legacyReport(in, recipe, t, fit, info.triangles, info.bounds, reportHints);
    if (!PrintPipeline::writeReport(folder, t, report, &why))
      lines << W(L"⚠ ") + QString::fromStdWString(fromUtf8(why));
  }

  for (const QString & line : lines)
    LOG_INFO << line;
  m_lastReport = lines.join("\n").toStdWString();
  return true;
}

// Protected methods
//--------------------------------------------------------------------

// Private methods
//--------------------------------------------------------------------
bool STLExporter::exportPrint(const PrintPipeline::Input & in, const PrintRecipe::Recipe & recipe,
                              const QFileInfo & target)
{
  TargetFolder folder(target);
  PrintPipeline::Outcome outcome;
  if (!PrintPipeline::run(in, recipe, targetOf(target), folder, outcome))
  {
    m_lastError = fromUtf8(outcome.error);
    return false;
  }
  QStringList lines;
  for (const std::string & line : outcome.lines)
    lines << QString::fromUtf8(line.data(), (int)line.size());
  for (const QString & line : lines)
    LOG_INFO << line;
  m_lastReport = lines.join("\n").toStdWString();
  return true;
}

size_t STLExporter::collect(WoWModel * model, const glm::mat4 & world,
                            const std::vector<glm::mat4> & bones, const Destination & to,
                            PrintPipeline::Input & in, QStringList & sheets, Counters & c) const
{
  if (!model || !model->showModel)
    return 0;

  // The pose. model->vertices is a mapped VBO pointer that is only valid inside animate();
  // the OBJ exporter reads it anyway, which is one of its three bugs. Skin here from the bind
  // pose with the bone matrices boneMatrices() delivered -- the same arithmetic as
  // WoWModel::animate(), including its choice to skip an out-of-range bone rather than
  // renormalise, so the file shows what the viewport shows.
  const bool skin = model->animated && !bones.empty();
  std::vector<glm::vec3> posed(model->origVertices.size());
  for (size_t i = 0; i < model->origVertices.size(); i++)
  {
    const ModelVertex & ov = model->origVertices[i];
    if (!skin)
    {
      posed[i] = ov.pos;
      continue;
    }
    glm::vec3 v(0.0f);
    float weight = 0.0f;
    for (size_t b = 0; b < 4; b++)
    {
      if (ov.weights[b] == 0)
        continue;
      const size_t bi = ov.bones[b];
      if (bi >= bones.size())
        continue;
      const float w = (float)ov.weights[b] / 255.0f;
      v += glm::vec3(bones[bi] * glm::vec4(ov.pos, 1.0f)) * w;
      weight += w;
    }
    posed[i] = (weight > 0.0f) ? v : ov.pos;
  }

  // Which geosets. Visible passes only -- init(true) is the FBX exporter's gate, "visible at
  // some instant of its opacity animation", not "visible this instant". Each geoset once: a
  // multi-layer material references the same geoset once per layer, and a surface written
  // twice is precisely the doubled shell a slicer flags as non-manifold. A geoset whose every
  // visible pass is an effect plane is left out; one with any solid pass stays.
  std::map<int, bool> keep;   // geoIndex -> has at least one solid (printable) pass
  for (size_t i = 0; i < model->passes.size(); i++)
  {
    ModelRenderPass * p = model->passes[i];
    if (!p->init(true))
      continue;
    if (isEffectPlane(p))
    {
      c.effectPasses++;
      keep.insert(std::make_pair(p->geoIndex, false));   // does not overwrite a true
      continue;
    }
    keep[p->geoIndex] = true;
  }

  size_t total = 0;
  for (const auto & kv : keep)
  {
    if (!kv.second || kv.first < 0 || kv.first >= (int)model->geosets.size())
      continue;
    const ModelGeosetHD * g = model->geosets[kv.first];
    if (g->icount < 3 || (size_t)g->istart + g->icount > model->indices.size())
    {
      LOG_ERROR << "Geoset" << g->id << "of" << model->modelname.c_str()
                << "indexes past the index buffer -- skipped";
      continue;
    }

    // A part whose edges are mostly open is a sheet: a cape, a tabard, a skirt. Measured on
    // the indexed geometry, before it becomes triangle soup and the information is gone.
    const uint32 * idx = &model->indices[g->istart];
    const size_t faces = g->icount / 3;
    const float open = PrintMesh::openEdgeRatio(idx, g->icount);
    const bool sheet = open > PrintMesh::OPEN_SHEET_RATIO && faces >= OPEN_SHEET_MIN_TRIANGLES;

    // Where the geoset goes: the attachment's piece, the merged piece it belongs to, or the
    // body -- a sheet of the body as a part of its own, so the 2.0 path can give it a wall.
    size_t part = 0;
    if (to.fixedPart >= 0)
      part = (size_t)to.fixedPart;
    else if ((size_t)kv.first < to.partOfGeoset.size() && to.partOfGeoset[kv.first] >= 0)
      part = (size_t)to.partOfGeoset[kv.first];
    else if (model->modelType != MT_CHAR)
      part = PrintPipeline::partFor(in, isItemModel(model) ? PrintPipeline::ItemModel : PrintPipeline::Model,
                                    -1, PartsReport::Middle, 0, in.modelName);
    else if (sheet)
      part = PrintPipeline::partFor(in, PrintPipeline::BodySheet, -1, PartsReport::Middle, 0,
                                    utf8(partLabel(model, g)));
    else
      part = PrintPipeline::partFor(in, PrintPipeline::Body, -1, PartsReport::Middle, 0, std::string());

    PrintMesh::Triangles & tris = in.parts[part].tris;
    size_t written = 0;
    for (size_t f = 0; f < faces; f++)
    {
      const uint32 a = idx[f * 3], b = idx[f * 3 + 1], cc = idx[f * 3 + 2];
      if (a >= posed.size() || b >= posed.size() || cc >= posed.size())
        continue;
      PrintMesh::appendTriangle(tris, world, posed[a], posed[b], posed[cc]);
      written++;
    }
    if (written == 0)
      continue;
    PrintPipeline::appended(in, part, written);
    total += written;
    c.geosets++;

    if (sheet)
    {
      const QString label = partLabel(model, g);
      if (!sheets.contains(label))
        sheets << label;
    }
  }
  return total;
}
