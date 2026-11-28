-- Manual revert (not run by the auto-updater; it only scans data/sql/<db>/).
-- Removes the override row; the flight falls back to the DBC default at the
-- next `.reload taxi_path_transitions` or restart.
DELETE FROM `taxi_path_transitions` WHERE `in_path` = 151 AND `out_path` = 104
  AND `comment` LIKE 'mod-flightpath-overrides:%';
