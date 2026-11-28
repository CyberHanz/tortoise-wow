
#include "playerbot/playerbot.h"
#include "playerbot/DisableProfessions.h" // DISABLE_PROFESSIONS_20261104
#include "TrainerAction.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/values/BudgetValues.h"

#include <atomic>
#include <ctime>
#include <iomanip>
#include <mutex>

using namespace ai;

namespace
{
    char const* const TRAINER_SPELL_LOG = "bot_trainer_spells.csv";
    std::atomic<uint64> s_trainerSpellTxn(1);

    std::string TrainerSpellLogPath()
    {
        std::string dir = sConfig.GetStringDefault("LogsDir");
        if (!dir.empty() && dir[dir.size() - 1] != '/' && dir[dir.size() - 1] != '\\')
            dir.push_back('/');
        return dir + TRAINER_SPELL_LOG;
    }

    std::string CsvQuote(char const* text)
    {
        std::string out;
        out.push_back('"');
        if (text)
        {
            for (char const* p = text; *p; ++p)
            {
                if (*p == '"')
                    out.append("\"\"");
                else if (*p != '\n' && *p != '\r')
                    out.push_back(*p);
            }
        }
        out.push_back('"');
        return out;
    }

    void EnsureTrainerSpellHeader()
    {
        static std::once_flag once;
        std::call_once(once, []
        {
            bool empty = true;
            if (FILE* probe = fopen(TrainerSpellLogPath().c_str(), "rb"))
            {
                if (fseek(probe, 0, SEEK_END) == 0)
                    empty = ftell(probe) <= 0;
                fclose(probe);
            }

            if (empty)
            {
                sPlayerbotAIConfig.log(TRAINER_SPELL_LOG,
                    "timestamp,origin,transactionId,botGuid,botName,level,learnedSpell,teachingSpell,"
                    "trainerGuid,trainerName,map,botX,botY,botZ,trainerX,trainerY,trainerZ,trainerMap,"
                    "distance,paidCopper,knownAfter");
            }
        });
    }

    // One row per learnSpell that actually ran. paidCopper is the single
    // ModifyMoney of this Learn() call and is written on the first row only.
    void LogTrainerSpellLearn(Player* bot, PlayerbotAI* ai, uint32 learnedSpell, uint32 teachingSpell,
        ObjectGuid trainerGuid, uint64 transactionId, uint32 paidCopper, bool knownAfter)
    {
        EnsureTrainerSpellHeader();

        std::string trainerName;
        uint32 trainerMap = 0;
        float trainerX = 0.f;
        float trainerY = 0.f;
        float trainerZ = 0.f;
        float distance = -1.f;
        bool haveTrainer = false;

        if (Creature* creature = ai->GetCreature(trainerGuid))
        {
            haveTrainer = true;
            trainerName = creature->GetName() ? creature->GetName() : "";
            trainerMap = creature->GetMapId();
            trainerX = creature->GetPositionX();
            trainerY = creature->GetPositionY();
            trainerZ = creature->GetPositionZ();
            if (creature->GetMapId() == bot->GetMapId())
                distance = bot->GetDistance3dToCenter(creature);
        }

        time_t now = time(nullptr);
        tm parts;
#ifdef _WIN32
        localtime_s(&parts, &now);
#else
        localtime_r(&now, &parts);
#endif
        char timestamp[20];
        strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", &parts);

        std::ostringstream out;
        out << timestamp << ",TRAINER,"
            << transactionId << ','
            << bot->GetGUIDLow() << ','
            << CsvQuote(bot->GetName()) << ','
            << uint32(bot->GetLevel()) << ','
            << learnedSpell << ','
            << teachingSpell << ','
            << trainerGuid.GetRawValue() << ','
            << CsvQuote(trainerName.c_str()) << ','
            << bot->GetMapId() << ','
            << std::fixed << std::setprecision(2)
            << bot->GetPositionX() << ','
            << bot->GetPositionY() << ','
            << bot->GetPositionZ() << ',';

        if (haveTrainer)
            out << trainerX << ',' << trainerY << ',' << trainerZ << ',' << trainerMap << ',';
        else
            out << ",,,,";

        if (distance >= 0.f)
            out << distance;
        else
            out << -1;

        out << ',' << paidCopper << ',' << (knownAfter ? 1 : 0);

        sPlayerbotAIConfig.log(TRAINER_SPELL_LOG, out.str().c_str());
    }
}

void TrainerAction::Learn(uint32 cost, ObjectGuid trainerGuid, uint32 spellId, TrainerSpell const* tSpell, std::ostringstream& msg)
{
    SpellEntry const* proto = tSpell ? sServerFacade.LookupSpellInfo(tSpell->spell) : nullptr;
    if (!proto)
        return;
    uint32 paidCopper = 0;
    if (sPlayerbotAIConfig.autoTrainSpells != "free" &&  !ai->HasCheat(BotCheatMask::gold))
    {
        if (AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::spells) < cost)
        {
            msg << " - too expensive";
            return;
        }

        bot->ModifyMoney(-int32(cost));
        paidCopper = cost;
    }

    uint64 transactionId = 0;
    bool paidLogged = false;
    auto noteLearned = [&](uint32 learnedSpellId)
    {
        if (transactionId == 0)
            transactionId = s_trainerSpellTxn.fetch_add(1);
        uint32 rowPaid = 0;
        if (!paidLogged)
        {
            rowPaid = paidCopper;
            paidLogged = true;
        }
        bool const knownAfter = bot->HasSpell(learnedSpellId);
        LogTrainerSpellLearn(bot, ai, learnedSpellId, proto->Id, trainerGuid, transactionId, rowPaid,
            knownAfter);
        if (knownAfter)
            ++learnedCount; // FACILITY_VISIT_20261030
    };

#ifdef MANGOSBOT_ZERO
    if (tSpell->learnedSpell)
    {
        // old code
        // bot->learnSpell(tSpell->learnedSpell, false);
        bool learned = false;
        for (int j = 0; j < 3; ++j)
        {
            if (proto->Effect[j] == SPELL_EFFECT_LEARN_SPELL)
            {
                uint32 learnedSpell = proto->EffectTriggerSpell[j];
                if (learnedSpell && sServerFacade.LookupSpellInfo(learnedSpell))
                {
                    bot->learnSpell(learnedSpell, false);
                    noteLearned(learnedSpell);
                    learned = true;
                }
            }
        }
        if (!learned && tSpell->learnedSpell && sServerFacade.LookupSpellInfo(tSpell->learnedSpell))
        {
            bot->learnSpell(tSpell->learnedSpell, false);
            noteLearned(tSpell->learnedSpell);
        }
    }
    else
        ai->CastSpell(tSpell->spell, bot);
#else
    // From NPCHandler
    bot->GetSession()->SendPlaySpellVisual(trainerGuid, 0xB3);   // visual effect on trainer

    WorldPacket data(SMSG_PLAY_SPELL_IMPACT, 8 + 4);             // visual effect on player
    data << bot->GetObjectGuid();
    data << uint32(0x016A);                                      // index from SpellVisualKit.dbc
    bot->GetSession()->SendPacket(data);

    if (tSpell->IsCastable())
    {
        bot->CastSpell(bot, tSpell->spell, TRIGGERED_OLD_TRIGGERED);
        ++learnedCount; // FACILITY_VISIT_20261030
    }
    else
    {
        bot->learnSpell(spellId, false);
        noteLearned(spellId);
    }
#endif

    sPlayerbotAIConfig.logEvent(ai, "TrainerAction", proto->SpellName[0], std::to_string(proto->Id));

    msg << " - learned";
}

bool TrainerAction::Iterate(Player* requester, Creature* creature, TrainerSpellAction action, SpellIds& spells)
{
    bool hasHeader = false;    
    bool hasTrainable = false;

    TrainerSpellData const* cSpells = creature->GetTrainerSpells();
    TrainerSpellData const* tSpells = creature->GetTrainerTemplateSpells();
    float fDiscountMod =  bot->GetReputationPriceDiscount(creature);
    uint32 totalCost = 0;

    // DISABLE_PROFESSIONS_20261104: profession spells are neither listed nor learned;
    // weapon masters (same trainer type) keep teaching weapon skills.
    bool const skipProfessionSpells = creature->GetCreatureInfo()->TrainerType == TRAINER_TYPE_TRADESKILLS && disable_professions::Active(ai);

    TrainerSpellMap trainer_spells;
    if (cSpells)
        trainer_spells.insert(cSpells->spellList.begin(), cSpells->spellList.end());
    if (tSpells)
        trainer_spells.insert(tSpells->spellList.begin(), tSpells->spellList.end());

    for (TrainerSpellMap::const_iterator itr =  trainer_spells.begin(); itr !=  trainer_spells.end(); ++itr)
    {
        TrainerSpell const* tSpell = &itr->second;

        if (!tSpell)
            continue;

        uint32 reqLevel = 0;

        reqLevel = tSpell->isProvidedReqLevel ? tSpell->reqLevel : std::max(reqLevel, tSpell->reqLevel);
        TrainerSpellState state = bot->GetTrainerSpellState(tSpell, reqLevel);
        if (state != TRAINER_SPELL_GREEN)
            continue;

        if (skipProfessionSpells && disable_professions::IsProfessionTrainerSpell(tSpell)) // DISABLE_PROFESSIONS_20261104
            continue;

        uint32 spellId = tSpell->spell;
        const SpellEntry *const pSpellInfo =  sServerFacade.LookupSpellInfo(spellId);
        if (!pSpellInfo)
            continue;

#ifdef MANGOSBOT_ZERO
        if (tSpell->learnedSpell)
        {
            bool learned = true;
            if (bot->HasSpell(tSpell->learnedSpell))
            {
                learned = false;
            }
            else
            {
                for (int j = 0; j < 3; ++j)
                {
                    if (pSpellInfo->Effect[j] == SPELL_EFFECT_LEARN_SPELL)
                    {
                        learned = false;
                        uint32 learnedSpell = pSpellInfo->EffectTriggerSpell[j];

                        if (!bot->HasSpell(learnedSpell))
                        {
                            learned = true;
                            hasTrainable = true;
                            break;
                        }
                    }
                }
            }

            if (!learned)
                continue;
        }
#else
        if (!tSpell->learnedSpell.empty())
        {
            bool anySpellLearned = false;
            for (auto& learnedSpell : tSpell->learnedSpell)
            {
                bool learned = true;
                if (bot->HasSpell(learnedSpell))
                {
                    learned = false;
                }
                else
                {
                    for (int j = 0; j < 3; ++j)
                    {
                        if (pSpellInfo->Effect[j] == SPELL_EFFECT_LEARN_SPELL)
                        {
                            learned = false;
                            uint32 learnedSpell = pSpellInfo->EffectTriggerSpell[j];

                            if (!bot->HasSpell(learnedSpell))
                            {
                                learned = true;
                                hasTrainable = true;
                                break;
                            }
                        }
                    }
                }
                if (learned)
                    anySpellLearned = true;
            }
            if (!anySpellLearned)
                continue;
        }
#endif

        if (!spells.empty() && spells.find(tSpell->spell) == spells.end())
            continue;

        uint32 cost = uint32(floor(tSpell->spellCost *  fDiscountMod));
        totalCost += cost;

        std::ostringstream out;
        out << chat->formatSpell(pSpellInfo) << chat->formatMoney(cost);

        if (action)
            (this->*action)(cost, creature->GetObjectGuid(), itr->first, tSpell, out);

        if (!hasHeader)
        {
            TellHeader(requester, creature);
            hasHeader = true;
        }
        ai->TellPlayer(requester, out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
    }

    if(hasHeader)
        TellFooter(requester, totalCost);
    else if (!ai->GetMaster() || sServerFacade.GetDistance2d(bot, ai->GetMaster()) < sPlayerbotAIConfig.reactDistance || ai->HasStrategy("debug", BotState::BOT_STATE_NON_COMBAT))
        ai->TellPlayerNoFacing(requester, "No spells can be learned from this trainer");

    return hasTrainable;
}

bool TrainerAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::string text = event.getParam();
    Creature* creature = nullptr;

    if (event.getSource() == "rpg action")
    {
        ObjectGuid guid = event.getObject();
        creature = ai->GetCreature(guid);
    }
    else
    {
        if (requester)
            creature = ai->GetCreature(requester->GetSelectionGuid());
        else
            return false;
    }

#ifdef MANGOS
    if (!creature || !creature->IsTrainer())
#endif
#ifdef CMANGOS
    if (!creature || !creature->isTrainer())
#endif
        return false;       
            
    if (!creature->IsTrainerOf(bot, false))
    {
        if (!ai->GetMaster() || sServerFacade.GetDistance2d(bot, ai->GetMaster()) < sPlayerbotAIConfig.reactDistance || ai->HasStrategy("debug", BotState::BOT_STATE_NON_COMBAT))
            ai->TellPlayerNoFacing(requester, "This trainer cannot teach me");
        return false;
    }

    // check present spell in trainer spell list
    TrainerSpellData const* cSpells = creature->GetTrainerSpells();
    TrainerSpellData const* tSpells = creature->GetTrainerTemplateSpells();
    if (!cSpells && !tSpells)
    {
        if (!ai->GetMaster() || sServerFacade.GetDistance2d(bot, ai->GetMaster()) < sPlayerbotAIConfig.reactDistance || ai->HasStrategy("debug", BotState::BOT_STATE_NON_COMBAT))
            ai->TellPlayerNoFacing(requester, "No spells can be learned from this trainer");
        return false;
    }

    uint32 spell = chat->parseSpell(text);
    SpellIds spells;
    if (spell)
        spells.insert(spell);

    learnedCount = 0; // FACILITY_VISIT_20261030

    if (text.find("learn") != std::string::npos || sRandomPlayerbotMgr.IsFreeBot(bot) || (sPlayerbotAIConfig.autoTrainSpells != "no" && (creature->GetCreatureInfo()->TrainerType != TRAINER_TYPE_TRADESKILLS || !ai->HasActivePlayerMaster()))) //Todo rewrite to only exclude start primary profession skills and make config dependent.
    {
        if(Iterate(requester, creature, &TrainerAction::Learn, spells))
            context->ClearValues("item usage"); //Bot might be able to use new items.

        // FACILITY_VISIT_20261030: learning was asked for; success only when a
        // spell was really learned (was: always true, also after "too
        // expensive" or an empty list).
        return learnedCount > 0;
    }
    else
        Iterate(requester, creature, NULL, spells);

    // Listing only (a player asked what can be learned): unchanged.
    return true;
}

void TrainerAction::TellHeader(Player* requester, Creature* creature)
{
    std::ostringstream out; out << "--- Can learn from " << creature->GetName() << " ---";
    ai->TellPlayer(requester, out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
}

void TrainerAction::TellFooter(Player* requester, uint32 totalCost)
{
    if (totalCost)
    {
        std::ostringstream out; out << "Total cost: " << chat->formatMoney(totalCost);
        ai->TellPlayer(requester, out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
    }
}
