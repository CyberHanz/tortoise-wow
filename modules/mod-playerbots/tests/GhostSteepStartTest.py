#!/usr/bin/env python3
"""Native Detour + extracted production pocket and surface-swim builder. No realm."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
source = (ROOT / 'src/game/Maps/PathFinder.cpp').read_text()
def method(signature):
    first = source.index(signature)
    depth = 0
    for token in re.finditer(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|//[^\n]*|/\*[\s\S]*?\*/|[{}]', source[first:]):
        if token.group() == '{': depth += 1
        elif token.group() == '}':
            depth -= 1
            if depth == 0: return source[first:first + token.end()]
    raise AssertionError(signature)
first = source.index('    // GHOST_STEEP_START_POCKET_20261120')
pocket = source[first:source.index('    // BOT_STEEP_SLOPES_C1_20261002: the search did not leave', first)]
swim = method('bool PathInfo::buildSurfaceSwimPath(')
cpp = r'''
#include "DetourNavMesh.h"
#include "DetourNavMeshBuilder.h"
#include "DetourNavMeshQuery.h"
#include "DetourCommon.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
using uint32=unsigned; using dtPolyArray=std::vector<dtPolyRef>;
#define VERTEX_SIZE 3
#define MAX_PATH_LENGTH 256
#define STEEP_START_TIE_DIST 1.0f
#define INVALID_POLYREF 0
#define NAV_GROUND 1
#define NAV_MAGMA 2
#define NAV_SLIME 4
#define NAV_WATER 8
#define NAV_STEEP_SLOPES 16
#define SMOOTH_PATH_STEP_SIZE 2.0f
#define MAX_POINT_PATH_LENGTH 256
#define MAP_LIQUID_TYPE_MAGMA 1
#define MAP_LIQUID_TYPE_SLIME 4
#define PATHFIND_NORMAL 1
#define PATHFIND_UNDERWATER 2
using PathType=int;
struct Vector3 {
 float x,y,z; Vector3(float x=0,float y=0,float z=0):x(x),y(y),z(z){}
 Vector3 operator-(Vector3 const& p) const{return {x-p.x,y-p.y,z-p.z};}
 Vector3 operator+(Vector3 const& p) const{return {x+p.x,y+p.y,z+p.z};}
 Vector3 operator*(float t) const{return {x*t,y*t,z*t};}
 float length()const{return std::sqrt(squaredLength());}
 float squaredLength() const{return x*x+y*y+z*z;}
};
using PointsArray=std::vector<Vector3>;
struct GridMapLiquidData{float level;unsigned type_flags=0;};
struct TerrainInfo {
 bool water=true, hazard=false; float level=9;
 float Floor(float y) const{return std::max(0.0f,std::min(6.0f,1.5f*(y-10)));}
 bool IsSwimmable(float, float y, float z, float radius=1.5f, GridMapLiquidData* data=nullptr) const {
  if(data){data->level=level;data->type_flags=hazard?MAP_LIQUID_TYPE_MAGMA:0;}
  return water && level-Floor(y)>radius && z>=Floor(y) && z<level;
 }
};
struct Map{bool blocked=false; bool FindCollisionModel(float,float,float,float,float,float) const{return blocked;}};
struct Unit{
 TerrainInfo terrain; Map map; bool swim=true;
 bool IsInWater()const{return terrain.water && terrain.level>7;}
 bool CanSwim()const{return swim;} TerrainInfo const* GetTerrain()const{return &terrain;}
 Map* GetMap(){return &map;}
};
struct PathInfo{
 Unit* m_sourceUnit; dtNavMesh* m_navMesh; dtNavMeshQuery* m_navMeshQuery; dtQueryFilter m_filter;
 uint32 m_polyLength=0; dtPolyRef m_pathPolyRefs[MAX_PATH_LENGTH]{}; PointsArray m_pathPoints; PathType m_type=0;
 bool active=true; bool noSteepSlopes()const{return active;}
 bool m_smoothPathStalled=false;uint32 m_pointPathLimit=MAX_POINT_PATH_LENGTH;
 dtStatus findSmoothPath(const float* a,const float* b,const dtPolyRef* refs,uint32 count,float* out,int* n,uint32 limit)
 {return m_navMeshQuery->findStraightPath(a,b,refs,count,out,nullptr,nullptr,n,limit);}
 dtPolyRef getPolyByLocation(const float* point,float* distance,uint32,unsigned short exclude){
  dtQueryFilter f=m_filter;f.setExcludeFlags(exclude);float ex[]={5,10,5},near[3];dtPolyRef ref=0;
  m_navMeshQuery->findNearestPoly(point,ex,&f,&ref,near);*distance=dtVdist(point,near);return ref;
 }
 void clear(){m_polyLength=0;m_pathPoints.clear();}
 void setActualEndPosition(Vector3 const&){}
 bool swimLineCutsTerrain(Vector3 const& a,Vector3 const& b)const{
  for(int i=0;i<=32;++i){float t=float(i)/32;float y=a.y+t*(b.y-a.y),z=a.z+t*(b.z-a.z);if(z<m_sourceUnit->terrain.Floor(y))return true;}
  return false;
 }
 bool buildSurfaceSwimPath(Vector3 const&,Vector3 const&);
 bool Test(unsigned short middleFlags, bool water, bool blocked, unsigned short extraExclude=0, bool enabled=true, bool liquidHazard=false, bool shallow=false){
  unsigned short vertices[]={0,0,0,0,0,10,10,0,0,10,0,10,14,6,0,14,6,10,24,6,0,24,6,10};
  unsigned short polygons[]={0,1,3,2,0xffff,0xffff,1,0xffff, 2,3,5,4,0,0xffff,2,0xffff, 4,5,7,6,1,0xffff,0xffff,0xffff};
  unsigned short flags[]={1,middleFlags,1};unsigned char areas[]={0,0,0};
  dtNavMeshCreateParams p{};p.verts=vertices;p.vertCount=8;p.polys=polygons;p.polyFlags=flags;p.polyAreas=areas;p.polyCount=3;p.nvp=4;
  p.bmax[0]=24;p.bmax[1]=10;p.bmax[2]=10;p.cs=1;p.ch=1;p.walkableHeight=2;p.walkableRadius=.5f;p.walkableClimb=1;p.buildBvTree=true;
  unsigned char* data=nullptr;int size=0;assert(dtCreateNavMeshData(&p,&data,&size));
  dtNavMesh mesh;assert(dtStatusSucceed(mesh.init(data,size,DT_TILE_FREE_DATA)));dtNavMeshQuery query;query.init(&mesh,3072);
  m_navMesh=&mesh;m_navMeshQuery=&query;Unit unit;unit.terrain.water=water;unit.map.blocked=blocked;m_sourceUnit=&unit;active=enabled;unit.terrain.hazard=liquidHazard;if(shallow)unit.terrain.level=7.5f;
  m_filter.setIncludeFlags(NAV_GROUND|NAV_WATER);m_filter.setExcludeFlags(NAV_STEEP_SLOPES|extraExclude);
  Vector3 const startPos(5,9.5f,7);float startPoint[]={9.5f,7,5},endPoint[]={20,6,5},ext[]={.1f,10,.1f},closest[3];
  dtPolyRef startPoly=0,endPoly=0;query.findNearestPoly(startPoint,ext,&m_filter,&startPoly,closest);float distToStartPoly=dtVdist(startPoint,closest);
  query.findNearestPoly(endPoint,ext,&m_filter,&endPoly,closest);assert(startPoly&&endPoly);
  m_polyLength=0;query.findPath(startPoly,endPoly,startPoint,endPoint,&m_filter,m_pathPolyRefs,(int*)&m_polyLength,MAX_PATH_LENGTH);assert(m_polyLength==1);
  bool startOnSteep=false;
POCKET
  bool recovered=m_pathPolyRefs[m_polyLength-1]==endPoly;
  if(recovered){
   assert(!pocketSwimPrefix.empty());assert(!startOnSteep);
   for(unsigned i=0;i<m_polyLength;++i){unsigned short f=0;mesh.getPolyFlags(m_pathPolyRefs[i],&f);assert((f&m_filter.getIncludeFlags())&&!(f&m_filter.getExcludeFlags()));}
   assert(pocketStartPoint[0]>=14); // entry lies inside the allowed polygon
  }
  return recovered;
 }
};
SWIM
int main(){
 PathInfo p;
 assert(!p.Test(NAV_GROUND|NAV_STEEP_SLOPES,false,false)); // living/dry slope barrier
 assert(!p.Test(NAV_MAGMA|NAV_STEEP_SLOPES,true,false));
 assert(!p.Test(NAV_SLIME|NAV_STEEP_SLOPES,true,false));
 assert(!p.Test(NAV_GROUND|NAV_MAGMA|NAV_STEEP_SLOPES,true,false));
 assert(!p.Test(NAV_GROUND|NAV_STEEP_SLOPES|32,true,false,32));
 assert(!p.Test(NAV_GROUND|NAV_STEEP_SLOPES,true,false,NAV_WATER)); // water explicitly excluded
 assert(!p.Test(NAV_GROUND|NAV_STEEP_SLOPES,true,true)); // solid model blocks swim entry
 assert(!p.Test(NAV_GROUND|NAV_STEEP_SLOPES,true,false,0,false)); // feature gate
 assert(!p.Test(NAV_GROUND|NAV_STEEP_SLOPES,true,false,0,true,true)); // magma liquid along connector
 assert(!p.Test(NAV_GROUND|NAV_STEEP_SLOPES,true,false,0,true,false,true)); // cannot climb dry slope out of shallow water
 assert(p.Test(NAV_GROUND|NAV_STEEP_SLOPES,true,false)); // submerged slope is crossed by native water path, never corridor
 puts("PASS GhostSteepStartTest: dry slopes, magma/slime, extra excludes, collision, feature gate, allowed swim corridor");
}
'''.replace('POCKET', pocket).replace('SWIM', swim)
detour = ROOT / 'dep/recastnavigation/Detour'
with tempfile.TemporaryDirectory(prefix='ghost-steep-') as temp:
    binary=Path(temp)/'test'
    command=['g++','-std=c++17','-O1','-pthread','-I'+str(detour/'Include'),'-x','c++','-']+[str(p) for p in sorted((detour/'Source').glob('*.cpp'))]+['-o',str(binary)]
    subprocess.run(command,input=cpp,text=True,check=True)
    subprocess.run([str(binary)],check=True)
