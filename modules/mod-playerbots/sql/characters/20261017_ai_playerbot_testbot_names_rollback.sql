-- Rollback for 20261017_ai_playerbot_testbot_names.sql.
-- Only needed when the population code is removed again. The table is
-- renamed, not dropped, so the reservations ("never recycle") are kept.
-- With the table gone the server refuses to create TESTBOT characters; it
-- never falls back to unreserved or suffix names.
RENAME TABLE `ai_playerbot_testbot_names` TO `ai_playerbot_testbot_names_rollback_20261017`;
