"""Exercise the production SQL on fixtures and check native success wiring."""

from pathlib import Path
import re
import sqlite3
import unittest


ROOT = Path(__file__).resolve().parents[3]
BOT = ROOT / "modules/mod-playerbots/src/playerbot/strategy"


def source(path):
    return path.read_text(encoding="utf-8")


def sql_statement(path, start, end):
    body = source(path).split(start, 1)[1].split(end, 1)[0]
    return "".join(re.findall(r'"([^"]+)"', body))


class GuildPetitionDuplicateFixTest(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.executescript("""
            CREATE TABLE petition (petitionguid INTEGER PRIMARY KEY,
                                   charterguid INTEGER, ownerguid INTEGER);
            CREATE TABLE petition_sign (ownerguid INTEGER, petitionguid INTEGER,
                                        playerguid INTEGER, player_account INTEGER,
                                        PRIMARY KEY (petitionguid, playerguid));
            INSERT INTO petition VALUES (420, 8001, 41545), (421, 8002, 44704);
        """)
        self.offer = sql_statement(
            BOT / "actions/GuildCreateActions.cpp", "auto result = CharacterDatabase.PQuery(",
            "player->GetSession()->GetAccountId(), guid.GetCounter()",
        )
        self.count = sql_statement(
            BOT / "values/GuildValues.cpp", "uint8 PetitionSignsValue::Calculate()", "charter->GetEnchantmentId",
        )
        # The inventory qualifier appears before the SQL in the value.
        self.count = "SELECT " + self.count.split("SELECT ", 1)[1]

    def test_first_and_repeated_signature(self):
        self.assertEqual(self.db.execute(self.offer % (1596, 44704, 420, 8001, 41545)).fetchone(), (0, 0))
        self.db.execute("INSERT INTO petition_sign VALUES (41545, 420, 44704, 1596)")
        for account, signer in ((1596, 44704), (1596, 44705), (2000, 44704)):
            self.assertEqual(self.db.execute(self.offer % (account, signer, 420, 8001, 41545)).fetchone(), (1, 1))
        self.assertEqual(self.db.execute(self.count % (420, 8001, 41545)).fetchone(), (1,))
        self.assertIsNone(self.db.execute(self.offer % (1596, 44704, 420, 8002, 41545)).fetchone())
        self.assertIsNone(self.db.execute(self.offer % (1596, 44704, 420, 8001, 44704)).fetchone())

    def test_replacement_only_deletes_the_original_signature(self):
        self.db.executescript("""
            INSERT INTO petition_sign VALUES (41545, 420, 44704, 1596),
                (41545, 420, 44705, 2000), (44704, 421, 44706, 2001);
        """)
        delete = sql_statement(
            ROOT / "src/game/Guild/GuildMgr.cpp", "void PetitionSignature::DeleteFromDB()", "m_petition->GetId()",
        )
        self.db.execute(delete % (420, 44704))
        self.assertEqual(self.db.execute("SELECT petitionguid, playerguid FROM petition_sign ORDER BY 1, 2").fetchall(),
                         [(420, 44705), (421, 44706)])
        self.db.execute("INSERT INTO petition_sign VALUES (41545, 420, 44704, 1596)")

    def test_chat_requires_native_success_and_opt_in(self):
        sign = source(BOT / "actions/PetitionSignAction.cpp")
        self.assertRegex(sign, r"if \(!bot->GetSession\(\)->TrySignPetition\(petitionGuid, inviter\)\)\s*"
                               r"return false;\s*if \(sPlayerbotAIConfig.inviteChat\)\s*bot->Say\(")
        native = source(ROOT / "src/game/Handlers/PetitionsHandler.cpp")
        self.assertIn("TrySignPetition(itemGuid);", native)
        native = native.split("bool WorldSession::TrySignPetition", 1)[1].split("void WorldSession::HandlePetitionDeclineOpcode", 1)[0]
        self.assertRegex(native, r"GetSignatureForPlayer\(_player\)\)[\s\S]*?return false;")
        self.assertEqual(native.count("return true;"), 1)
        self.assertRegex(native, r"if \(petition->AddNewSignature\(_player\)\)[\s\S]*?PETITION_SIGN_OK[\s\S]*?return true;")

    def test_disabled_autonomous_routes_stop_before_side_effects(self):
        actions = source(BOT / "actions/GuildCreateActions.cpp")
        for action in ("BuyPetitionAction", "PetitionOfferAction", "PetitionOfferNearbyAction", "PetitionTurnInAction"):
            with self.subTest(action=action):
                body = actions.split(f"bool {action}::Execute(Event& event)", 1)[1]
                self.assertRegex(body, r'^\s*\{\s*(?://[^\n]*\n\s*)?if \(!sPlayerbotAIConfig\.randomBotFormGuild'
                                       r'[^\n]*\)\s*return false;')
        self.assertNotIn("randomBotFormGuild", source(BOT / "actions/PetitionSignAction.cpp"))
        self.assertNotIn("randomBotFormGuild", source(ROOT / "src/game/Handlers/PetitionsHandler.cpp"))

    def test_turn_in_uses_native_exact_count_and_reports_rejection(self):
        native = source(ROOT / "src/game/Guild/GuildMgr.h")
        self.assertRegex(native, r"return count == sWorld\.getConfig\(CONFIG_UINT32_MIN_PETITION_SIGNS\);")
        self.assertIn("return HasRequiredSignatureCount(m_signatures.size());", native)
        values = source(BOT / "values/GuildValues.cpp")
        self.assertRegex(values, r"bool CanHandInPetitionValue::Calculate\(\)[\s\S]*?"
                                 r'return sPlayerbotAIConfig\.randomBotFormGuild[\s\S]*?'
                                 r'Petition::HasRequiredSignatureCount\(AI_VALUE\(uint8, "petition signs"\)\)')
        actions = source(BOT / "actions/GuildCreateActions.cpp")
        turn_in = actions.split("bool PetitionTurnInAction::Execute", 1)[1].split("bool PetitionTurnInAction::isUseful", 1)[0]
        self.assertRegex(turn_in, r'GetValue<uint8>\("petition signs"\)->Reset\(\);\s*'
                                  r'if \(!AI_VALUE\(bool, "can hand in petition"\)\)\s*return false;')
        self.assertRegex(actions, r"HandleTurnInPetitionOpcode\(data\);\s*if \(!bot->GetGuildId\(\)\)\s*return false;")


if __name__ == "__main__":
    unittest.main()
