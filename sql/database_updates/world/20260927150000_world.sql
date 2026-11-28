-- Stop the sole autobroadcast, mangos_string 50009:
-- "This is an unofficial continuation of Turtle-WoW 1.18.1"
DELETE FROM `autobroadcast` WHERE `string_id` = 50009;
