-- Roadmap 14: remove mistaken ITEM_FLAG_PARTY_LOOT (0x800) from the
-- explicitly listed gathering/cooking/fashion items. Stack 200 stays.
-- Do not touch other flags bits, class, bag_family, or any other entries.
UPDATE `item_template`
SET `flags` = `flags` & ~2048
WHERE `entry` IN (774, 2318, 4813, 5465)
  AND (`flags` & 2048) <> 0;
