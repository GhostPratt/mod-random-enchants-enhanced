/*
 * mod-random-enchants-enhanced
 *
 * Based on mod-random-enchants (https://github.com/azerothcore/mod-random-enchants),
 * itself converted from an original LUA script. Extended to support up to five
 * random enchantments per item, an in-memory enchant pool and correct tier filtering.
 */

#ifndef MOD_RANDOM_ENCHANTS_ENHANCED_H
#define MOD_RANDOM_ENCHANTS_ENHANCED_H

// Other modules (mod-levelup) test this to know RollLevelUpReward exists.
// Older copies of this header do not define it.
#define RANDOM_ENCHANTS_ENHANCED_LEVELUP_REWARD 1

#include "Chat.h"
#include "Configuration/Config.h"
#include "Item.h"
#include "Player.h"
#include "ScriptMgr.h"

#include <array>
#include <string>
#include <unordered_set>
#include <vector>

namespace RandomEnchantsEnhanced
{
    // Hard upper bound of the module (the item field layout offers no more sensible slots).
    constexpr uint8 MAX_RANDOM_ENCHANTS = 5;

    enum EnchantClass : uint8
    {
        ENCHANT_CLASS_ANY    = 0,
        ENCHANT_CLASS_WEAPON = 1,
        ENCHANT_CLASS_ARMOR  = 2
    };

    struct PoolEntry
    {
        uint32 enchantId;
        EnchantClass itemClass;
        int32 exclusiveSubClass; // -1 = any sub class
    };

    struct Config
    {
        bool enable = true;
        bool announceOnLogin = true;
        std::string loginMessage;
        bool onLoot = true;
        bool onCreate = true;
        bool onQuestReward = true;
        bool onGroupRoll = true;
        bool onVendorPurchase = false;
        bool onAuctionPurchase = false;
        bool onLevelUpReward = false;
        bool announceEnchants = true;
        bool listEnchantNames = true;
        uint8 maxEnchants = MAX_RANDOM_ENCHANTS;
        std::array<float, MAX_RANDOM_ENCHANTS> chance = { 70.0f, 65.0f, 60.0f, 50.0f, 40.0f };
        std::array<EnchantmentSlot, MAX_RANDOM_ENCHANTS> slots = {
            PERM_ENCHANTMENT_SLOT, TEMP_ENCHANTMENT_SLOT, BONUS_ENCHANTMENT_SLOT,
            PROP_ENCHANTMENT_SLOT_0, PROP_ENCHANTMENT_SLOT_1 };
        // Auction sellers whose items roll when won (OnAuctionPurchase).
        std::unordered_set<uint32> auctionSellerGuids;    // character low GUIDs (AH Bot Plus + AuctionSellerGUIDs)
        std::unordered_set<uint32> auctionSellerAccounts; // account ids
    };

    Config& GetConfig();
    void LoadConfig();
    void LoadEnchantPool();

    // Items won at auction from an allowed seller, waiting to be taken from mail.
    void LoadPendingAuctionItems();
    [[nodiscard]] bool IsAllowedAuctionSeller(ObjectGuid owner);
    void MarkPendingAuctionItem(ObjectGuid::LowType itemGuid);
    // Removes the in-memory mark and returns whether there was one.
    [[nodiscard]] bool TakePendingAuctionItem(ObjectGuid::LowType itemGuid);

    void RollPossibleEnchant(Player* player, Item* item);
    // For mod-levelup. Rolls a level-up reward that is in the player's bags, or one
    // that was created for mailing and is not stored. Rolling an item that is not
    // stored has no effect on the player's stats or item save queue. Does nothing
    // unless RandomEnchants.Enable and RandomEnchants.OnLevelUpReward are on.
    void RollLevelUpReward(Player* player, Item* item, bool announce);
    [[nodiscard]] uint32 GetRandEnchantment(Item* item, std::vector<uint32> const& alreadyChosen);
    [[nodiscard]] uint8 RollTier(uint32 itemQuality);
}

#endif // MOD_RANDOM_ENCHANTS_ENHANCED_H
