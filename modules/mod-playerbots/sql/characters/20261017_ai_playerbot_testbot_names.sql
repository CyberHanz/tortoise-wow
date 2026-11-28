-- TESTBOT population: permanent name reservations.
-- Database: characters (tw_char). Idempotent; creates nothing else and
-- changes no existing row. Rows are never deleted by the server: a name in
-- this table is never offered to a bot again, whatever its state.
--   state 0 = reserved (factory picked it, character not confirmed yet)
--   state 1 = created  (character exists; guid/account filled in)
--   state 2 = abandoned (creation failed, was interrupted, or rndbot
--              purge-testbots removed the character; name stays blocked)
-- name_type = RandomPlayerbotFactory::NameRaceAndGender, 255 = backfilled
-- from a character that already existed on a TESTBOT account.
-- The collation matches characters/ai_playerbot_names, so the primary key is
-- case-insensitive exactly like character names.

CREATE TABLE IF NOT EXISTS `ai_playerbot_testbot_names` (
  `name`        VARCHAR(12)      NOT NULL,
  `name_type`   TINYINT UNSIGNED NOT NULL DEFAULT 255,
  `account`     INT UNSIGNED     NOT NULL DEFAULT 0,
  `guid`        INT UNSIGNED     NOT NULL DEFAULT 0,
  `state`       TINYINT UNSIGNED NOT NULL DEFAULT 0,
  `reserved_at` INT UNSIGNED     NOT NULL DEFAULT 0,
  `updated_at`  INT UNSIGNED     NOT NULL DEFAULT 0,
  PRIMARY KEY (`name`),
  KEY `idx_state` (`state`),
  KEY `idx_guid` (`guid`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8 COLLATE=utf8mb3_general_ci
  COMMENT='Permanent TESTBOT name reservations (never recycled)';
