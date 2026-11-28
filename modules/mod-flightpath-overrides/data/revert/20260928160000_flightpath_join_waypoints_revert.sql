-- Manual revert (not run by the auto-updater). Takes effect at the next restart;
-- the join waypoints are only read at startup. Without rows the 151/3 -> 104/19
-- join is one straight segment again. The route rewrite and the splice row are
-- left alone.
DELETE FROM `flightpath_join_waypoint` WHERE `in_path` = 151 AND `out_path` = 104;

-- Reverse flight Sun Rock Retreat -> Splintertree Post: remove the join
-- waypoints and the module's 105 -> 152 splice, then restore the row it
-- replaced (if there was one; otherwise the core falls back to the DBC
-- default and flies the full path over the Crossroads).
DELETE FROM `flightpath_join_waypoint` WHERE `in_path` = 105 AND `out_path` = 152;
DELETE FROM `taxi_path_transitions` WHERE `in_path` = 105 AND `out_path` = 152
  AND `comment` LIKE 'mod-flightpath-overrides:%';
INSERT IGNORE INTO `taxi_path_transitions` (`in_path`, `out_path`, `in_node`, `out_node`, `comment`)
SELECT `in_path`, `out_path`, `in_node`, `out_node`, `comment` FROM `flightpath_transition_backup`
WHERE `in_path` = 105 AND `out_path` = 152;
DELETE FROM `flightpath_transition_backup` WHERE `in_path` = 105 AND `out_path` = 152;

-- Optional, only when no other set is left:
-- DROP TABLE IF EXISTS `flightpath_join_waypoint`;
-- DROP TABLE IF EXISTS `flightpath_transition_backup`;
