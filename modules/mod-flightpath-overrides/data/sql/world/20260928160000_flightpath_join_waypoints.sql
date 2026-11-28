-- mod-flightpath-overrides: custom taxi join waypoints.
--
-- When Player::ActivateTaxiPathTo() leaves in_path after node in_node and joins
-- out_path at node out_node (a taxi_path_transitions splice, or the DBC
-- default), the module hands these points to the core through the generic
-- PlayerScript hook OnTaxiPathJoin. They are flown in `seq` order between the
-- two join nodes. The set only applies to that exact (in_path, in_node,
-- out_path, out_node); any other join stays one straight segment, and DBC files
-- are not changed.
--
-- The module loads the table once at startup and rejects a whole set when:
--   - a path or node does not exist in the DBC, or in_path does not end where
--     out_path starts;
--   - the two join nodes are on different maps (the points use their map);
--   - a coordinate is invalid, or two consecutive points (join nodes
--     included) are closer than 1 yd;
--   - it has more than 64 points.
-- It warns about segments longer than 1000 yd and about sets whose nodes do
-- not match the splice the core actually uses.
CREATE TABLE IF NOT EXISTS `flightpath_join_waypoint` (
  `in_path` INT UNSIGNED NOT NULL COMMENT 'TaxiPath.dbc id of the leg being left',
  `in_node` INT UNSIGNED NOT NULL COMMENT 'node index in in_path after which the waypoints start',
  `out_path` INT UNSIGNED NOT NULL COMMENT 'TaxiPath.dbc id of the leg being joined',
  `out_node` INT UNSIGNED NOT NULL COMMENT 'node index in out_path where the waypoints end',
  `seq` INT UNSIGNED NOT NULL COMMENT 'flight order, ascending',
  `x` FLOAT NOT NULL,
  `y` FLOAT NOT NULL,
  `z` FLOAT NOT NULL,
  `comment` TEXT DEFAULT NULL,
  PRIMARY KEY (`in_path`, `in_node`, `out_path`, `out_node`, `seq`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb3 COLLATE=utf8mb3_general_ci;

-- Splintertree Post (61) -> Sun Rock Retreat (29), after the route rewrite
-- 61,23,25,29 -> 61,25,29 and the splice 151/3 -> 104/19. The straight join
-- from 151/3 (2177, -2584, 118) to 104/19 (836, 544, 170) is 3404 yd and runs
-- up to ~290 yd under the Ashenvale/Stonetalon ridge.
--
-- These 25 points (map 1) fly north along western Ashenvale, cross the
-- ridge at its saddle near (1790, -145), and come down over the northern
-- Barrens into the Sun Rock valley from the south-east (~3930 yd flown).
-- Vertical profile:
--   - climb at ~35 degrees straight after 151/3 to ~220 within 250 yd, then to
--     256-266 cruise over the Ashenvale forest (~140-170 yd above ground);
--   - climb at most 10 degrees ahead of the ridge, cross it at 311-334
--     (at least ~83 yd above the highest ground within 40 yd of the track);
--   - no dips: altitude is only lost on the final 7-degree descent from the
--     ridge to 104/19 (170); the last segment stays ~40 yd above the valley
--     walls, the rest of the descent 110-240 yd above ground.
-- Heights come from the server .map terrain (data/maps, map 1), sampled every
-- 8 yd along each segment and at 0/20/40 yd to each side, with a 105 yd
-- clearance target. Not checked: WMO/doodad collision (vmaps) and tree height
-- beyond that margin; check in game.
DELETE FROM `flightpath_join_waypoint` WHERE `in_path` = 151 AND `out_path` = 104;
INSERT INTO `flightpath_join_waypoint` (`in_path`, `in_node`, `out_path`, `out_node`, `seq`, `x`, `y`, `z`, `comment`) VALUES
(151, 3, 104, 19,  1,  2140.0, -2567.0, 147.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19,  2,  2095.0, -2545.0, 183.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19,  3,  2062.0, -2398.0, 221.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19,  4,  2030.0, -2250.0, 256.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19,  5,  2022.0, -2100.0, 256.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19,  6,  2013.0, -1950.0, 256.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19,  7,  2005.0, -1800.0, 256.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19,  8,  2002.0, -1600.0, 256.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19,  9,  2000.0, -1400.0, 266.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 10,  1998.0, -1200.0, 266.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 11,  1995.0, -1000.0, 266.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 12,  1997.0,  -853.0, 266.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 13,  1998.0,  -707.0, 266.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 14,  2000.0,  -560.0, 266.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 15,  2000.0,  -395.0, 281.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 16,  2000.0,  -230.0, 310.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 17,  1890.0,  -145.0, 334.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 18,  1700.0,  -140.0, 311.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 19,  1540.0,   -70.0, 290.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 20,  1430.0,    10.0, 273.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 21,  1320.0,    90.0, 256.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 22,  1200.0,   165.0, 239.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 23,  1080.0,   240.0, 221.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 24,   978.0,   318.0, 206.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join'),
(151, 3, 104, 19, 25,   875.0,   395.0, 190.0, 'mod-flightpath-overrides: Splintertree Post -> Sun Rock Retreat join');

-- Sun Rock Retreat (29) -> Splintertree Post (61), the reverse flight. The
-- client already sends 29,25,61 (paths 105 = 29->25 and 152 = 25->61), so no
-- route rewrite is needed. The splice leaves path 105 after node 8 (881.9,
-- 554.0, 169.6), just south of Sun Rock, and joins path 152 at node 32
-- (2197.9, -2573.9, 115.9), the final approach to Splintertree (nodes 32-34).
-- Without it the flight goes the whole way over the Crossroads.
--
-- A tagged row replaces any existing 105 -> 152 row. The first time, the row
-- it replaces is copied to `flightpath_transition_backup` so the revert can
-- put it back (INSERT IGNORE keeps that first copy on re-runs).
CREATE TABLE IF NOT EXISTS `flightpath_transition_backup` (
  `in_path` MEDIUMINT UNSIGNED NOT NULL,
  `out_path` MEDIUMINT UNSIGNED NOT NULL,
  `in_node` MEDIUMINT UNSIGNED NOT NULL,
  `out_node` MEDIUMINT UNSIGNED NOT NULL,
  `comment` TEXT DEFAULT NULL,
  PRIMARY KEY (`in_path`, `out_path`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb3 COLLATE=utf8mb3_general_ci
  COMMENT='mod-flightpath-overrides: taxi_path_transitions rows replaced by the module, restored by data/revert';
INSERT IGNORE INTO `flightpath_transition_backup` (`in_path`, `out_path`, `in_node`, `out_node`, `comment`)
SELECT `in_path`, `out_path`, `in_node`, `out_node`, `comment` FROM `taxi_path_transitions`
WHERE `in_path` = 105 AND `out_path` = 152
  AND (`comment` IS NULL OR `comment` NOT LIKE 'mod-flightpath-overrides:%');
DELETE FROM `taxi_path_transitions` WHERE `in_path` = 105 AND `out_path` = 152;
INSERT INTO `taxi_path_transitions` (`in_path`, `out_path`, `in_node`, `out_node`, `comment`) VALUES
(105, 152, 8, 32, 'mod-flightpath-overrides: Sun Rock Retreat, Stonetalon Mountains -> (Crossroads, The Barrens) -> Splintertree Post, Ashenvale; leave 105 at node 8, join 152 at node 32');

-- Reverse join waypoints: the same XY corridor as 151/3 -> 104/19, flown
-- backwards (the first point is moved 40 yd west to (845, 425) to keep off
-- the valley wall just east of 105/8), with its own height profile:
--   - climb at ~35 degrees straight after 105/8 to 264 within 135 yd, then
--     320 cruise over the Stonetalon cliffs and the northern Barrens (no dips);
--   - climb at most 10 degrees to the ridge saddle near (1790, -145), crossed
--     at 327-344 (at least ~95 yd above the highest ground within 40 yd);
--   - after the ridge a slow 3-degree glide over Ashenvale, 336 -> ~245
--     (about 115-250 yd above ground);
--   - the real descent (~15-20 degrees) only in the last ~450 yd into 152/32
--     (116), which is itself a native node ~25 yd above the forest floor.
-- ~3990 yd flown. Same method and limits as the forward set: server .map
-- terrain sampled every 8 yd and at 0/20/40 yd to each side, 105 yd
-- clearance target; vmaps/trees not checked. The first ~60 yd after 105/8 run
-- within 40 yd of that wall at native height, as the DBC path does.
DELETE FROM `flightpath_join_waypoint` WHERE `in_path` = 105 AND `out_path` = 152;
INSERT INTO `flightpath_join_waypoint` (`in_path`, `in_node`, `out_path`, `out_node`, `seq`, `x`, `y`, `z`, `comment`) VALUES
(105, 8, 152, 32,  1,   845.0,   425.0, 264.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32,  2,   978.0,   318.0, 320.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32,  3,  1080.0,   240.0, 320.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32,  4,  1200.0,   165.0, 320.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32,  5,  1320.0,    90.0, 320.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32,  6,  1430.0,    10.0, 320.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32,  7,  1540.0,   -70.0, 320.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32,  8,  1700.0,  -140.0, 327.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32,  9,  1890.0,  -145.0, 344.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 10,  2000.0,  -230.0, 336.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 11,  2000.0,  -395.0, 328.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 12,  2000.0,  -560.0, 319.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 13,  1998.0,  -707.0, 311.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 14,  1997.0,  -853.0, 304.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 15,  1995.0, -1000.0, 296.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 16,  1998.0, -1200.0, 285.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 17,  2000.0, -1400.0, 275.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 18,  2002.0, -1600.0, 264.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 19,  2005.0, -1800.0, 254.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 20,  2013.0, -1950.0, 246.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 21,  2022.0, -2100.0, 245.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 22,  2030.0, -2250.0, 254.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 23,  2062.0, -2398.0, 211.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 24,  2095.0, -2545.0, 156.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join'),
(105, 8, 152, 32, 25,  2140.0, -2567.0, 138.0, 'mod-flightpath-overrides: Sun Rock Retreat -> Splintertree Post join');
