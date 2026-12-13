# ![logo](https://raw.githubusercontent.com/azerothcore/azerothcore.github.io/master/images/logo-github.png) AzerothCore

## mod-random-enchants-enhanced

Random enchantments on items a player receives, with support for **up to five enchants per item**.

Based on [azerothcore/mod-random-enchants](https://github.com/azerothcore/mod-random-enchants)
(itself converted from an original LUA script). Same idea, same enchant table, more slots.

## What this does

Whenever a player receives a weapon or armor piece (quality Common through Legendary) from:

- loot (creatures, chests, containers, ...)
- a group loot roll
- a quest reward
- a profession craft
- a vendor purchase (off by default; makes every vendor purchase non-refundable, see below)
- an auction house purchase from an allowed seller (off by default; rolls when the item is taken from the mailbox, see below)
- a level-up reward from mod-levelup (off by default; also rolls rewards mailed because the bags were full, see below)

the module rolls for random enchantments. Each roll only happens if the previous one succeeded,
so an item can end up with 0 to 5 enchants. The item's quality decides which tier of enchant is
drawn from the `item_enchantment_random_tiers` table (grey/white items roll low tiers, epics and
legendaries roll high tiers). The player gets a chat message listing what the item received.

### Differences from the original module

- Up to 5 enchants per item (`RandomEnchants.MaxEnchants`, `EnchantChance1`..`EnchantChance5`).
- The enchantment slots used are configurable (`RandomEnchants.Slots`).
- The enchant pool is loaded into memory at startup instead of running an `ORDER BY RAND()`
  query for every enchant. `.reload config` reloads both the config and the pool.
- Tier / class / sub-class filtering actually works. The original query's `WHERE` clause was
  broken by operator precedence, which is why white items could receive tier 4 enchants.
- Duplicate enchants on one item are avoided. If a tier has nothing usable for an item, lower
  tiers are tried before giving up.
- Enchant ids are validated against `SpellItemEnchantment.dbc` at load time.
- The chat message can list the names of the applied enchants.
- The SQL file lives in `data/sql/db-world/base/` so AzerothCore's DB updater imports it
  automatically.

## Enchantment slots

An item has 12 enchantment slots. The core uses them for specific purposes, so the choice of
slots is a trade-off between "shown in the tooltip" and "safe from being overwritten":

| Slot | Core usage | Notes |
|-----:|------------|-------|
| 0 | permanent enchant | Shown in the tooltip. Replaced if the player applies a real enchant. |
| 1 | temporary enchant | Shown in the tooltip. Replaced by weapon oils, sharpening stones, poisons. |
| 2-4 | gem sockets | Lost when a gem is socketed. Not recommended. |
| 5 | socket bonus | Shown in the tooltip. Reset when the item is gemmed. |
| 6 | prismatic socket | Replaced by a belt buckle / extra socket enchant. |
| 7-11 | random property | Never touched by the player. Slots already used by an item's random suffix ("of the Bear") are skipped automatically. |

The default is `0,1,5,7,8`: the three slots the original module used, plus two random-property
slots. Slots 0, 1 and 5 are known to display in the client tooltip. Enchants in slots 6-11 are
applied by the server (stats show on the character sheet), but whether the 3.3.5 client renders
them in the item tooltip has not been verified. If you find the tooltip does not show them,
try `0,1,5,6,2` instead. Item links in chat only ever carry slot 0, regardless of configuration.

## Configuration

See `conf/random_enchants_enhanced.conf.dist`. Every option is prefixed `RandomEnchants.` so an
existing `random_enchants.conf` from the original module can be reused as a starting point.

| Option | Default | Description |
|--------|---------|-------------|
| `Enable` | 1 | Enable the module |
| `AnnounceOnLogin` / `OnLoginMessage` | 1 | Login message |
| `OnLoot`, `OnCreate`, `OnQuestReward`, `OnGroupRoll` | 1 | Which item sources roll for enchants |
| `OnVendorPurchase` | 0 | Roll on weapons and armor bought from vendors (any currency). Makes every vendor purchase non-refundable |
| `OnAuctionPurchase` | 0 | Roll on weapons and armor won at auction from an allowed seller, when taken from mail |
| `AuctionSellerGUIDs` | empty | Extra allowed seller characters, comma-separated GUIDs |
| `AuctionSellerAccounts` | empty | Extra allowed seller accounts, comma-separated IDs |
| `OnLevelUpReward` | 0 | Roll on weapon and armor rewards from mod-levelup, in the bags or mailed |
| `MaxEnchants` | 5 | Upper limit of enchants per item (1-5) |
| `EnchantChance1`..`EnchantChance5` | 70, 65, 60, 50, 40 | Percent chance for the Nth enchant, rolled only if the previous one landed |
| `Slots` | `0,1,5,7,8` | Enchantment slots to fill, in order |
| `AnnounceEnchants` | 1 | Chat message when an item gets enchanted |
| `ListEnchantNames` | 1 | Include the enchant names in that message |

### Vendor purchases

While `OnVendorPurchase` is on, nothing bought from a vendor can be refunded. That covers every
purchase, not only gear: heirlooms, mounts and pets bought with emblems, honor or arena points
too. Otherwise a player could buy an item, refund it when it rolled badly and buy it again,
which would make rerolls free. The refund is removed before the roll, whether or not an enchant
lands. Items bought for gold alone are never refundable in the core anyway.

Buyback never rolls. Bots that buy from vendors roll the same way as players.

### Auction purchases

While `OnAuctionPurchase` is on, weapons and armor won at the auction house roll, but only when
an **allowed seller** listed them. Allowed sellers are:

- the AH Bot Plus characters (`AuctionHouseBot.GUIDs` of
  [mod-ah-bot-plus](https://github.com/NathanHandley/mod-ah-bot-plus)), always included when
  that module is installed
- the characters in `AuctionSellerGUIDs`
- every character on the accounts in `AuctionSellerAccounts`

Items other players sell never roll.

The item is marked when the auction is won (buyout or winning bid, also while the buyer is
offline) and rolls when the buyer takes it out of the mailbox. In the listing and in the mail
it is still the plain item.

Each win rolls once. Mailing the item on does not roll it again. If an allowed seller lists it
again and it is won again, it rolls again.

Any enchant already on the item in a slot the module fills (for example a profession enchant in
slot 0) may be overwritten.

Taking a marked item while the setting is off removes the mark without rolling. Marks still in
the mail are kept, and roll if the setting is on again by the time the item is taken.

Pending rolls live in the characters database table `mod_random_enchants_pending`
(`data/sql/db-characters/base/`), applied by the DB updater. At startup, rows whose item is no
longer in any mail are deleted.

### Level-up rewards

[mod-levelup](https://github.com/GhostPratt/mod-levelup) gives a random item on each level
change. While `OnLevelUpReward` is on, a weapon or armor reward rolls like loot.

A reward that lands in the bags rolls there and is announced as usual.

When mod-levelup mails the reward (or the part of a stack that did not fit) because the bags are
full, the item rolls before it is mailed. Its enchants show in the mail, and no enchant message
is sent.

Bots' rewards roll too.

The setting needs mod-levelup built in the same source tree. Without it, the setting does
nothing. mod-levelup still builds without this module, and with an older copy of it; its
rewards then do not roll.

## Installation

1. Clone this module into the `modules` directory of your AzerothCore source:
   `git clone https://github.com/<you>/mod-random-enchants-enhanced.git`
2. Re-run cmake and build. The `item_enchantment_random_tiers` table is created and filled by
   the DB updater on the next worldserver start (or import `data/sql/db-world/base/*.sql` by hand).
   The characters table `mod_random_enchants_pending` is created by the updater too (or import
   `data/sql/db-characters/base/*.sql` by hand).
3. Copy `conf/random_enchants_enhanced.conf.dist` to your config directory as
   `random_enchants_enhanced.conf` and adjust as needed.

If you are migrating from the original module, remove it first. Both use the same table and
the same config keys, and running both would enchant every item twice.

## Credits

- [azerothcore/mod-random-enchants](https://github.com/azerothcore/mod-random-enchants) and the
  author of the original LUA script.
- AzerothCore: [repository](https://github.com/azerothcore) - [website](http://azerothcore.org/) - [discord chat community](https://discord.gg/PaqQRkd)
