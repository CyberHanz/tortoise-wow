#!/usr/bin/env python3
"""STEEP_START_TIE_FIX_20261121: neighbour probe under Detour/filter semantics.

Synthetic Detour meshes (no realm). Mirrors the PathFinder start-poly decision:
unfiltered nearest is steep, a non-steep pocket sits within STEEP_START_TIE_DIST.

Cases:
  1. Valid ground neighbour  -> take the tie
  2. Valid off-mesh exit     -> take the tie (passFilter is flags-only)
  3. Ravanne-style dead-end  -> reject tie, keep steep start, findPath reaches end
  4. Swimmer on dead-end     -> still take the tie (GHOST contract)
"""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
source = (ROOT / 'src/game/Maps/PathFinder.cpp').read_text()
assert 'STEEP_START_TIE_FIX_20261121' in source
assert 'hasUsableNonSteepNeighbour || swimmingStart' in source
assert 'Do not require DT_POLYTYPE_GROUND' in source
assert 'neighbourPoly->getType() != DT_POLYTYPE_GROUND' not in source.split(
    'STEEP_START_TIE_FIX_20261121', 1)[1].split('GHOST_STEEP_START_POCKET_20261120', 1)[0]

cpp = r'''
#include "DetourNavMesh.h"
#include "DetourNavMeshBuilder.h"
#include "DetourNavMeshQuery.h"
#include "DetourCommon.h"
#include <cassert>
#include <cstdio>
#include <cstring>

#define STEEP_START_TIE_DIST 1.0f
#define NAV_GROUND 1
#define NAV_WATER 8
#define NAV_STEEP_SLOPES 16
#define MAX_PATH_LENGTH 256

struct Decision {
  dtPolyRef startPoly = 0;
  bool startOnSteep = false;
  bool tied = false;
  bool rejected = false;
};

struct NeighbourHit {
  bool found = false;
  unsigned char type = 0xff;
};

static NeighbourHit FindUsableNonSteepNeighbour(dtNavMesh& mesh, dtPolyRef poly, dtQueryFilter const& filter)
{
  NeighbourHit hit;
  const dtMeshTile* tile = nullptr;
  const dtPoly* p = nullptr;
  if (dtStatusFailed(mesh.getTileAndPolyByRef(poly, &tile, &p)))
    return hit;
  for (unsigned int l = p->firstLink; l != DT_NULL_LINK; l = tile->links[l].next)
  {
    dtPolyRef const neighbour = tile->links[l].ref;
    if (!neighbour)
      continue;
    unsigned short neighbourFlags = 0;
    if (dtStatusFailed(mesh.getPolyFlags(neighbour, &neighbourFlags)))
      continue;
    if (neighbourFlags & NAV_STEEP_SLOPES)
      continue;
    if (!(neighbourFlags & filter.getIncludeFlags()) || (neighbourFlags & filter.getExcludeFlags()))
      continue;
    const dtMeshTile* neighbourTile = nullptr;
    const dtPoly* neighbourPoly = nullptr;
    // Match PathFinder: resolve success only — no DT_POLYTYPE_GROUND gate.
    if (dtStatusFailed(mesh.getTileAndPolyByRef(neighbour, &neighbourTile, &neighbourPoly)))
      continue;
    hit.found = true;
    hit.type = neighbourPoly->getType();
    return hit;
  }
  return hit;
}

static bool HasUsableNonSteepNeighbour(dtNavMesh& mesh, dtPolyRef poly, dtQueryFilter const& filter)
{
  return FindUsableNonSteepNeighbour(mesh, poly, filter).found;
}

// Ravanne-style dead-end: pocket's only edge neighbour is steep.
static bool CreateDeadEndStrip(dtNavMesh& mesh)
{
  unsigned short shared[] = {
    /*0*/0,0,0, /*1*/0,0,4, /*2*/10,0,4, /*3*/10,0,0,
    /*4*/0,0,8, /*5*/10,0,8,
    /*6*/20,0,4, /*7*/20,0,0,
    /*8*/30,0,4, /*9*/30,0,0
  };
  unsigned short polys[] = {
    0,1,2,3,  0xffff,1,2,0xffff,       // steep: pocket on N, ground on E
    1,4,5,2,  0xffff,0xffff,0xffff,0,  // pocket: steep only
    3,2,6,7,  0,0xffff,3,0xffff,       // ground: steep + dest
    7,6,8,9,  0xffff,2,0xffff,0xffff   // dest: ground
  };
  unsigned short flags[] = {
    (unsigned short)(NAV_GROUND | NAV_STEEP_SLOPES),
    NAV_GROUND,
    NAV_GROUND,
    NAV_GROUND
  };
  unsigned char areas[] = {0,0,0,0};
  dtNavMeshCreateParams p{};
  p.verts = shared; p.vertCount = 10;
  p.polys = polys; p.polyFlags = flags; p.polyAreas = areas; p.polyCount = 4; p.nvp = 4;
  p.bmax[0] = 30; p.bmax[1] = 10; p.bmax[2] = 8;
  p.cs = 1; p.ch = 1; p.walkableHeight = 2; p.walkableRadius = .5f; p.walkableClimb = 1; p.buildBvTree = true;
  unsigned char* data = nullptr; int size = 0;
  if (!dtCreateNavMeshData(&p, &data, &size))
    return false;
  return dtStatusSucceed(mesh.init(data, size, DT_TILE_FREE_DATA));
}

// Pocket has a usable non-steep ground neighbour (east).
static bool CreateGroundNeighbourStrip(dtNavMesh& mesh)
{
  unsigned short shared[] = {
    /*0*/0,0,0, /*1*/0,0,4, /*2*/10,0,4, /*3*/10,0,0,
    /*4*/0,0,8, /*5*/10,0,8,
    /*6*/20,0,8, /*7*/20,0,4,
    /*8*/30,0,8, /*9*/30,0,4
  };
  unsigned short polys[] = {
    0,1,2,3,  0xffff,1,0xffff,0xffff,  // steep: pocket on N
    1,4,5,2,  0xffff,2,0xffff,0,       // pocket: groundEast on E, steep on S
    2,5,6,7,  1,0xffff,3,0xffff,       // groundEast: pocket + dest
    7,6,8,9,  0xffff,2,0xffff,0xffff   // dest
  };
  unsigned short flags[] = {
    (unsigned short)(NAV_GROUND | NAV_STEEP_SLOPES),
    NAV_GROUND,
    NAV_GROUND,
    NAV_GROUND
  };
  unsigned char areas[] = {0,0,0,0};
  dtNavMeshCreateParams p{};
  p.verts = shared; p.vertCount = 10;
  p.polys = polys; p.polyFlags = flags; p.polyAreas = areas; p.polyCount = 4; p.nvp = 4;
  p.bmax[0] = 30; p.bmax[1] = 10; p.bmax[2] = 8;
  p.cs = 1; p.ch = 1; p.walkableHeight = 2; p.walkableRadius = .5f; p.walkableClimb = 1; p.buildBvTree = true;
  unsigned char* data = nullptr; int size = 0;
  if (!dtCreateNavMeshData(&p, &data, &size))
    return false;
  return dtStatusSucceed(mesh.init(data, size, DT_TILE_FREE_DATA));
}

// Pocket edge-neighbours only steep; a non-steep off-mesh exit reaches dest.
static bool CreateOffMeshExitStrip(dtNavMesh& mesh)
{
  unsigned short shared[] = {
    /*0*/0,0,0, /*1*/0,0,4, /*2*/10,0,4, /*3*/10,0,0,
    /*4*/0,0,8, /*5*/10,0,8,
    /*6*/20,0,4, /*7*/20,0,0,
    /*8*/30,0,4, /*9*/30,0,0
  };
  unsigned short polys[] = {
    0,1,2,3,  0xffff,1,0xffff,0xffff,  // steep: pocket on N (no east ground)
    1,4,5,2,  0xffff,0xffff,0xffff,0,  // pocket: steep only (edge)
    6,7,9,8,  0xffff,0xffff,0xffff,0xffff // dest: disconnected by edges
  };
  unsigned short flags[] = {
    (unsigned short)(NAV_GROUND | NAV_STEEP_SLOPES),
    NAV_GROUND,
    NAV_GROUND
  };
  unsigned char areas[] = {0,0,0};
  // Off-mesh from pocket interior to dest interior.
  float omVerts[] = {5.f, 0.f, 6.f,  25.f, 0.f, 2.f};
  float omRad[] = {0.5f};
  unsigned short omFlags[] = {NAV_GROUND};
  unsigned char omAreas[] = {0};
  unsigned char omDir[] = {DT_OFFMESH_CON_BIDIR};
  dtNavMeshCreateParams p{};
  p.verts = shared; p.vertCount = 10;
  p.polys = polys; p.polyFlags = flags; p.polyAreas = areas; p.polyCount = 3; p.nvp = 4;
  p.offMeshConVerts = omVerts; p.offMeshConRad = omRad; p.offMeshConFlags = omFlags;
  p.offMeshConAreas = omAreas; p.offMeshConDir = omDir; p.offMeshConCount = 1;
  p.bmax[0] = 30; p.bmax[1] = 10; p.bmax[2] = 8;
  p.cs = 1; p.ch = 1; p.walkableHeight = 2; p.walkableRadius = .5f; p.walkableClimb = 1; p.buildBvTree = true;
  unsigned char* data = nullptr; int size = 0;
  if (!dtCreateNavMeshData(&p, &data, &size))
    return false;
  return dtStatusSucceed(mesh.init(data, size, DT_TILE_FREE_DATA));
}

static Decision ChooseStart(dtNavMesh& mesh, dtNavMeshQuery& query, float const* startPoint,
                            bool swimming, dtQueryFilter const& searchFilter)
{
  Decision d;
  dtQueryFilter any; any.setIncludeFlags(NAV_GROUND | NAV_WATER); any.setExcludeFlags(0);
  dtQueryFilter nonSteep; nonSteep.setIncludeFlags(NAV_GROUND | NAV_WATER); nonSteep.setExcludeFlags(NAV_STEEP_SLOPES);
  float ext[] = {5,10,5}, closest[3];
  if (dtStatusFailed(query.findNearestPoly(startPoint, ext, &any, &d.startPoly, closest)) || !d.startPoly)
    return d;
  float const distToStart = dtVdist(closest, startPoint);
  unsigned short startFlags = 0;
  mesh.getPolyFlags(d.startPoly, &startFlags);
  if (!(startFlags & NAV_STEEP_SLOPES))
    return d;
  float nclosest[3]; dtPolyRef normal = 0;
  if (dtStatusFailed(query.findNearestPoly(startPoint, ext, &nonSteep, &normal, nclosest)) || !normal)
  {
    d.startOnSteep = true;
    return d;
  }
  float const distToNormal = dtVdist(nclosest, startPoint);
  if (distToNormal > distToStart + STEEP_START_TIE_DIST)
  {
    d.startOnSteep = true;
    return d;
  }
  if (HasUsableNonSteepNeighbour(mesh, normal, searchFilter) || swimming)
  {
    d.startPoly = normal;
    d.tied = true;
  }
  else
  {
    d.startOnSteep = true;
    d.rejected = true;
  }
  return d;
}

static void TestGroundNeighbour(dtQueryFilter const& filter)
{
  dtNavMesh mesh;
  assert(CreateGroundNeighbourStrip(mesh));
  dtNavMeshQuery query;
  assert(dtStatusSucceed(query.init(&mesh, 2048)));
  float startPoint[] = {5.f, 0.f, 4.f};
  Decision dry = ChooseStart(mesh, query, startPoint, false, filter);
  assert(dry.tied);
  assert(!dry.startOnSteep);
  assert(!dry.rejected);
  unsigned short pocketFlags = 0;
  mesh.getPolyFlags(dry.startPoly, &pocketFlags);
  assert(!(pocketFlags & NAV_STEEP_SLOPES));
  NeighbourHit hit = FindUsableNonSteepNeighbour(mesh, dry.startPoly, filter);
  assert(hit.found);
  assert(hit.type == DT_POLYTYPE_GROUND);
  puts("PASS ground neighbour: dry unit takes the C1 tie");
}

static void TestOffMeshExit(dtQueryFilter const& filter)
{
  dtNavMesh mesh;
  assert(CreateOffMeshExitStrip(mesh));
  dtNavMeshQuery query;
  assert(dtStatusSucceed(query.init(&mesh, 2048)));
  float startPoint[] = {5.f, 0.f, 4.f};
  Decision dry = ChooseStart(mesh, query, startPoint, false, filter);
  assert(dry.tied);
  assert(!dry.startOnSteep);
  assert(!dry.rejected);
  NeighbourHit hit = FindUsableNonSteepNeighbour(mesh, dry.startPoly, filter);
  assert(hit.found);
  assert(hit.type == DT_POLYTYPE_OFFMESH_CONNECTION);
  float endPoint[] = {25.f, 0.f, 2.f};
  float ext[] = {5,10,5}, eclosest[3];
  dtPolyRef endPoly = 0;
  assert(dtStatusSucceed(query.findNearestPoly(endPoint, ext, &filter, &endPoly, eclosest)) && endPoly);
  dtPolyRef path[MAX_PATH_LENGTH];
  int npath = 0;
  assert(dtStatusSucceed(query.findPath(dry.startPoly, endPoly, startPoint, endPoint, &filter, path, &npath, MAX_PATH_LENGTH)));
  assert(npath > 1);
  assert(path[npath - 1] == endPoly);
  puts("PASS off-mesh exit: dry unit takes the C1 tie via off-mesh neighbour");
}

static void TestRavanneDeadEnd(dtQueryFilter const& filter)
{
  dtNavMesh mesh;
  assert(CreateDeadEndStrip(mesh));
  dtNavMeshQuery query;
  assert(dtStatusSucceed(query.init(&mesh, 2048)));
  float startPoint[] = {5.f, 0.f, 4.f};
  float endPoint[] = {25.f, 0.f, 2.f};
  float ext[] = {5,10,5}, eclosest[3];
  dtPolyRef endPoly = 0;
  assert(dtStatusSucceed(query.findNearestPoly(endPoint, ext, &filter, &endPoly, eclosest)) && endPoly);

  Decision dry = ChooseStart(mesh, query, startPoint, false, filter);
  assert(dry.rejected);
  assert(dry.startOnSteep);
  assert(!dry.tied);
  unsigned short kept = 0;
  mesh.getPolyFlags(dry.startPoly, &kept);
  assert(kept & NAV_STEEP_SLOPES);

  dtPolyRef path[MAX_PATH_LENGTH];
  int npath = 0;
  assert(dtStatusSucceed(query.findPath(dry.startPoly, endPoly, startPoint, endPoint, &filter, path, &npath, MAX_PATH_LENGTH)));
  assert(npath > 1);
  assert(path[npath - 1] == endPoly);

  Decision swim = ChooseStart(mesh, query, startPoint, true, filter);
  assert(swim.tied);
  assert(!swim.startOnSteep);
  unsigned short pocketFlags = 0;
  mesh.getPolyFlags(swim.startPoly, &pocketFlags);
  assert(!(pocketFlags & NAV_STEEP_SLOPES));
  npath = 0;
  query.findPath(swim.startPoly, endPoly, startPoint, endPoint, &filter, path, &npath, MAX_PATH_LENGTH);
  assert(npath == 1);
  puts("PASS Ravanne dead-end: dry rejects tie and reaches end; swimmer keeps dead-end tie");
}

int main()
{
  dtQueryFilter filter;
  filter.setIncludeFlags(NAV_GROUND | NAV_WATER);
  filter.setExcludeFlags(NAV_STEEP_SLOPES);
  TestGroundNeighbour(filter);
  TestOffMeshExit(filter);
  TestRavanneDeadEnd(filter);
  puts("PASS SteepStartTieFixTest: ground neighbour, off-mesh exit, Ravanne dead-end");
  return 0;
}
'''

detour = ROOT / 'dep/recastnavigation/Detour'
with tempfile.TemporaryDirectory(prefix='steep-start-tie-') as temp:
    binary = Path(temp) / 'test'
    command = [
        'g++', '-std=c++17', '-O1', '-pthread',
        '-I' + str(detour / 'Include'), '-x', 'c++', '-',
    ] + [str(p) for p in sorted((detour / 'Source').glob('*.cpp'))] + ['-o', str(binary)]
    subprocess.run(command, input=cpp, text=True, check=True)
    subprocess.run([str(binary)], check=True)
