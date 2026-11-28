-- mod-flightpath-overrides: client route rewrites.
--
-- The 1.12 client computes a multi-hop route from its own DBC and sends the
-- full node chain (CMSG_ACTIVATETAXIEXPRESS). A row here replaces one exact
-- chain with another before the core validates and flies it. Chains that match
-- no row are flown exactly as sent.
--
-- The module rejects a row at startup unless:
--   - both chains start and end at the same nodes;
--   - every server_route node also occurs in client_route (never grants a node
--     the player does not already know);
--   - every consecutive server_route pair has a DBC taxi path.
CREATE TABLE IF NOT EXISTS `flightpath_route_override` (
  `client_route` VARCHAR(255) NOT NULL COMMENT 'exact node chain sent by the client, comma separated',
  `server_route` VARCHAR(255) NOT NULL COMMENT 'node chain to fly instead, comma separated',
  `comment` TEXT DEFAULT NULL,
  PRIMARY KEY (`client_route`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb3 COLLATE=utf8mb3_general_ci;

-- Splintertree Post (61) -> Sun Rock Retreat (29). Client sends 61,23,25,29
-- (paths 146, 35, 104; via Orgrimmar and Crossroads). Fly 61,25,29 instead
-- (paths 151, 104) so the taxi_path_transitions row 151 -> 104 (in_node 3,
-- out_node 19) from 20260927200000_flightpath_splintertree_sunrock.sql applies.
DELETE FROM `flightpath_route_override` WHERE `client_route` = '61,23,25,29';
INSERT INTO `flightpath_route_override` (`client_route`, `server_route`, `comment`) VALUES
('61,23,25,29', '61,25,29', 'Splintertree Post -> Sun Rock Retreat: skip Orgrimmar; paths 151+104 so transition 151->104 (3/19) applies');

-- Enforce the matching leg splice (also set by 20260927200000): after the
-- rewrite the flight is path 151 then path 104; leave 151 at node 3 and join
-- 104 at node 19. Re-asserted here because the row was edited by hand.
DELETE FROM `taxi_path_transitions` WHERE `in_path` = 151 AND `out_path` = 104;
INSERT INTO `taxi_path_transitions` (`in_path`, `out_path`, `in_node`, `out_node`, `comment`) VALUES
(151, 104, 3, 19, 'mod-flightpath-overrides: Splintertree Post, Ashenvale -> (Crossroads, The Barrens) -> Sun Rock Retreat, Stonetalon Mountains; leave 151 at node 3, join 104 at node 19');
