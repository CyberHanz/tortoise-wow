-- Read-only preview for the local console command `rndbot purge-testbots`.
-- This file is not a server migration and it changes nothing.
-- The purge itself is the console command. It calls Player::DeleteFromDB
-- and does not run this script.
--
-- Run it yourself against the server that has tw_logon and tw_char.
-- Numbered TESTBOT accounts are the only delete candidates.
-- RNDBOT, other accounts, Ravanne (970) and Malurith (2190) are listed
-- so you can see that they stay. The console dry-run is authoritative:
-- it also skips every guid in AiPlayerbot.ProtectedBotGuids.

SELECT COUNT(*) AS testbot_accounts
FROM tw_logon.account
WHERE LOWER(username) REGEXP '^testbot[0-9]+$';

SELECT COUNT(*) AS testbot_characters,
       SUM(CASE WHEN c.level = 1 THEN 1 ELSE 0 END) AS testbot_level1
FROM tw_char.characters c
JOIN tw_logon.account a ON a.id = c.account
WHERE LOWER(a.username) REGEXP '^testbot[0-9]+$'
  AND c.guid NOT IN (970, 2190);

SELECT COUNT(*) AS rndbot_characters
FROM tw_char.characters c
JOIN tw_logon.account a ON a.id = c.account
WHERE LOWER(a.username) REGEXP '^rndbot[0-9]*$';

SELECT c.guid, c.name, a.username
FROM tw_char.characters c
JOIN tw_logon.account a ON a.id = c.account
WHERE c.guid IN (970, 2190);

SELECT COUNT(*) AS name_reservations
FROM tw_char.ai_playerbot_testbot_names;
