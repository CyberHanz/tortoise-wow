-- TESTBOT bags: one-shot, offline migration.
--
-- Gives every character on a tw_logon account whose name matches testbot%
-- four Large Lovely Hand-Made Bags (item 51258, 36 slots) in bag slots 19-22.
-- RNDBOT accounts and real players are not selected.
--
-- Run this by hand, once, while mangosd is stopped. Do not put it in the
-- automatic updater. It was not executed from the working tree.
--
--   mysql --default-character-set=utf8 tw_char < 20261020_testbot_lovely_bags.sql
--
-- The login schema is tw_logon and the world schema is tw_world, matching
-- mangosd.conf.dist.in. The statement must be allowed to read both.
--
-- What it changes
--   * An existing bag, quiver or ammo pouch keeps its item guid. Only
--     item_instance.itemEntry and character_inventory.item_template change,
--     so items stored inside it stay on the same bag guid.
--   * An empty slot gets a new item_instance and character_inventory row.
--   * Bank bags, backpack slots, equipment and mail are not rewritten.
--
-- Hunter quivers (class 11, subclass 2) and ammo pouches (subclass 3) occupy
-- the same slots. Their on-equip spell is Haste (29418 on a quiver, 14824 on
-- an ammo pouch). Item 51258 does not have that spell, so the ranged-speed
-- bonus is gone after the swap. Arrows and bullets stay in the bag: a normal
-- container accepts them (ItemCanGoIntoBag returns true for subclass 0) and
-- PLAYER_AMMO_ID is a character column this script does not touch.
--
-- character_inventory is MyISAM, so a rollback cannot undo it. The script is
-- idempotent for that reason. A crashed run leaves audit rows and no applied
-- marker; running it again finishes the same guids. It aborts, and undoes an
-- in-session InnoDB change, when a check fails.
--
-- @expected_testbot_characters must equal the number of characters on
-- testbot% accounts. The default is the requested 10000. A mismatch aborts
-- before any bag row is written.
--
-- @allow_stale_online stays 0. characters.online or account.online = 1 aborts
-- the run. Set it to 1 only after mangosd is confirmed stopped and the flag
-- is left over from a crash. Do not clear those flags while mangosd is up.

SET @expected_testbot_characters = 10000;
SET @allow_stale_online = 0;

CREATE TABLE IF NOT EXISTS `testbot_bag_mig_20261020_replaced` (
  `item_guid` INT UNSIGNED NOT NULL,
  `char_guid` INT UNSIGNED NOT NULL,
  `slot` TINYINT UNSIGNED NOT NULL,
  `old_entry` INT UNSIGNED NOT NULL,
  `old_container_slots` SMALLINT UNSIGNED NOT NULL,
  `item_class` TINYINT UNSIGNED NOT NULL,
  `item_subclass` TINYINT UNSIGNED NOT NULL,
  PRIMARY KEY (`item_guid`),
  UNIQUE KEY `uq_char_slot` (`char_guid`, `slot`)
) ENGINE=MyISAM DEFAULT CHARSET=utf8;

CREATE TABLE IF NOT EXISTS `testbot_bag_mig_20261020_inserted` (
  `item_guid` INT UNSIGNED NOT NULL,
  `char_guid` INT UNSIGNED NOT NULL,
  `slot` TINYINT UNSIGNED NOT NULL,
  PRIMARY KEY (`item_guid`),
  UNIQUE KEY `uq_char_slot` (`char_guid`, `slot`)
) ENGINE=MyISAM DEFAULT CHARSET=utf8;

CREATE TABLE IF NOT EXISTS `testbot_bag_mig_20261020_applied` (
  `id` TINYINT UNSIGNED NOT NULL,
  `applied_at` TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
  `characters_updated` INT UNSIGNED NOT NULL,
  `replaced_bags` INT UNSIGNED NOT NULL,
  `inserted_bags` INT UNSIGNED NOT NULL,
  `quivers_replaced` INT UNSIGNED NOT NULL,
  `ammo_pouches_replaced` INT UNSIGNED NOT NULL,
  `content_rows` INT UNSIGNED NOT NULL,
  PRIMARY KEY (`id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8;

DROP PROCEDURE IF EXISTS `testbot_bag_mig_20261020_apply`;

DELIMITER $$

CREATE PROCEDURE `testbot_bag_mig_20261020_apply`()
SQL SECURITY INVOKER
proc: BEGIN
  DECLARE v_lock INT DEFAULT 0;
  DECLARE v_applied INT DEFAULT 0;
  DECLARE v_expected INT DEFAULT 0;
  DECLARE v_allow_online INT DEFAULT 0;
  DECLARE v_chars INT DEFAULT 0;
  DECLARE v_accounts INT DEFAULT 0;
  DECLARE v_online INT DEFAULT 0;
  DECLARE v_acc_online INT DEFAULT 0;
  DECLARE v_bad INT DEFAULT 0;
  DECLARE v_class INT DEFAULT NULL;
  DECLARE v_subclass INT DEFAULT NULL;
  DECLARE v_inv INT DEFAULT NULL;
  DECLARE v_slots INT DEFAULT NULL;
  DECLARE v_req INT DEFAULT NULL;
  DECLARE v_max_count INT DEFAULT NULL;
  DECLARE v_allow_class INT DEFAULT NULL;
  DECLARE v_allow_race INT DEFAULT NULL;
  DECLARE v_stack INT DEFAULT NULL;
  DECLARE v_duration INT DEFAULT NULL;
  DECLARE v_area INT DEFAULT NULL;
  DECLARE v_map INT DEFAULT NULL;
  DECLARE v_bonding INT DEFAULT NULL;
  DECLARE v_flags INT DEFAULT 0;
  DECLARE v_max_guid BIGINT DEFAULT 0;
  DECLARE v_need INT DEFAULT 0;
  DECLARE v_ok INT DEFAULT 0;
  DECLARE v_quivers INT DEFAULT 0;
  DECLARE v_pouches INT DEFAULT 0;
  DECLARE v_content INT DEFAULT 0;
  DECLARE v_inv_count BIGINT DEFAULT 0;
  DECLARE v_inv_item BIGINT DEFAULT 0;
  DECLARE v_inv_template BIGINT DEFAULT 0;
  DECLARE v_inv_guid BIGINT DEFAULT 0;
  DECLARE v_inv_slot BIGINT DEFAULT 0;
  DECLARE v_inv_bag BIGINT DEFAULT 0;
  DECLARE v_inst_count BIGINT DEFAULT 0;
  DECLARE v_inst_guid BIGINT DEFAULT 0;
  DECLARE v_inst_entry BIGINT DEFAULT 0;
  DECLARE v_inv_count_2 BIGINT DEFAULT 0;
  DECLARE v_inv_item_2 BIGINT DEFAULT 0;
  DECLARE v_inv_template_2 BIGINT DEFAULT 0;
  DECLARE v_inv_guid_2 BIGINT DEFAULT 0;
  DECLARE v_inv_slot_2 BIGINT DEFAULT 0;
  DECLARE v_inv_bag_2 BIGINT DEFAULT 0;
  DECLARE v_inst_count_2 BIGINT DEFAULT 0;
  DECLARE v_inst_guid_2 BIGINT DEFAULT 0;
  DECLARE v_inst_entry_2 BIGINT DEFAULT 0;
  DECLARE v_inst_before BIGINT DEFAULT 0;
  DECLARE v_inst_after BIGINT DEFAULT 0;
  DECLARE v_new_instances BIGINT DEFAULT 0;

  DECLARE EXIT HANDLER FOR SQLEXCEPTION
  BEGIN
    ROLLBACK;
    UPDATE `character_inventory` ci
      JOIN `testbot_bag_mig_20261020_replaced` r ON r.item_guid = ci.item
      JOIN `item_instance` ii ON ii.guid = ci.item
      SET ci.item_template = ii.itemEntry
      WHERE ii.itemEntry = r.old_entry
        AND ci.item_template <> ii.itemEntry;
    DELETE ci
      FROM `character_inventory` ci
      JOIN `testbot_bag_mig_20261020_inserted` i ON i.item_guid = ci.item
      LEFT JOIN `item_instance` ii ON ii.guid = ci.item
      LEFT JOIN `character_inventory` child ON child.bag = ci.item
      WHERE ii.guid IS NULL AND child.item IS NULL;
    DO RELEASE_LOCK('testbot_bag_mig_20261020');
    RESIGNAL;
  END;

  SET v_lock = GET_LOCK('testbot_bag_mig_20261020', 10);
  IF v_lock IS NULL OR v_lock <> 1 THEN
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: lock not acquired';
  END IF;

  SELECT COUNT(*) INTO v_applied FROM `testbot_bag_mig_20261020_applied`;
  IF v_applied <> 0 THEN
    DO RELEASE_LOCK('testbot_bag_mig_20261020');
    SELECT 'ALREADY_APPLIED' AS status;
    LEAVE proc;
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `character_inventory` ci
  JOIN `testbot_bag_mig_20261020_inserted` i ON i.item_guid = ci.item
  LEFT JOIN `item_instance` ii ON ii.guid = ci.item
  JOIN `character_inventory` child ON child.bag = ci.item
  WHERE ii.guid IS NULL;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'inserted bag guid has contents but no item_instance' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: orphan bag has contents';
  END IF;

  UPDATE `character_inventory` ci
    JOIN `testbot_bag_mig_20261020_replaced` r ON r.item_guid = ci.item
    JOIN `item_instance` ii ON ii.guid = ci.item
    SET ci.item_template = ii.itemEntry
    WHERE ii.itemEntry = r.old_entry
      AND ci.item_template <> ii.itemEntry;

  DELETE ci
    FROM `character_inventory` ci
    JOIN `testbot_bag_mig_20261020_inserted` i ON i.item_guid = ci.item
    LEFT JOIN `item_instance` ii ON ii.guid = ci.item
    LEFT JOIN `character_inventory` child ON child.bag = ci.item
    WHERE ii.guid IS NULL AND child.item IS NULL;

  -- DDL commits any open transaction. Create the temp table first, then
  -- start the transaction that covers the InnoDB item_instance writes.
  DROP TEMPORARY TABLE IF EXISTS `tmp_testbot_chars`;
  CREATE TEMPORARY TABLE `tmp_testbot_chars` (
    `guid` INT UNSIGNED NOT NULL PRIMARY KEY
  ) ENGINE=InnoDB;

  START TRANSACTION;

  SELECT COUNT(*) INTO v_bad FROM `tw_world`.`item_template` WHERE `entry` = 51258;
  IF v_bad <> 1 THEN
    SELECT 'ABORT' AS status, 'item 51258 is missing from tw_world.item_template' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: item 51258 missing';
  END IF;

  SELECT `class`, `subclass`, `inventory_type`, `container_slots`, `required_level`,
         `max_count`, `allowable_class`, `allowable_race`, `stackable`, `duration`,
         `area_bound`, `map_bound`, `bonding`
    INTO v_class, v_subclass, v_inv, v_slots, v_req, v_max_count, v_allow_class,
         v_allow_race, v_stack, v_duration, v_area, v_map, v_bonding
  FROM `tw_world`.`item_template`
  WHERE `entry` = 51258;

  IF v_class <> 1 OR v_subclass <> 0 OR v_inv <> 18 OR v_slots <> 36
     OR v_req > 1 OR v_max_count <> 0 OR v_allow_class <> -1 OR v_allow_race <> -1
     OR v_stack <> 1 OR v_duration <> 0 OR v_area <> 0 OR v_map <> 0 THEN
    SELECT 'ABORT' AS status, 'item 51258 template is not a free 36-slot bag' AS reason,
           v_class AS class, v_subclass AS subclass, v_inv AS inventory_type,
           v_slots AS container_slots, v_req AS required_level, v_max_count AS max_count;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: item 51258 template rejected';
  END IF;

  SET v_flags = CASE v_bonding
    WHEN 1 THEN 1
    WHEN 2 THEN 1
    WHEN 4 THEN 1
    WHEN 5 THEN 1
    WHEN 6 THEN 262144
    ELSE 0
  END;

  INSERT INTO `tmp_testbot_chars` (`guid`)
  SELECT c.`guid`
  FROM `characters` c
  JOIN `tw_logon`.`account` a ON a.`id` = c.`account`
  WHERE a.`username` LIKE 'testbot%'
    AND a.`username` NOT LIKE 'rndbot%';

  SELECT COUNT(*) INTO v_chars FROM `tmp_testbot_chars`;
  SELECT COUNT(DISTINCT c.`account`) INTO v_accounts
  FROM `characters` c
  JOIN `tmp_testbot_chars` t ON t.`guid` = c.`guid`;

  SET v_expected = IFNULL(@expected_testbot_characters, -1);
  IF v_chars <> v_expected THEN
    SELECT 'ABORT' AS status, 'character count does not match @expected_testbot_characters' AS reason,
           v_chars AS testbot_characters, v_expected AS expected, v_accounts AS testbot_accounts;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: character count mismatch';
  END IF;

  SELECT COUNT(*) INTO v_online
  FROM `characters` c
  JOIN `tmp_testbot_chars` t ON t.`guid` = c.`guid`
  WHERE c.`online` <> 0;

  SELECT COUNT(*) INTO v_acc_online
  FROM `tw_logon`.`account` a
  JOIN `characters` c ON c.`account` = a.`id`
  JOIN `tmp_testbot_chars` t ON t.`guid` = c.`guid`
  WHERE a.`online` <> 0;

  SET v_allow_online = IFNULL(@allow_stale_online, 0);
  IF (v_online <> 0 OR v_acc_online <> 0) AND v_allow_online <> 1 THEN
    SELECT 'ABORT' AS status, 'testbot character or account is marked online' AS reason,
           v_online AS characters_online, v_acc_online AS accounts_online;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: online flag is set';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM (
    SELECT ci.`guid`, ci.`slot`
    FROM `character_inventory` ci
    JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
    WHERE ci.`bag` = 0 AND ci.`slot` BETWEEN 19 AND 22
    GROUP BY ci.`guid`, ci.`slot`
    HAVING COUNT(*) > 1
  ) d;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'duplicate bag slot' AS reason, v_bad AS slots_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: duplicate bag slot';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `character_inventory` ci
  JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
  LEFT JOIN `item_instance` ii ON ii.`guid` = ci.`item`
  WHERE ci.`bag` = 0 AND ci.`slot` BETWEEN 19 AND 22
    AND ii.`guid` IS NULL;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'bag slot has no item_instance' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: bag item_instance missing';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `character_inventory` ci
  JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
  JOIN `item_instance` ii ON ii.`guid` = ci.`item`
  WHERE ci.`bag` = 0 AND ci.`slot` BETWEEN 19 AND 22
    AND (ii.`owner_guid` <> ci.`guid` OR ii.`itemEntry` <> ci.`item_template` OR ii.`count` <> 1);
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'bag owner, entry or count is inconsistent' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: bag row inconsistent';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `character_inventory` ci
  JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
  JOIN `item_instance` ii ON ii.`guid` = ci.`item`
  LEFT JOIN `tw_world`.`item_template` it ON it.`entry` = ii.`itemEntry`
  WHERE ci.`bag` = 0 AND ci.`slot` BETWEEN 19 AND 22
    AND ii.`itemEntry` <> 51258
    AND (it.`entry` IS NULL OR it.`inventory_type` <> 18 OR it.`class` NOT IN (1, 11));
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'bag slot is not a container or quiver' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: non-bag in bag slot';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `character_inventory` ci
  JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
  JOIN `item_instance` ii ON ii.`guid` = ci.`item`
  WHERE ci.`bag` = 0 AND ci.`slot` BETWEEN 19 AND 22
    AND (ii.`flags` & 8) <> 0;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'wrapped bag in a testbot bag slot' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: wrapped bag';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM (
    SELECT ii.`guid` AS item_guid
    FROM `character_inventory` ci
    JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
    JOIN `item_instance` ii ON ii.`guid` = ci.`item`
    WHERE ci.`bag` = 0 AND ci.`slot` BETWEEN 19 AND 22
  ) bags
  JOIN `mail_items` m ON m.`item_guid` = bags.item_guid;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'bag guid is also in mail_items' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: bag guid is in the mail';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM (
    SELECT ii.`guid` AS item_guid
    FROM `character_inventory` ci
    JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
    JOIN `item_instance` ii ON ii.`guid` = ci.`item`
    WHERE ci.`bag` = 0 AND ci.`slot` BETWEEN 19 AND 22
  ) bags
  JOIN `auction` a ON a.`itemguid` = bags.item_guid;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'bag guid is also on the auction house' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: bag guid is auctioned';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM (
    SELECT ii.`guid` AS item_guid
    FROM `character_inventory` ci
    JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
    JOIN `item_instance` ii ON ii.`guid` = ci.`item`
    WHERE ci.`bag` = 0 AND ci.`slot` BETWEEN 19 AND 22
  ) bags
  JOIN `item_loot` l ON l.`guid` = bags.item_guid;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'bag guid has item_loot' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: bag guid has loot';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM (
    SELECT ii.`guid` AS item_guid
    FROM `character_inventory` ci
    JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
    JOIN `item_instance` ii ON ii.`guid` = ci.`item`
    WHERE ci.`bag` = 0 AND ci.`slot` BETWEEN 19 AND 22
  ) bags
  JOIN `character_gifts` g ON g.`item_guid` = bags.item_guid;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'bag guid is in character_gifts' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: bag guid is a gift';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM (
    SELECT ii.`guid` AS item_guid
    FROM `character_inventory` ci
    JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
    JOIN `item_instance` ii ON ii.`guid` = ci.`item`
    WHERE ci.`bag` = 0 AND ci.`slot` BETWEEN 19 AND 22
  ) bags
  JOIN `guild_bank` g ON g.`guid` = bags.item_guid;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'bag guid is in guild_bank' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: bag guid is in a guild bank';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `character_inventory` child
  JOIN `character_inventory` bag ON bag.`item` = child.`bag` AND bag.`bag` = 0 AND bag.`slot` BETWEEN 19 AND 22
  JOIN `tmp_testbot_chars` t ON t.`guid` = bag.`guid`
  WHERE child.`guid` <> bag.`guid`;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'bag contents belong to another character' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: bag contents have another owner';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `character_inventory` child
  JOIN `character_inventory` bag ON bag.`item` = child.`bag` AND bag.`bag` = 0 AND bag.`slot` BETWEEN 19 AND 22
  JOIN `tmp_testbot_chars` t ON t.`guid` = bag.`guid`
  JOIN `item_instance` ii ON ii.`guid` = bag.`item`
  LEFT JOIN `testbot_bag_mig_20261020_replaced` r ON r.`item_guid` = bag.`item`
  LEFT JOIN `tw_world`.`item_template` it ON it.`entry` = ii.`itemEntry`
  WHERE child.`slot` >= 36
     OR child.`slot` >= LEAST(36, IFNULL(r.`old_container_slots`, it.`container_slots`));
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'bag content slot does not fit the old bag or 36 slots' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: content slot out of range';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `testbot_bag_mig_20261020_replaced` r
  JOIN `item_instance` ii ON ii.`guid` = r.`item_guid`
  WHERE ii.`itemEntry` <> r.`old_entry` AND ii.`itemEntry` <> 51258;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'a recorded bag is neither its old entry nor 51258' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: replaced bag entry is unexpected';
  END IF;

  INSERT IGNORE INTO `testbot_bag_mig_20261020_replaced`
    (`item_guid`, `char_guid`, `slot`, `old_entry`, `old_container_slots`, `item_class`, `item_subclass`)
  SELECT ii.`guid`, ci.`guid`, ci.`slot`, ii.`itemEntry`, it.`container_slots`, it.`class`, it.`subclass`
  FROM `character_inventory` ci
  JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
  JOIN `item_instance` ii ON ii.`guid` = ci.`item`
  JOIN `tw_world`.`item_template` it ON it.`entry` = ii.`itemEntry`
  WHERE ci.`bag` = 0 AND ci.`slot` BETWEEN 19 AND 22
    AND ii.`itemEntry` <> 51258;

  SELECT COUNT(*) INTO v_bad
  FROM `testbot_bag_mig_20261020_inserted` i
  JOIN `character_inventory` ci
    ON ci.`guid` = i.`char_guid` AND ci.`bag` = 0 AND ci.`slot` = i.`slot` AND ci.`item` <> i.`item_guid`;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'planned bag guid does not match the current slot' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: inserted guid conflicts with the slot';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `testbot_bag_mig_20261020_inserted` i
  JOIN `item_instance` ii ON ii.`guid` = i.`item_guid`
  WHERE ii.`owner_guid` <> i.`char_guid` OR ii.`itemEntry` <> 51258 OR ii.`count` <> 1;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'planned bag item_instance is not entry 51258 for that character' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: inserted item_instance mismatch';
  END IF;

  SELECT IFNULL(MAX(`guid`), 0) INTO v_max_guid FROM `item_instance`;
  SELECT COUNT(*) INTO v_need
  FROM `tmp_testbot_chars` t
  JOIN (SELECT 19 AS slot UNION ALL SELECT 20 UNION ALL SELECT 21 UNION ALL SELECT 22) s
  LEFT JOIN `character_inventory` ci
    ON ci.`guid` = t.`guid` AND ci.`bag` = 0 AND ci.`slot` = s.slot
  LEFT JOIN `testbot_bag_mig_20261020_inserted` i
    ON i.`char_guid` = t.`guid` AND i.`slot` = s.slot
  WHERE ci.`item` IS NULL AND i.`item_guid` IS NULL;

  IF v_need > 0 AND (v_max_guid + v_need) > 4294967294 THEN
    SELECT 'ABORT' AS status, 'item guid space exhausted' AS reason, v_max_guid AS max_guid, v_need AS needed;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: item guid space exhausted';
  END IF;

  INSERT INTO `testbot_bag_mig_20261020_inserted` (`item_guid`, `char_guid`, `slot`)
  SELECT v_max_guid + ROW_NUMBER() OVER (ORDER BY x.`char_guid`, x.`slot`), x.`char_guid`, x.`slot`
  FROM (
    SELECT t.`guid` AS char_guid, s.slot
    FROM `tmp_testbot_chars` t
    JOIN (SELECT 19 AS slot UNION ALL SELECT 20 UNION ALL SELECT 21 UNION ALL SELECT 22) s
    LEFT JOIN `character_inventory` ci
      ON ci.`guid` = t.`guid` AND ci.`bag` = 0 AND ci.`slot` = s.slot
    LEFT JOIN `testbot_bag_mig_20261020_inserted` i
      ON i.`char_guid` = t.`guid` AND i.`slot` = s.slot
    WHERE ci.`item` IS NULL AND i.`item_guid` IS NULL
  ) x;

  SELECT COUNT(*), IFNULL(BIT_XOR(ci.`item`), 0), IFNULL(BIT_XOR(ci.`item_template`), 0),
         IFNULL(BIT_XOR(ci.`guid`), 0), IFNULL(BIT_XOR(ci.`slot`), 0), IFNULL(BIT_XOR(ci.`bag`), 0)
    INTO v_inv_count, v_inv_item, v_inv_template, v_inv_guid, v_inv_slot, v_inv_bag
  FROM `character_inventory` ci
  LEFT JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
  WHERE t.`guid` IS NULL OR ci.`bag` <> 0 OR ci.`slot` < 19 OR ci.`slot` > 22;

  SELECT COUNT(*) INTO v_content
  FROM `character_inventory`
  WHERE `bag` <> 0;

  SELECT COUNT(*), IFNULL(BIT_XOR(ii.`guid`), 0), IFNULL(BIT_XOR(ii.`itemEntry`), 0)
    INTO v_inst_count, v_inst_guid, v_inst_entry
  FROM `item_instance` ii
  LEFT JOIN `testbot_bag_mig_20261020_replaced` r ON r.`item_guid` = ii.`guid`
  LEFT JOIN `testbot_bag_mig_20261020_inserted` i ON i.`item_guid` = ii.`guid`
  WHERE r.`item_guid` IS NULL AND i.`item_guid` IS NULL;

  SELECT COUNT(*) INTO v_inst_before FROM `item_instance`;
  SELECT COUNT(*) INTO v_new_instances
  FROM `testbot_bag_mig_20261020_inserted` i
  LEFT JOIN `item_instance` ii ON ii.`guid` = i.`item_guid`
  WHERE ii.`guid` IS NULL;

  UPDATE `item_instance` ii
    JOIN `testbot_bag_mig_20261020_replaced` r ON r.`item_guid` = ii.`guid`
    SET ii.`itemEntry` = 51258
    WHERE ii.`itemEntry` = r.`old_entry`;

  UPDATE `character_inventory` ci
    JOIN `testbot_bag_mig_20261020_replaced` r ON r.`item_guid` = ci.`item`
    SET ci.`item_template` = 51258
    WHERE ci.`item_template` <> 51258;

  INSERT INTO `item_instance`
    (`guid`, `itemEntry`, `owner_guid`, `creatorGuid`, `giftCreatorGuid`, `count`, `duration`,
     `charges`, `flags`, `enchantments`, `randomPropertyId`, `transmogrifyId`, `durability`,
     `text`, `generated_loot`)
  SELECT i.`item_guid`, 51258, i.`char_guid`, 0, 0, 1, 0,
         '0 0 0 0 0 ', v_flags,
         '0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 ',
         0, 0, 0, 0, 0
  FROM `testbot_bag_mig_20261020_inserted` i
  LEFT JOIN `item_instance` ii ON ii.`guid` = i.`item_guid`
  WHERE ii.`guid` IS NULL;

  INSERT INTO `character_inventory` (`guid`, `bag`, `slot`, `item`, `item_template`)
  SELECT i.`char_guid`, 0, i.`slot`, i.`item_guid`, 51258
  FROM `testbot_bag_mig_20261020_inserted` i
  LEFT JOIN `character_inventory` ci ON ci.`item` = i.`item_guid`
  WHERE ci.`item` IS NULL;

  SELECT COUNT(*) INTO v_ok
  FROM (
    SELECT t.`guid`
    FROM `tmp_testbot_chars` t
    JOIN `character_inventory` ci
      ON ci.`guid` = t.`guid` AND ci.`bag` = 0 AND ci.`slot` BETWEEN 19 AND 22
    JOIN `item_instance` ii
      ON ii.`guid` = ci.`item` AND ii.`itemEntry` = 51258 AND ii.`owner_guid` = t.`guid` AND ii.`count` = 1
    WHERE ci.`item_template` = 51258
    GROUP BY t.`guid`
    HAVING COUNT(*) = 4 AND COUNT(DISTINCT ci.`slot`) = 4
  ) done;
  IF v_ok <> v_chars THEN
    SELECT 'ABORT' AS status, 'not every testbot has four bags after the write' AS reason,
           v_ok AS ready_characters, v_chars AS testbot_characters;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: verification failed';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `character_inventory` ci
  JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
  JOIN `item_instance` ii ON ii.`guid` = ci.`item`
  WHERE ci.`bag` = 0 AND ci.`slot` BETWEEN 19 AND 22
    AND (ii.`itemEntry` <> 51258 OR ci.`item_template` <> 51258 OR ii.`owner_guid` <> ci.`guid`);
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'a testbot bag slot is still not entry 51258' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: leftover bag entry';
  END IF;

  SELECT COUNT(*), IFNULL(BIT_XOR(ci.`item`), 0), IFNULL(BIT_XOR(ci.`item_template`), 0),
         IFNULL(BIT_XOR(ci.`guid`), 0), IFNULL(BIT_XOR(ci.`slot`), 0), IFNULL(BIT_XOR(ci.`bag`), 0)
    INTO v_inv_count_2, v_inv_item_2, v_inv_template_2, v_inv_guid_2, v_inv_slot_2, v_inv_bag_2
  FROM `character_inventory` ci
  LEFT JOIN `tmp_testbot_chars` t ON t.`guid` = ci.`guid`
  WHERE t.`guid` IS NULL OR ci.`bag` <> 0 OR ci.`slot` < 19 OR ci.`slot` > 22;

  IF v_inv_count <> v_inv_count_2 OR v_inv_item <> v_inv_item_2 OR v_inv_template <> v_inv_template_2
     OR v_inv_guid <> v_inv_guid_2 OR v_inv_slot <> v_inv_slot_2 OR v_inv_bag <> v_inv_bag_2 THEN
    SELECT 'ABORT' AS status, 'inventory outside testbot bag slots 19-22 changed' AS reason;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: unrelated inventory changed';
  END IF;

  SELECT COUNT(*) INTO v_bad FROM `character_inventory` WHERE `bag` <> 0;
  IF v_bad <> v_content THEN
    SELECT 'ABORT' AS status, 'bag content row count changed' AS reason,
           v_content AS before_count, v_bad AS after_count;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: content rows changed';
  END IF;

  SELECT COUNT(*), IFNULL(BIT_XOR(ii.`guid`), 0), IFNULL(BIT_XOR(ii.`itemEntry`), 0)
    INTO v_inst_count_2, v_inst_guid_2, v_inst_entry_2
  FROM `item_instance` ii
  LEFT JOIN `testbot_bag_mig_20261020_replaced` r ON r.`item_guid` = ii.`guid`
  LEFT JOIN `testbot_bag_mig_20261020_inserted` i ON i.`item_guid` = ii.`guid`
  WHERE r.`item_guid` IS NULL AND i.`item_guid` IS NULL;

  IF v_inst_count <> v_inst_count_2 OR v_inst_guid <> v_inst_guid_2 OR v_inst_entry <> v_inst_entry_2 THEN
    SELECT 'ABORT' AS status, 'item_instance rows outside the migrated bags changed' AS reason;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: unrelated items changed';
  END IF;

  SELECT COUNT(*) INTO v_inst_after FROM `item_instance`;
  IF v_inst_after <> v_inst_before + v_new_instances THEN
    SELECT 'ABORT' AS status, 'item_instance count changed by an unexpected amount' AS reason,
           v_inst_before AS before_count, v_inst_after AS after_count, v_new_instances AS new_instances;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag migration aborted: item count mismatch';
  END IF;

  SELECT COUNT(*) INTO v_quivers
  FROM `testbot_bag_mig_20261020_replaced`
  WHERE `item_class` = 11 AND `item_subclass` = 2;
  SELECT COUNT(*) INTO v_pouches
  FROM `testbot_bag_mig_20261020_replaced`
  WHERE `item_class` = 11 AND `item_subclass` = 3;
  SELECT COUNT(*) INTO v_need FROM `testbot_bag_mig_20261020_inserted`;
  SELECT COUNT(*) INTO v_bad FROM `testbot_bag_mig_20261020_replaced`;

  INSERT INTO `testbot_bag_mig_20261020_applied`
    (`id`, `characters_updated`, `replaced_bags`, `inserted_bags`,
     `quivers_replaced`, `ammo_pouches_replaced`, `content_rows`)
  VALUES (1, v_chars, v_bad, v_need, v_quivers, v_pouches, v_content);

  COMMIT;
  DO RELEASE_LOCK('testbot_bag_mig_20261020');

  SELECT 'APPLIED' AS status, v_chars AS testbot_characters, v_accounts AS testbot_accounts,
         v_bad AS replaced_bags, v_need AS inserted_bags, v_quivers AS quivers_replaced,
         v_pouches AS ammo_pouches_replaced, v_content AS content_rows_unchanged;
END$$

DELIMITER ;

CALL `testbot_bag_mig_20261020_apply`();
