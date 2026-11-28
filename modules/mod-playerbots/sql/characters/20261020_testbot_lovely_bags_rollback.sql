-- Rollback for 20261020_testbot_lovely_bags.sql.
--
-- Run once, by hand, while mangosd is stopped. Do not start mangosd between
-- this rollback and a later re-apply: item guids freed here sit below the
-- next guid the server would take from MAX(item_instance.guid)+1 only when
-- they were the highest guids, and a running server can reuse that range.
--
--   mysql --default-character-set=utf8 tw_char < 20261020_testbot_lovely_bags_rollback.sql
--
-- Restores the previous item entry on every bag the migration rewrote, using
-- the same item guid, so items stored in that bag stay where they are.
-- Deletes only the empty bags the migration inserted. Aborts when one of
-- those bags now has contents, or when a restored bag would be smaller than
-- an item slot still stored in it.
--
-- character_inventory is MyISAM. A crash after its rows change and before
-- COMMIT puts the InnoDB item entries back and leaves the applied marker in
-- place. Run this script again; do not start mangosd on that half-finished
-- rollback.
--
-- @allow_stale_online is the same switch as the apply script. Leave it at 0
-- unless mangosd is stopped and the online flag is left over from a crash.

SET @allow_stale_online = 0;

DROP PROCEDURE IF EXISTS `testbot_bag_mig_20261020_rollback`;

DELIMITER $$

CREATE PROCEDURE `testbot_bag_mig_20261020_rollback`()
SQL SECURITY INVOKER
proc: BEGIN
  DECLARE v_lock INT DEFAULT 0;
  DECLARE v_applied INT DEFAULT 0;
  DECLARE v_allow_online INT DEFAULT 0;
  DECLARE v_online INT DEFAULT 0;
  DECLARE v_acc_online INT DEFAULT 0;
  DECLARE v_bad INT DEFAULT 0;
  DECLARE v_content INT DEFAULT 0;
  DECLARE v_content_2 INT DEFAULT 0;
  DECLARE v_inv_count BIGINT DEFAULT 0;
  DECLARE v_inv_item BIGINT DEFAULT 0;
  DECLARE v_inv_template BIGINT DEFAULT 0;
  DECLARE v_inv_guid BIGINT DEFAULT 0;
  DECLARE v_inv_slot BIGINT DEFAULT 0;
  DECLARE v_inv_bag BIGINT DEFAULT 0;
  DECLARE v_inv_count_2 BIGINT DEFAULT 0;
  DECLARE v_inv_item_2 BIGINT DEFAULT 0;
  DECLARE v_inv_template_2 BIGINT DEFAULT 0;
  DECLARE v_inv_guid_2 BIGINT DEFAULT 0;
  DECLARE v_inv_slot_2 BIGINT DEFAULT 0;
  DECLARE v_inv_bag_2 BIGINT DEFAULT 0;
  DECLARE v_inst_count BIGINT DEFAULT 0;
  DECLARE v_inst_guid BIGINT DEFAULT 0;
  DECLARE v_inst_entry BIGINT DEFAULT 0;
  DECLARE v_inst_count_2 BIGINT DEFAULT 0;
  DECLARE v_inst_guid_2 BIGINT DEFAULT 0;
  DECLARE v_inst_entry_2 BIGINT DEFAULT 0;
  DECLARE v_replaced INT DEFAULT 0;
  DECLARE v_inserted INT DEFAULT 0;

  DECLARE EXIT HANDLER FOR SQLEXCEPTION
  BEGIN
    ROLLBACK;
    UPDATE `character_inventory` ci
      JOIN `testbot_bag_mig_20261020_replaced` r ON r.`item_guid` = ci.`item`
      JOIN `item_instance` ii ON ii.`guid` = ci.`item`
      SET ci.`item_template` = ii.`itemEntry`
      WHERE ci.`item_template` <> ii.`itemEntry`
        AND (ii.`itemEntry` = r.`old_entry` OR ii.`itemEntry` = 51258);
    DO RELEASE_LOCK('testbot_bag_mig_20261020');
    RESIGNAL;
  END;

  SET v_lock = GET_LOCK('testbot_bag_mig_20261020', 10);
  IF v_lock IS NULL OR v_lock <> 1 THEN
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag rollback aborted: lock not acquired';
  END IF;

  SELECT COUNT(*) INTO v_applied FROM `testbot_bag_mig_20261020_applied`;
  IF v_applied = 0 THEN
    DO RELEASE_LOCK('testbot_bag_mig_20261020');
    SELECT 'ALREADY_ROLLED_BACK' AS status;
    LEAVE proc;
  END IF;

  SELECT COUNT(*) INTO v_online
  FROM `characters` c
  JOIN `testbot_bag_mig_20261020_replaced` r ON r.`char_guid` = c.`guid`
  WHERE c.`online` <> 0;
  SELECT COUNT(*) INTO v_acc_online
  FROM `characters` c
  JOIN `testbot_bag_mig_20261020_inserted` i ON i.`char_guid` = c.`guid`
  WHERE c.`online` <> 0;
  SET v_online = v_online + v_acc_online;

  SELECT COUNT(*) INTO v_acc_online
  FROM `tw_logon`.`account` a
  JOIN `characters` c ON c.`account` = a.`id`
  JOIN (
    SELECT `char_guid` FROM `testbot_bag_mig_20261020_replaced`
    UNION
    SELECT `char_guid` FROM `testbot_bag_mig_20261020_inserted`
  ) bots ON bots.`char_guid` = c.`guid`
  WHERE a.`online` <> 0;

  SET v_allow_online = IFNULL(@allow_stale_online, 0);
  IF (v_online <> 0 OR v_acc_online <> 0) AND v_allow_online <> 1 THEN
    SELECT 'ABORT' AS status, 'a migrated testbot is marked online' AS reason,
           v_online AS characters_online, v_acc_online AS accounts_online;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag rollback aborted: online flag is set';
  END IF;

  START TRANSACTION;

  SELECT COUNT(*) INTO v_bad
  FROM `testbot_bag_mig_20261020_replaced` r
  LEFT JOIN `item_instance` ii ON ii.`guid` = r.`item_guid`
  WHERE ii.`guid` IS NULL
     OR ii.`owner_guid` <> r.`char_guid`
     OR ii.`count` <> 1
     OR (ii.`itemEntry` <> 51258 AND ii.`itemEntry` <> r.`old_entry`);
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'a replaced bag is missing or has an unexpected entry' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag rollback aborted: replaced bag row changed';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `testbot_bag_mig_20261020_replaced` r
  LEFT JOIN `character_inventory` ci ON ci.`item` = r.`item_guid`
  WHERE ci.`item` IS NULL
     OR ci.`guid` <> r.`char_guid`
     OR ci.`bag` <> 0
     OR ci.`slot` <> r.`slot`;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'a replaced bag is no longer in its recorded slot' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag rollback aborted: replaced bag moved';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `character_inventory` child
  JOIN `testbot_bag_mig_20261020_replaced` r ON r.`item_guid` = child.`bag`
  WHERE child.`slot` >= r.`old_container_slots` OR child.`slot` >= 36;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'a bag content slot would not fit the restored bag' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag rollback aborted: content would not fit';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `testbot_bag_mig_20261020_inserted` i
  JOIN `character_inventory` child ON child.`bag` = i.`item_guid`;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'an inserted bag now has contents' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag rollback aborted: inserted bag is not empty';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `testbot_bag_mig_20261020_inserted` i
  JOIN `item_instance` ii ON ii.`guid` = i.`item_guid`
  WHERE ii.`owner_guid` <> i.`char_guid` OR ii.`itemEntry` <> 51258 OR ii.`count` <> 1;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'an inserted bag item_instance changed' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag rollback aborted: inserted item changed';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `testbot_bag_mig_20261020_inserted` i
  JOIN `character_inventory` ci ON ci.`item` = i.`item_guid`
  WHERE ci.`guid` <> i.`char_guid` OR ci.`bag` <> 0 OR ci.`slot` <> i.`slot` OR ci.`item_template` <> 51258;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'an inserted bag is no longer in its recorded slot' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag rollback aborted: inserted bag moved';
  END IF;

  SELECT COUNT(*) INTO v_content FROM `character_inventory` WHERE `bag` <> 0;

  SELECT COUNT(*), IFNULL(BIT_XOR(ci.`item`), 0), IFNULL(BIT_XOR(ci.`item_template`), 0),
         IFNULL(BIT_XOR(ci.`guid`), 0), IFNULL(BIT_XOR(ci.`slot`), 0), IFNULL(BIT_XOR(ci.`bag`), 0)
    INTO v_inv_count, v_inv_item, v_inv_template, v_inv_guid, v_inv_slot, v_inv_bag
  FROM `character_inventory` ci
  LEFT JOIN `testbot_bag_mig_20261020_replaced` r ON r.`item_guid` = ci.`item`
  LEFT JOIN `testbot_bag_mig_20261020_inserted` i ON i.`item_guid` = ci.`item`
  WHERE r.`item_guid` IS NULL AND i.`item_guid` IS NULL;

  SELECT COUNT(*), IFNULL(BIT_XOR(ii.`guid`), 0), IFNULL(BIT_XOR(ii.`itemEntry`), 0)
    INTO v_inst_count, v_inst_guid, v_inst_entry
  FROM `item_instance` ii
  LEFT JOIN `testbot_bag_mig_20261020_replaced` r ON r.`item_guid` = ii.`guid`
  LEFT JOIN `testbot_bag_mig_20261020_inserted` i ON i.`item_guid` = ii.`guid`
  WHERE r.`item_guid` IS NULL AND i.`item_guid` IS NULL;

  UPDATE `item_instance` ii
    JOIN `testbot_bag_mig_20261020_replaced` r ON r.`item_guid` = ii.`guid`
    SET ii.`itemEntry` = r.`old_entry`
    WHERE ii.`itemEntry` = 51258;

  UPDATE `character_inventory` ci
    JOIN `testbot_bag_mig_20261020_replaced` r ON r.`item_guid` = ci.`item`
    SET ci.`item_template` = r.`old_entry`
    WHERE ci.`item_template` <> r.`old_entry`;

  DELETE ci
    FROM `character_inventory` ci
    JOIN `testbot_bag_mig_20261020_inserted` i ON i.`item_guid` = ci.`item`;

  DELETE ii
    FROM `item_instance` ii
    JOIN `testbot_bag_mig_20261020_inserted` i ON i.`item_guid` = ii.`guid`;

  SELECT COUNT(*) INTO v_bad
  FROM `testbot_bag_mig_20261020_replaced` r
  JOIN `item_instance` ii ON ii.`guid` = r.`item_guid`
  JOIN `character_inventory` ci ON ci.`item` = r.`item_guid`
  WHERE ii.`itemEntry` <> r.`old_entry` OR ci.`item_template` <> r.`old_entry`;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'a replaced bag did not return to its old entry' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag rollback aborted: restore verification failed';
  END IF;

  SELECT COUNT(*) INTO v_bad
  FROM `testbot_bag_mig_20261020_inserted` i
  LEFT JOIN `item_instance` ii ON ii.`guid` = i.`item_guid`
  LEFT JOIN `character_inventory` ci ON ci.`item` = i.`item_guid`
  WHERE ii.`guid` IS NOT NULL OR ci.`item` IS NOT NULL;
  IF v_bad <> 0 THEN
    SELECT 'ABORT' AS status, 'an inserted bag is still present' AS reason, v_bad AS rows_found;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag rollback aborted: inserted bag remains';
  END IF;

  SELECT COUNT(*) INTO v_content_2 FROM `character_inventory` WHERE `bag` <> 0;
  IF v_content <> v_content_2 THEN
    SELECT 'ABORT' AS status, 'bag content row count changed' AS reason,
           v_content AS before_count, v_content_2 AS after_count;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag rollback aborted: content rows changed';
  END IF;

  SELECT COUNT(*), IFNULL(BIT_XOR(ci.`item`), 0), IFNULL(BIT_XOR(ci.`item_template`), 0),
         IFNULL(BIT_XOR(ci.`guid`), 0), IFNULL(BIT_XOR(ci.`slot`), 0), IFNULL(BIT_XOR(ci.`bag`), 0)
    INTO v_inv_count_2, v_inv_item_2, v_inv_template_2, v_inv_guid_2, v_inv_slot_2, v_inv_bag_2
  FROM `character_inventory` ci
  LEFT JOIN `testbot_bag_mig_20261020_replaced` r ON r.`item_guid` = ci.`item`
  LEFT JOIN `testbot_bag_mig_20261020_inserted` i ON i.`item_guid` = ci.`item`
  WHERE r.`item_guid` IS NULL AND i.`item_guid` IS NULL;
  IF v_inv_count <> v_inv_count_2 OR v_inv_item <> v_inv_item_2 OR v_inv_template <> v_inv_template_2
     OR v_inv_guid <> v_inv_guid_2 OR v_inv_slot <> v_inv_slot_2 OR v_inv_bag <> v_inv_bag_2 THEN
    SELECT 'ABORT' AS status, 'inventory outside the migrated bags changed' AS reason;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag rollback aborted: unrelated inventory changed';
  END IF;

  SELECT COUNT(*), IFNULL(BIT_XOR(ii.`guid`), 0), IFNULL(BIT_XOR(ii.`itemEntry`), 0)
    INTO v_inst_count_2, v_inst_guid_2, v_inst_entry_2
  FROM `item_instance` ii
  LEFT JOIN `testbot_bag_mig_20261020_replaced` r ON r.`item_guid` = ii.`guid`
  LEFT JOIN `testbot_bag_mig_20261020_inserted` i ON i.`item_guid` = ii.`guid`
  WHERE r.`item_guid` IS NULL AND i.`item_guid` IS NULL;
  IF v_inst_count <> v_inst_count_2 OR v_inst_guid <> v_inst_guid_2 OR v_inst_entry <> v_inst_entry_2 THEN
    SELECT 'ABORT' AS status, 'item_instance rows outside the migrated bags changed' AS reason;
    SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT = 'testbot bag rollback aborted: unrelated items changed';
  END IF;

  SELECT COUNT(*) INTO v_replaced FROM `testbot_bag_mig_20261020_replaced`;
  SELECT COUNT(*) INTO v_inserted FROM `testbot_bag_mig_20261020_inserted`;

  DELETE FROM `testbot_bag_mig_20261020_applied` WHERE `id` = 1;
  COMMIT;

  DELETE FROM `testbot_bag_mig_20261020_replaced`;
  DELETE FROM `testbot_bag_mig_20261020_inserted`;
  DO RELEASE_LOCK('testbot_bag_mig_20261020');

  SELECT 'ROLLED_BACK' AS status, v_replaced AS restored_bags, v_inserted AS removed_empty_bags,
         v_content AS content_rows_unchanged;
END$$

DELIMITER ;

CALL `testbot_bag_mig_20261020_rollback`();
