"""Offline proof using the production entrance-distance helper and real mmaps.

Requires the repository's built Detour library and installed instance mmaps.
This tests geometry/selection evidence, not a live instance transfer.
"""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def method(source, signature):
    first = source.index(signature)
    depth = 0
    for token in re.finditer(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|//[^\n]*|/\*[\s\S]*?\*/|[{}]', source[first:]):
        if token.group() == "{":
            depth += 1
        elif token.group() == "}":
            depth -= 1
            if not depth:
                return source[first:first + token.end()]
    raise AssertionError(signature)


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--data-dir", type=Path, default=ROOT / "data/mmaps")
parser.add_argument("--output", type=Path)
args = parser.parse_args()
fixture = json.loads((ROOT / "tests/fixtures/DeadPartyInstanceEntrances.json").read_text())
rows = fixture["entrances"]
samples = fixture.get("corpse_samples", [])
source = (ROOT / "modules/mod-playerbots/src/playerbot/strategy/actions/ReviveFromCorpseAction.cpp").read_text()
helper = method(source, "static float CorpseEntrancePathLength(")
ranking = method(source, "static std::pair<bool, float> CorpseEntranceRank(")
snap = method((ROOT / "src/game/Maps/PathFinder.cpp").read_text(), "dtPolyRef PathInfo::FindWalkPoly(")
detour = ROOT / "dep/recastnavigation/Detour"
library = ROOT / "build/dep/recastnavigation/Detour/libDetour.a"
assert library.is_file(), "Build the native Detour library before running this offline geometry proof"
cpp = r'''
#include "DetourNavMesh.h"
#include "DetourNavMeshQuery.h"
#include "TravelNavBuilder.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
using uint32=uint32_t;
#define ASSERT(x) assert(x)
constexpr unsigned short NAV_GROUND=1,NAV_WATER=8;
namespace uc_route_diag {template<class... T> void Note(T...) {}}
struct WorldLocation{uint32 mapId;float x,y,z;};
struct Corpse{uint32 map;float x,y,z;uint32 GetMapId()const{return map;}float GetPositionX()const{return x;}float GetPositionY()const{return y;}float GetPositionZ()const{return z;}};
struct PathInfo{static dtPolyRef FindWalkPoly(dtNavMeshQuery const*,float const*,dtQueryFilter const&,float*,float zSearchDist=10.0f);};
std::string folder;
namespace MMAP {
struct Mesh {
 dtNavMesh* mesh=nullptr;dtNavMeshQuery* query=nullptr;std::set<std::pair<int,int>> tiles;
 ~Mesh(){if(query)dtFreeNavMeshQuery(query);if(mesh)dtFreeNavMesh(mesh);}
};
struct Manager {
 std::map<uint32,std::unique_ptr<Mesh>> maps;
 bool loadMap(uint32 id,int x,int y){
  auto& item=maps[id];if(!item){
   char name[64];std::snprintf(name,sizeof(name),"/%03u.mmap",id);
   std::ifstream file(folder+name,std::ios::binary);dtNavMeshParams params{};
   if(!file.read(reinterpret_cast<char*>(&params),sizeof(params)))return false;
   item=std::make_unique<Mesh>();item->mesh=dtAllocNavMesh();assert(dtStatusSucceed(item->mesh->init(&params)));
  }
  if(item->tiles.count({x,y}))return true;
  char name[64];std::snprintf(name,sizeof(name),"/%03u%02i%02i.mmtile",id,y,x);
  std::ifstream file(folder+name,std::ios::binary);uint32 header[5]{};
  if(!file.read(reinterpret_cast<char*>(header),sizeof(header)))return false;
  assert(header[0]==0x4d4d4150&&header[1]==DT_NAVMESH_VERSION&&header[2]==6&&header[3]>0);
  auto* data=static_cast<unsigned char*>(dtAlloc(header[3],DT_ALLOC_PERM));
  assert(file.read(reinterpret_cast<char*>(data),header[3]));
  assert(dtStatusSucceed(item->mesh->addTile(data,header[3],DT_TILE_FREE_DATA,0,nullptr)));
  item->tiles.insert({x,y});return true;
 }
 dtNavMeshQuery const* GetNavMeshQuery(uint32 id){
  auto it=maps.find(id);if(it==maps.end()||!it->second)return nullptr;
  auto& item=*it->second;if(!item.query){item.query=dtAllocNavMeshQuery();assert(dtStatusSucceed(item.query->init(item.mesh,3072)));}
  return item.query;
 }
 dtNavMesh const* GetNavMesh(uint32 id){auto it=maps.find(id);return it==maps.end()||!it->second?nullptr:it->second->mesh;}
} manager;
struct MMapFactory{static Manager* createOrGetMMapManager(){return &manager;}};
}
'''
cpp += snap + "\n" + helper + "\n" + ranking
cpp += r'''
struct Row{uint32 id,map;float x,y,z;bool portal;};
int main(int argc,char** argv){assert(argc==3);folder=argv[1];std::ifstream input(argv[2]);std::vector<Row> rows;Row row{};
 while(input>>row.id>>row.map>>row.x>>row.y>>row.z>>row.portal)rows.push_back(row);
 for(auto const& body:rows){dtNavMeshQuery query;for(auto const& portal:rows)if(portal.portal&&portal.map==body.map){
  auto rank=CorpseEntranceRank({portal.map,portal.x,portal.y,portal.z},{body.map,body.x,body.y,body.z},query);
  if(query.getAttachedNavMesh()){
   dtQueryFilter graphFilter;TravelNav::MakeFilter(graphFilter);
   auto implicit=TravelNav::Build(&query,{portal.x,portal.y,portal.z},{body.x,body.y,body.z});
   auto explicitGraph=TravelNav::Build(&query,{portal.x,portal.y,portal.z},{body.x,body.y,body.z},5.0f,12,3.0f,&graphFilter);
   assert(implicit.complete==explicitGraph.complete&&implicit.length==explicitGraph.length);
  }
  std::cout<<body.map<<' '<<body.id<<' '<<portal.id<<' '<<(rank.first?-1.0f:rank.second)<<' '<<rank.second<<'\n';
 }}
}
'''
with tempfile.TemporaryDirectory(prefix="corpse-entrances-") as output:
    output = Path(output)
    (output / "test.cpp").write_text(cpp)
    (output / "rows.tsv").write_text("".join(f"{r['id']} {r['map']} {r['x']} {r['y']} {r['z']} 1\n" for r in rows) +
                                   "".join(f"{100000+r['entry']} {r['map']} {r['x']} {r['y']} {r['z']} 0\n" for r in samples) +
                                   # Synthetic absolute world position far off any floor, as for an unsupported transport/off-mesh corpse.
                                   "999999 189 1608.1 -318.919 10018.6714 0\n")
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-DDT_VIRTUAL_QUERYFILTER=1", "-pthread",
                    "-I" + str(detour / "Include"), "-I" + str(ROOT / "modules/mod-playerbots/src/playerbot"),
                    str(output / "test.cpp"), str(library), "-o", str(output / "test")], check=True)
    result = subprocess.check_output([str(output / "test"), str(args.data_dir.resolve()), str(output / "rows.tsv")], text=True)
    # Run the same production helper/ranking with no installed map files.
    missing = output / "missing-mmaps"
    missing.mkdir()
    missing_result = subprocess.check_output([str(output / "test"), str(missing), str(output / "rows.tsv")], text=True)

def parse(result):
    return [dict(zip(("map", "corpse_entrance", "portal", "path_length", "rank_distance"),
                     [int(a), int(b), int(c), float(d), float(e)]))
            for a, b, c, d, e in (line.split() for line in result.splitlines())]

def select(options):
    return min(options, key=lambda m: (m["path_length"] < 0, m["rank_distance"], m["portal"]))

matrix, missing_matrix = parse(result), parse(missing_result)
assert all(m['path_length'] < 0 for m in missing_matrix)
if args.output:
    args.output.write_text(json.dumps({"fixture": fixture["source"], "data_dir": str(args.data_dir.resolve()),
                                      "compiler": os.environ.get("CXX", "c++"), "matrix": matrix,
                                      "missing_mmaps_matrix": missing_matrix}, indent=2) + "\n")
assert len(matrix) == sum(sum(r['map'] == s['map'] for r in rows) for s in rows + samples) + 4
off_mesh = [m for m in matrix if m['corpse_entrance'] == 999999]
assert all(m['path_length'] < 0 for m in off_mesh)
assert select(off_mesh)['portal'] == 612
print('Synthetic off-mesh/transport world position: native Armory fallback selected')
for row in rows:
    options = [m for m in matrix if m["corpse_entrance"] == row["id"] and m["path_length"] >= 0]
    assert options, f"No verified landing path for {row['name']}"
    selected = select(options)
    # Multiple native portals can share the very same destination (Molten Core).
    same_landing = [r['id'] for r in rows if (r['map'],r['x'],r['y'],r['z']) == (row['map'],row['x'],row['y'],row['z'])]
    assert selected["portal"] == min(same_landing), (row["name"], selected)
    assert select([m for m in missing_matrix if m['corpse_entrance'] == row['id']])['portal'] == min(same_landing)
assert all(m["path_length"] < 0 for m in matrix if m["map"] == 189 and m["corpse_entrance"] < 100000 and m["portal"] != m["corpse_entrance"])
assert any(m["path_length"] < 0 for m in matrix if m["map"] == 429)
for row in samples:
    allowed = {r['id'] for r in rows if 'ghost_map' not in row or r['source_map'] == row['ghost_map']}
    options = [m for m in matrix if m["corpse_entrance"] == 100000 + row['entry'] and m['portal'] in allowed]
    assert options, f"No native entrance to corpse at {row['name']}"
    selected = select(options)
    if row.get('expect_fallback'):
        assert all(m['path_length'] < 0 for m in options), (row['name'], options)
    else:
        assert selected['path_length'] >= 0, f"No verified entrance path to corpse at {row['name']}"
    if 'expected_portal' in row:
        assert selected["portal"] == row['expected_portal'], (row['name'], selected)
    if 'expected_portal' in row:
        missing_selected = select([m for m in missing_matrix if m['corpse_entrance'] == 100000 + row['entry'] and m['portal'] in allowed])
        assert missing_selected['portal'] == row['expected_portal'], (row['name'], missing_selected)
    print(f"{row['name']}: selected {selected['portal']}, " +
          (f"fallback destination distance {selected['rank_distance']:.1f} yd" if selected['path_length'] < 0 else
           f"landing-to-corpse path {selected['path_length']:.1f} yd"))
print(f"Missing mmaps: all {len(missing_matrix)} pairs retain a ranked native fallback; expected wings preserved")
for map_id, name in ((189, "Scarlet Monastery"), (429, "Dire Maul"), (349, "Maraudon"), (409, "Molten Core")):
    tests = [m for m in matrix if m["map"] == map_id]
    print(f"{name}: {len(tests)} real-navmesh landing/corpse pairs; "
          f"{sum(m['path_length'] >= 0 for m in tests)} connected; "
          f"{sum(m['path_length'] < 0 for m in tests)} incomplete; correct selection at every sampled landing")
