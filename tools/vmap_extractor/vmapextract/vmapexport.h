/*
 * This file is part of the CMaNGOS Project. See AUTHORS file for Copyright information
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#ifndef VMAPEXPORT_H
#define VMAPEXPORT_H

#include <string>
#include <set>
#include <vector>

typedef unsigned int uint32;
typedef std::set<std::string> StringSet;

enum ModelFlags
{
    MOD_M2 = 1,
    MOD_WORLDSPAWN = 1 << 1,
    MOD_HAS_BOUND = 1 << 2,
    MOD_NO_BREAK_LOS = 1 << 3,
};

class ModelLOSMgr
{
    public:
        class LosModificator
        {
            public:
            bool operator<(LosModificator const& b) const { return id < b.id; }
            bool enable;
            uint32 id;
            std::string filename;
        };
        static std::vector<LosModificator> modificators;
        static bool IsLOSEnabled(uint32 spawnId, std::string model);
        static bool Load();
};

extern const char* szWorkDirWmo;
extern const char* szRawVMAPMagic;                          // vmap magic string for extracted raw vmap data

bool FileExists(const char* file);
void strToLower(char* str);

bool ExtractSingleWmo(std::string& fname);

// WMO_NAME_COLLISION_FIX_20261105
// Raw WMO files are stored in Buildings/ under their plain file name. Two
// different WMOs with the same plain name (e.g. World\wmo\Azeroth\Buildings\
// Magetower\magetower.wmo = Tower of Azora and World\custom\Dalaran\magetower\
// magetower.wmo) used to share one raw file: the first one extracted won and
// every spawn of the other got its geometry. ScanWmoNameCollisions() collects
// all root WMO paths of the opened archives once; GetWmoLocalName() returns
// the plain name for a unique name and, for a shared name, the plain name
// for the lexicographically smallest normalized path and
// "<name>_c<fnv1a32 of the normalized path>.wmo" for every other path. The
// result does not depend on archive or listfile order. Callers apply their
// usual fixnamen()/fixname2() to the returned name.
void ScanWmoNameCollisions();
std::string GetWmoLocalName(std::string const& mpqPath);

/* @param origPath = original path of the model, cleaned with fixnamen and fixname2
 * @param fixedName = will store the translated name (if changed)
 * @param failedPaths = Set to collect errors
 */
bool ExtractSingleModel(std::string& origPath, std::string& fixedName, StringSet& failedPaths);

void ExtractGameobjectModels();

#endif
