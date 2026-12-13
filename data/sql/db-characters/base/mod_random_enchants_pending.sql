CREATE TABLE IF NOT EXISTS `mod_random_enchants_pending` (
    `item_guid` INT UNSIGNED NOT NULL COMMENT 'Item won at auction, waiting to be taken from mail',
    `created`   TIMESTAMP    NOT NULL DEFAULT CURRENT_TIMESTAMP,
    PRIMARY KEY (`item_guid`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
