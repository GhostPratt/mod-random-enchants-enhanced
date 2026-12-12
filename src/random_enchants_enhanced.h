/*
 * mod-random-enchants-enhanced
 *
 * Based on mod-random-enchants (https://github.com/azerothcore/mod-random-enchants),
 * itself converted from an original LUA script. Extended to support up to five
 * random enchantments per item, an in-memory enchant pool and correct tier filtering.
 */

#ifndef MOD_RANDOM_ENCHANTS_ENHANCED_H
#define MOD_RANDOM_ENCHANTS_ENHANCED_H

#include "Chat.h"
#include "Configuration/Config.h"
#include "Item.h"
#include "Player.h"
#include "ScriptMgr.h"

#include <array>
#include <string>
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
        bool announceEnchants = true;
        bool listEnchantNames = true;
        uint8 maxEnchants = MAX_RANDOM_ENCHANTS;
        std::array<float, MAX_RANDOM_ENCHANTS> chance = { 70.0f, 65.0f, 60.0f, 50.0f, 40.0f };
        std::array<EnchantmentSlot, MAX_RANDOM_ENCHANTS> slots = {
            PERM_ENCHANTMENT_SLOT, TEMP_ENCHANTMENT_SLOT, BONUS_ENCHANTMENT_SLOT,
            PROP_ENCHANTMENT_SLOT_0, PROP_ENCHANTMENT_SLOT_1 };
    };

    Config& GetConfig();
    void LoadConfig();
    void LoadEnchantPool();

    void RollPossibleEnchant(Player* player, Item* item);
    [[nodiscard]] uint32 GetRandEnchantment(Item* item, std::vector<uint32> const& alreadyChosen);
    [[nodiscard]] uint8 RollTier(uint32 itemQuality);
}

#endif // MOD_RANDOM_ENCHANTS_ENHANCED_H
