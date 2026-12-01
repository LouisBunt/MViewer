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
 * STLExporter.h
 *
 * STL and 3MF for the 3D printer. Walks what the viewport shows -- the posed figure, the
 * visible geosets, the visible attachments -- without the glow and particle sheets that have
 * no matter to print, and hands the triangles to PrintPipeline part by part: the body, each
 * equipment piece merged into the character mesh, each attached piece by its slot and side.
 *
 * Two paths:
 *  - Without any of the 2.0 keys the export is the one of 1.x, to the byte: one binary STL
 *    in millimetres, scaled to a requested height, standing on z = 0, read back and reported
 *    (PrintPipeline::legacyFit). It does not thicken, weld or cut.
 *  - With them PrintPipeline::run brings every part to one scale (a height, the wearer's
 *    body height or a factor), welds, smooths, gives open pieces a wall, cuts to the build
 *    volume and writes one 3MF or one STL per piece.
 * Either way <base>.teile.json lies beside the export afterwards (PartsReport.h); a dry run
 * writes only that.
 *
 * Everything past the walk over the model is engine-free and tested in tests/pipelinetest;
 * this file only knows the engine.
 *
 * Settings arrive through ExporterPlugin::setParameter; PrintRecipe.h lists the keys
 * ("print.height_mm", "fit.mode", "parts.mode", "prep.wall_mm", ...). The plugin keeps every
 * key it was ever given, so a caller that wants the export of 1.x must reset the others.
 */

#ifndef _STLEXPORTER_H_
#define _STLEXPORTER_H_

// Includes / class Declarations
//--------------------------------------------------------------------
// STL
#include <string>
#include <vector>

// Qt
#include <QStringList>
#include <QtPlugin>

// Externals
class QFileInfo;
class WoWModel;

// Other libraries
#include "glm/glm.hpp"

#define _EXPORTERPLUGIN_CPP_ // to define interface
#include "ExporterPlugin.h"
#undef _EXPORTERPLUGIN_CPP_

// Current library
#include "PrintMesh.h"
#include "PrintPipeline.h"
#include "PrintRecipe.h"

// Namespaces used
//--------------------------------------------------------------------


// Class Declaration
//--------------------------------------------------------------------
class STLExporter : public ExporterPlugin
{
    Q_INTERFACES(ExporterPlugin)
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "wowmodelviewer.exporters.STLExporter" FILE "stlexporter.json")

  public :
    // Constants / Enums

    // Constructors
    STLExporter() {}

    // Destructors
    ~STLExporter() {}

    // Methods
    std::wstring menuLabel() const;

    std::wstring fileSaveTitle() const;
    std::wstring fileSaveFilter() const;

    bool exportModel(Model *, std::wstring file);

    // Members

  protected :
    // Constants / Enums

    // Constructors

    // Destructors

    // Methods

    // Members

  private :
    // Constants / Enums

    // Constructors

    // Destructors

    // Methods

    // Bookkeeping for the report.
    struct Counters
    {
      size_t effectPasses = 0;   // passes left out because they are light, not matter
      size_t geosets = 0;        // geosets written
    };

    // Which part of the export the geosets of one model go to: `fixedPart` for an attached
    // piece (all of it is one part), otherwise per geoset index the part of the equipment
    // piece merged into the character there, -1 (or past the end) for the body's own.
    struct Destination
    {
      int fixedPart = -1;
      std::vector<int> partOfGeoset;
    };

    // Appends every visible, printable geoset of one model, skinned with `bones` (one world
    // matrix per model bone) and transformed by world, to the part `to` names for it, in the
    // order 1.x collected them (PrintPipeline::appended). Geosets that are open sheets (no
    // thickness) are named in `sheets`. Returns the number of triangles appended.
    size_t collect(WoWModel * model, const glm::mat4 & world, const std::vector<glm::mat4> & bones,
                   const Destination & to, PrintPipeline::Input & in, QStringList & sheets,
                   Counters & c) const;

    // The 2.0 export of what collect() gathered: PrintPipeline::run with the files next to
    // target. Sets m_lastError or m_lastReport.
    bool exportPrint(const PrintPipeline::Input & in, const PrintRecipe::Recipe & recipe,
                     const QFileInfo & target);

    // Members

    // friend class declarations

};

// static members definition
#ifdef _STLEXPORTER_CPP_

#endif

#endif /* _STLEXPORTER_H_ */
