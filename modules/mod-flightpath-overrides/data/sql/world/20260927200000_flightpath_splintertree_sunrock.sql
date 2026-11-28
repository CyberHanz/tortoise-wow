-- mod-flightpath-overrides: Splintertree Post (61) -> Sun Rock Retreat (29).
--
-- The client routes 61 -> 29 as 61 -> 25 (Crossroads, TaxiPath 151) and
-- 25 -> 29 (TaxiPath 104). The core joins consecutive legs through
-- `taxi_path_transitions` (Player::ActivateTaxiPathTo): fly in_path nodes
-- 0..in_node, then out_path nodes out_node..end. Without a row it falls back to
-- the DBC default (in_node = count-2, out_node = 1), i.e. the full detour over
-- Crossroads.
--
-- This row leaves path 151 after node 3 (just out of Splintertree) and joins
-- path 104 at node 19 (final approach to Sun Rock, nodes 19-23). No DBC file is
-- changed and no waypoints are invented; the stretch between the two nodes is a
-- straight spline segment. Deleting the row restores the DBC default.
--
-- Path/node ids were checked against data/dbc/TaxiPath.dbc and
-- TaxiPathNode.dbc: 151 = 61->25 (33 nodes), 104 = 25->29 (24 nodes).
DELETE FROM `taxi_path_transitions` WHERE `in_path` = 151 AND `out_path` = 104;
INSERT INTO `taxi_path_transitions` (`in_path`, `out_path`, `in_node`, `out_node`, `comment`) VALUES
(151, 104, 3, 19, 'mod-flightpath-overrides: Splintertree Post, Ashenvale -> (Crossroads, The Barrens) -> Sun Rock Retreat, Stonetalon Mountains; leave 151 at node 3, join 104 at node 19');
