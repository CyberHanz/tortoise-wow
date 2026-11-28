// Native boundary fragments with deterministic dependencies, not live gameplay.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
using uint32 = std::uint32_t;
static void require(bool v) { if (!v) std::abort(); }

struct Vector3 { float x, y, z; Vector3(float a, float b, float c) : x(a), y(b), z(c) {} };
struct PathOwner { int calls = 0; void GetSafePosition(float& x, float& y, float& z, void*) { ++calls; x=1; y=2; z=3; } };
enum { PATHFIND_NORMAL = 1, PATHFIND_NOPATH = 8 };
struct PathInfo {
    PathOwner* m_sourceUnit = nullptr;
    void* m_transport = nullptr;
    int m_type = PATHFIND_NORMAL;
    std::vector<int> m_pathPoints{1,2};
    int pathCalls = 0;
    bool calculate(float,float,float,bool,bool);
    bool calculate(Vector3 const&,Vector3,bool,bool);
};
#include "ForkPathFloat.inc"
#include "ForkPathVectorPrefix.inc"
    ++pathCalls; // Stand-in for the unchanged native path solver after the guard.
    return true;
}

enum ToChannel { TO_WORLD };
struct PlayerbotAI {};
struct { bool enableBroadcasts = true; } sPlayerbotAIConfig;
struct BroadcastHelper {
    static bool BroadcastToChannelWithGlobalChance(PlayerbotAI*,std::string,std::list<std::pair<ToChannel,uint32>>);
};
static int sends = 0;
#include "ForkBroadcastPrefix.inc"
    ++sends; // Gate test only; channel routing itself is not mocked as verified.
    return true;
}

enum { ALIVE=0, DEAD=1 };
struct Pet { int state = ALIVE; };
struct Bot {
    Pet* pet = nullptr;
    uint32 summonGuid = 0;
    Pet* GetPet() { return pet; }
    uint32 GetGUIDLow() { return 34; }
    uint32 GetPetGuid() { return pet ? 7 : summonGuid; }
};
struct CharacterPetCache { uint32 curhealth = 0; };
struct {
    CharacterPetCache* pet = nullptr;
    CharacterPetCache* GetCharacterPetByOwner(uint32) { return pet; }
} sCharacterDatabaseCache;
struct Facade { int GetDeathState(Pet* pet) { return pet->state; } } facade;
#define sServerFacade facade
struct PetIsDeadValue {
    Bot* bot;
    bool Calculate();
};
#include "ForkPetDead.inc"

using ObjectGuid = int;
enum { BATTLEGROUND_AB = 1 };
namespace WorldTimer {
uint32 getMSTime() { return 10000; }
uint32 getMSTimeDiff(uint32 before, uint32 after) { return after - before; }
}
struct { void outInfo(char const*, ...) {} } sLog;
struct GameObject { int map; float distance; uint32 entry = 0; uint32 GetEntry() const { return entry; } };
struct BannerAI {
    std::map<int,GameObject> objects;
    GameObject* GetGameObject(int id) { auto i=objects.find(id); return i==objects.end()?nullptr:&i->second; }
};
struct BannerBot {
    bool IsWithinDistInMap(GameObject* go,float dist) { return go->map==1 && go->distance<=dist; }
    uint32 GetGUIDLow() const { return 7; }
    char const* GetName() const { return "banner-bot"; }
};
struct Context {
    std::list<ObjectGuid> ids;
    template<class T> T* GetValue(const char* name) {
        require(std::string(name)=="nearest game objects no los"); return &ids;
    }
};
static constexpr float INTERACTION_DISTANCE=5.0f;
static std::list<ObjectGuid> candidates(Context* context,BannerAI* ai,BannerBot* bot) {
    std::list<ObjectGuid> closeObjects;
    // The native block classifies banners and logs AB state. Neither may
    // change which objects inside INTERACTION_DISTANCE are kept.
    std::vector<uint32> vFlagIds{99};
    int bgType = BATTLEGROUND_AB;
#include "ForkBannerCandidates.inc"
    return closeObjects;
}

int main() {
    PathInfo path;
    require(!path.calculate(4,5,6,false,false));
    require(path.m_pathPoints.empty() && path.m_type==PATHFIND_NOPATH && path.pathCalls==0);
    path.m_pathPoints={9}; path.m_type=PATHFIND_NORMAL;
    require(!path.calculate(Vector3(1,2,3),Vector3(4,5,6),true,true));
    require(path.m_pathPoints.empty() && path.m_type==PATHFIND_NOPATH && path.pathCalls==0);
    PathOwner owner; path.m_sourceUnit=&owner;
    require(path.calculate(4,5,6,true,true) && path.pathCalls==1 && owner.calls==1);

    sPlayerbotAIConfig.enableBroadcasts=false;
    require(!BroadcastHelper::BroadcastToChannelWithGlobalChance(nullptr,"hello",{}) && sends==0);
    sPlayerbotAIConfig.enableBroadcasts=true;
    require(!BroadcastHelper::BroadcastToChannelWithGlobalChance(nullptr,"",{}) && sends==0);
    require(BroadcastHelper::BroadcastToChannelWithGlobalChance(nullptr,"hello",{}) && sends==1);

    Bot bot; Pet pet; PetIsDeadValue value{&bot};
    CharacterPetCache stored;
    require(!value.Calculate());
    stored.curhealth = 323;
    sCharacterDatabaseCache.pet = &stored;
    require(!value.Calculate());
    stored.curhealth = 0;
    require(value.Calculate());
    bot.pet=&pet; require(!value.Calculate());
    pet.state=DEAD; require(value.Calculate());
    pet.state=ALIVE; require(!value.Calculate());
    bot.pet=nullptr; require(value.Calculate());
    bot.summonGuid=9; require(!value.Calculate());
    bot.summonGuid=0; sCharacterDatabaseCache.pet=nullptr;
    require(!value.Calculate());

    Context context{{1,2,3,4,99}};
    // Guid 3 is a banner entry but 0.1 yd past interaction range.
    BannerAI ai{{{1,{1,1.5f}},{2,{1,5.0f}},{3,{1,5.1f,99}},{4,{2,1.0f}}}};
    BannerBot player;
    require(candidates(&context,&ai,&player)==std::list<int>({1,2}));
    std::cout << "Fork boundary regressions passed\n";
}
