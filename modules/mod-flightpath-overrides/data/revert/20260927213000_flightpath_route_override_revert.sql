-- Manual revert (not run by the auto-updater). Takes effect at the next restart
-- (`.reload taxi_path_transitions` is enough for the transition row alone).

-- Remove the client route rewrite.
DELETE FROM `flightpath_route_override` WHERE `client_route` = '61,23,25,29';

-- Restore the transition 151 -> 104 to 31,2 (fly path 151 to Crossroads,
-- continue on path 104 from node 2).
DELETE FROM `taxi_path_transitions` WHERE `in_path` = 151 AND `out_path` = 104;
INSERT INTO `taxi_path_transitions` (`in_path`, `out_path`, `in_node`, `out_node`, `comment`) VALUES
(151, 104, 31, 2, 'Splintertree Post, Ashenvale -> Crossroads, The Barrens -> Sun Rock Retreat, Stonetalon Mountains');
