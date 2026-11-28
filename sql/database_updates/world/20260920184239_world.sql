-- Roadmap 14: Small Leather Collar (4813) is miscellaneous, not quest class.
-- Stack 200 and flags stay as-is (FFA bit already cleared separately).
UPDATE `item_template`
SET `class` = 15
WHERE `entry` = 4813
  AND `class` <> 15;
