/*
 * mod-random-enchants-enhanced
 *
 * Based on mod-random-enchants (https://github.com/azerothcore/mod-random-enchants),
 * itself converted from an original LUA script. Extended to support up to five
 * random enchantments per item, an in-memory enchant pool and correct tier filtering.
 */

#include "random_enchants_enhanced.h"

#include "AuctionHouseMgr.h"
#include "CharacterCache.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "StringConvert.h"
#include "Tokenize.h"

#include <algorithm>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace RandomEnchantsEnhanced
{
    namespace
    {
        Config s_config;

        // tier (1-5) -> candidate enchants
        std::unordered_map<uint8, std::vector<PoolEntry>> s_pool;

        // Low GUIDs of items won at auction that roll when taken from mail.
        // The take hook can run on several map threads at once (bot mail
        // takes), so every access goes through s_pendingLock.
        std::mutex s_pendingLock;
        std::unordered_set<ObjectGuid::LowType> s_pending;

        constexpr uint8 MIN_TIER = 1;
        constexpr uint8 MAX_TIER = 5;

        bool IsPropSlot(EnchantmentSlot slot)
        {
            return slot >= PROP_ENCHANTMENT_SLOT_0 && slot < MAX_ENCHANTMENT_SLOT;
        }

        bool IsSocketSlot(EnchantmentSlot slot)
        {
            return slot >= SOCK_ENCHANTMENT_SLOT && slot <= SOCK_ENCHANTMENT_SLOT_3;
        }

        std::string SlotList(std::array<EnchantmentSlot, MAX_RANDOM_ENCHANTS> const& slots, uint8 count)
        {
            std::string out;
            for (uint8 i = 0; i < count; ++i)
            {
                if (!out.empty())
                    out += ",";
                out += std::to_string(uint32(slots[i]));
            }
            return out;
        }

        // Parses a comma separated list of ids (character GUIDs or account ids).
        // 0 is skipped: it is AH Bot Plus's "none" value and never a real id.
        void ParseIdList(std::string_view key, std::string const& value, std::unordered_set<uint32>& out)
        {
            for (std::string_view token : Acore::Tokenize(value, ',', false))
            {
                while (!token.empty() && (token.front() == ' ' || token.front() == '\t'))
                    token.remove_prefix(1);
                while (!token.empty() && (token.back() == ' ' || token.back() == '\t'))
                    token.remove_suffix(1);

                if (token.empty())
                    continue;

                Optional<uint32> id = Acore::StringTo<uint32>(token);
                if (!id)
                {
                    LOG_ERROR("module", "{} contains invalid entry '{}', ignoring it.", key, token);
                    continue;
                }

                if (*id)
                    out.insert(*id);
            }
        }

        // Mirrors the item checks in RollPossibleEnchant: only weapons and
        // armor of a recognised quality are enchanted.
        bool IsEnchantableTemplate(ItemTemplate const* proto)
        {
            if (!proto)
                return false;
            if (proto->Quality < ITEM_QUALITY_NORMAL || proto->Quality > ITEM_QUALITY_LEGENDARY)
                return false;
            return proto->Class == ITEM_CLASS_WEAPON || proto->Class == ITEM_CLASS_ARMOR;
        }

        std::string GetItemName(Player* player, Item* item)
        {
            ItemTemplate const* temp = item->GetTemplate();
            std::string name = temp->Name1;
            if (ItemLocale const* il = sObjectMgr->GetItemLocale(temp->ItemId))
                ObjectMgr::GetLocaleString(il->Name, player->GetSession()->GetSessionDbLocaleIndex(), name);
            return name;
        }

        std::string GetEnchantName(Player* player, uint32 enchantId)
        {
            SpellItemEnchantmentEntry const* entry = sSpellItemEnchantmentStore.LookupEntry(enchantId);
            if (!entry)
                return std::to_string(enchantId);

            LocaleConstant loc = player->GetSession()->GetSessionDbLocaleIndex();
            char const* text = entry->description[loc];
            if (!text || !*text)
                text = entry->description[DEFAULT_LOCALE];
            if (!text || !*text)
                return std::to_string(enchantId);
            return text;
        }

        // Resolve the slot an enchant should actually land in. Random-property
        // slots may already be occupied by the item's random suffix/property, in
        // which case the next free one is used. Returns MAX_ENCHANTMENT_SLOT when
        // nothing suitable is available.
        EnchantmentSlot ResolveSlot(Item* item, EnchantmentSlot wanted, std::vector<EnchantmentSlot> const& used)
        {
            auto isUsed = [&](EnchantmentSlot s) { return std::find(used.begin(), used.end(), s) != used.end(); };

            if (!IsPropSlot(wanted))
                return isUsed(wanted) ? MAX_ENCHANTMENT_SLOT : wanted;

            for (uint8 s = wanted; s < MAX_ENCHANTMENT_SLOT; ++s)
            {
                EnchantmentSlot slot = EnchantmentSlot(s);
                if (!isUsed(slot) && !item->GetEnchantmentId(slot))
                    return slot;
            }

            for (uint8 s = PROP_ENCHANTMENT_SLOT_0; s < wanted; ++s)
            {
                EnchantmentSlot slot = EnchantmentSlot(s);
                if (!isUsed(slot) && !item->GetEnchantmentId(slot))
                    return slot;
            }

            return MAX_ENCHANTMENT_SLOT;
        }
    }

    Config& GetConfig()
    {
        return s_config;
    }

    void LoadConfig()
    {
        Config cfg;

        cfg.enable          = sConfigMgr->GetOption<bool>("RandomEnchants.Enable", true);
        cfg.announceOnLogin = sConfigMgr->GetOption<bool>("RandomEnchants.AnnounceOnLogin", true);
        cfg.loginMessage    = sConfigMgr->GetOption<std::string>("RandomEnchants.OnLoginMessage", "This server is running a RandomEnchants Module.");
        cfg.onLoot          = sConfigMgr->GetOption<bool>("RandomEnchants.OnLoot", true);
        cfg.onCreate        = sConfigMgr->GetOption<bool>("RandomEnchants.OnCreate", true);
        cfg.onQuestReward   = sConfigMgr->GetOption<bool>("RandomEnchants.OnQuestReward", true);
        cfg.onGroupRoll     = sConfigMgr->GetOption<bool>("RandomEnchants.OnGroupRoll", true);
        cfg.onVendorPurchase = sConfigMgr->GetOption<bool>("RandomEnchants.OnVendorPurchase", false);
        cfg.onAuctionPurchase = sConfigMgr->GetOption<bool>("RandomEnchants.OnAuctionPurchase", false);
        cfg.onLevelUpReward = sConfigMgr->GetOption<bool>("RandomEnchants.OnLevelUpReward", false);
        cfg.announceEnchants = sConfigMgr->GetOption<bool>("RandomEnchants.AnnounceEnchants", true);
        cfg.listEnchantNames = sConfigMgr->GetOption<bool>("RandomEnchants.ListEnchantNames", true);

        uint32 maxEnchants = sConfigMgr->GetOption<uint32>("RandomEnchants.MaxEnchants", MAX_RANDOM_ENCHANTS);
        if (maxEnchants < 1 || maxEnchants > MAX_RANDOM_ENCHANTS)
        {
            LOG_WARN("module", "RandomEnchants.MaxEnchants = {} is out of range (1-{}), clamping.", maxEnchants, MAX_RANDOM_ENCHANTS);
            maxEnchants = std::clamp<uint32>(maxEnchants, 1, MAX_RANDOM_ENCHANTS);
        }
        cfg.maxEnchants = uint8(maxEnchants);

        std::array<float, MAX_RANDOM_ENCHANTS> const defaultChance = { 70.0f, 65.0f, 60.0f, 50.0f, 40.0f };
        for (uint8 i = 0; i < MAX_RANDOM_ENCHANTS; ++i)
            cfg.chance[i] = sConfigMgr->GetOption<float>("RandomEnchants.EnchantChance" + std::to_string(i + 1), defaultChance[i]);

        // Slots: comma separated list of EnchantmentSlot indices, in roll order.
        std::string slotStr = sConfigMgr->GetOption<std::string>("RandomEnchants.Slots", "0,1,5,7,8");
        uint8 slotCount = 0;
        for (std::string_view token : Acore::Tokenize(slotStr, ',', false))
        {
            Optional<uint32> value = Acore::StringTo<uint32>(token);
            if (!value || *value >= MAX_ENCHANTMENT_SLOT)
            {
                LOG_ERROR("module", "RandomEnchants.Slots contains invalid entry '{}' (expected 0-{}), ignoring it.", token, MAX_ENCHANTMENT_SLOT - 1);
                continue;
            }

            EnchantmentSlot slot = EnchantmentSlot(*value);
            bool duplicate = false;
            for (uint8 i = 0; i < slotCount; ++i)
                if (cfg.slots[i] == slot)
                    duplicate = true;

            if (duplicate)
            {
                LOG_ERROR("module", "RandomEnchants.Slots lists slot {} more than once, ignoring the duplicate.", *value);
                continue;
            }

            if (IsSocketSlot(slot))
                LOG_WARN("module", "RandomEnchants.Slots uses gem socket slot {}; enchants there are lost when a player sockets a gem.", *value);

            if (slotCount >= MAX_RANDOM_ENCHANTS)
            {
                LOG_WARN("module", "RandomEnchants.Slots lists more than {} slots, ignoring slot {}.", MAX_RANDOM_ENCHANTS, *value);
                continue;
            }

            cfg.slots[slotCount++] = slot;
        }

        if (slotCount == 0)
        {
            LOG_ERROR("module", "RandomEnchants.Slots has no valid entries, falling back to 0,1,5,7,8.");
            cfg.slots = { PERM_ENCHANTMENT_SLOT, TEMP_ENCHANTMENT_SLOT, BONUS_ENCHANTMENT_SLOT, PROP_ENCHANTMENT_SLOT_0, PROP_ENCHANTMENT_SLOT_1 };
            slotCount = MAX_RANDOM_ENCHANTS;
        }

        if (cfg.maxEnchants > slotCount)
        {
            LOG_WARN("module", "RandomEnchants.MaxEnchants = {} but only {} slots configured, using {}.", cfg.maxEnchants, slotCount, slotCount);
            cfg.maxEnchants = slotCount;
        }

        // Allowed auction sellers: the AH Bot Plus characters plus the module's own lists.
        // AuctionHouseBot.GUIDs is read quietly, mod-ah-bot-plus may not be installed.
        ParseIdList("RandomEnchants.AuctionSellerGUIDs", sConfigMgr->GetOption<std::string>("RandomEnchants.AuctionSellerGUIDs", ""), cfg.auctionSellerGuids);
        ParseIdList("AuctionHouseBot.GUIDs", sConfigMgr->GetOption<std::string>("AuctionHouseBot.GUIDs", "", false), cfg.auctionSellerGuids);
        ParseIdList("RandomEnchants.AuctionSellerAccounts", sConfigMgr->GetOption<std::string>("RandomEnchants.AuctionSellerAccounts", ""), cfg.auctionSellerAccounts);

        s_config = cfg;

        LOG_INFO("module", "RandomEnchants: enabled={}, maxEnchants={}, slots=[{}], levelUpReward={}, auctionPurchase={}, auctionSellers={} characters / {} accounts",
            cfg.enable, cfg.maxEnchants, SlotList(cfg.slots, cfg.maxEnchants), cfg.onLevelUpReward,
            cfg.onAuctionPurchase, cfg.auctionSellerGuids.size(), cfg.auctionSellerAccounts.size());
    }

    void LoadEnchantPool()
    {
        uint32 oldMSTime = getMSTime();
        s_pool.clear();

        QueryResult result = WorldDatabase.Query("SELECT `enchantID`, `tier`, `class`, `exclusiveSubClass` FROM `item_enchantment_random_tiers`");
        if (!result)
        {
            LOG_WARN("module", ">> Loaded 0 random enchantments. Table `item_enchantment_random_tiers` is empty or missing.");
            return;
        }

        uint32 count = 0;
        uint32 skipped = 0;
        do
        {
            Field* fields = result->Fetch();

            uint32 enchantId = fields[0].Get<uint32>();
            uint32 tier = fields[1].Get<uint32>();
            std::string className = fields[2].Get<std::string>();
            int32 exclusiveSubClass = fields[3].IsNull() ? -1 : fields[3].Get<int32>();

            if (!sSpellItemEnchantmentStore.LookupEntry(enchantId))
            {
                LOG_ERROR("module", "item_enchantment_random_tiers: enchantID {} does not exist in SpellItemEnchantment.dbc, skipped.", enchantId);
                ++skipped;
                continue;
            }

            if (tier < MIN_TIER || tier > MAX_TIER)
            {
                LOG_ERROR("module", "item_enchantment_random_tiers: enchantID {} has invalid tier {} (expected {}-{}), skipped.", enchantId, tier, MIN_TIER, MAX_TIER);
                ++skipped;
                continue;
            }

            EnchantClass itemClass;
            if (className == "ANY")
                itemClass = ENCHANT_CLASS_ANY;
            else if (className == "WEAPON")
                itemClass = ENCHANT_CLASS_WEAPON;
            else if (className == "ARMOR")
                itemClass = ENCHANT_CLASS_ARMOR;
            else
            {
                LOG_ERROR("module", "item_enchantment_random_tiers: enchantID {} has unknown class '{}' (expected ANY, WEAPON or ARMOR), skipped.", enchantId, className);
                ++skipped;
                continue;
            }

            s_pool[uint8(tier)].push_back({ enchantId, itemClass, exclusiveSubClass });
            ++count;
        } while (result->NextRow());

        LOG_INFO("module", ">> Loaded {} random enchantments ({} skipped) in {} ms", count, skipped, GetMSTimeDiffToNow(oldMSTime));
    }

    void LoadPendingAuctionItems()
    {
        // Drop marks whose item is no longer in any mail: already taken, mail
        // expired or deleted, character deleted. Runs whatever the settings
        // are, so marks still in the mail survive while the source is off.
        CharacterDatabase.DirectExecute("DELETE p FROM `mod_random_enchants_pending` p LEFT JOIN `mail_items` mi ON mi.item_guid = p.item_guid WHERE mi.item_guid IS NULL");

        QueryResult result = CharacterDatabase.Query("SELECT `item_guid` FROM `mod_random_enchants_pending`");

        uint32 count = 0;
        {
            std::lock_guard<std::mutex> guard(s_pendingLock);
            s_pending.clear();

            if (result)
            {
                do
                {
                    s_pending.insert(result->Fetch()[0].Get<uint32>());
                    ++count;
                } while (result->NextRow());
            }
        }

        LOG_INFO("module", ">> Loaded {} pending auction enchant rolls", count);
    }

    bool IsAllowedAuctionSeller(ObjectGuid owner)
    {
        Config const& cfg = GetConfig();

        if (cfg.auctionSellerGuids.count(owner.GetCounter()))
            return true;

        if (cfg.auctionSellerAccounts.empty())
            return false;

        // Works for offline owners too.
        uint32 accountId = sCharacterCache->GetCharacterAccountIdByGuid(owner);
        return accountId && cfg.auctionSellerAccounts.count(accountId);
    }

    void MarkPendingAuctionItem(ObjectGuid::LowType itemGuid)
    {
        {
            std::lock_guard<std::mutex> guard(s_pendingLock);
            s_pending.insert(itemGuid);
        }

        // Synchronous on purpose: the core commits the won mail only after the
        // hook returns, so the row always reaches the DB before the mail does.
        CharacterDatabase.DirectExecute("INSERT IGNORE INTO `mod_random_enchants_pending` (`item_guid`) VALUES ({})", itemGuid);
    }

    bool TakePendingAuctionItem(ObjectGuid::LowType itemGuid)
    {
        std::lock_guard<std::mutex> guard(s_pendingLock);
        return s_pending.erase(itemGuid) > 0;
    }

    uint8 RollTier(uint32 itemQuality)
    {
        int32 rarityRoll = -1;

        switch (itemQuality)
        {
            case ITEM_QUALITY_POOR:
                rarityRoll = int32(rand_norm() * 25);
                break;
            case ITEM_QUALITY_NORMAL:
                rarityRoll = int32(rand_norm() * 50);
                break;
            case ITEM_QUALITY_UNCOMMON:
                rarityRoll = 45 + int32(rand_norm() * 20);
                break;
            case ITEM_QUALITY_RARE:
                rarityRoll = 65 + int32(rand_norm() * 15);
                break;
            case ITEM_QUALITY_EPIC:
                rarityRoll = 80 + int32(rand_norm() * 14);
                break;
            case ITEM_QUALITY_LEGENDARY:
                rarityRoll = 93;
                break;
            default:
                return 0;
        }

        if (rarityRoll <= 44)
            return 1;
        if (rarityRoll <= 64)
            return 2;
        if (rarityRoll <= 79)
            return 3;
        if (rarityRoll <= 92)
            return 4;
        return 5;
    }

    uint32 GetRandEnchantment(Item* item, std::vector<uint32> const& alreadyChosen)
    {
        ItemTemplate const* proto = item->GetTemplate();

        EnchantClass itemClass;
        switch (proto->Class)
        {
            case ITEM_CLASS_WEAPON:
                itemClass = ENCHANT_CLASS_WEAPON;
                break;
            case ITEM_CLASS_ARMOR:
                itemClass = ENCHANT_CLASS_ARMOR;
                break;
            default:
                return 0;
        }

        uint8 tier = RollTier(proto->Quality);
        if (!tier)
            return 0;

        std::vector<uint32> candidates;

        // Fall back to lower tiers when the rolled tier offers nothing for this item.
        for (uint8 t = tier; t >= MIN_TIER && candidates.empty(); --t)
        {
            auto itr = s_pool.find(t);
            if (itr == s_pool.end())
                continue;

            for (PoolEntry const& entry : itr->second)
            {
                if (entry.itemClass != ENCHANT_CLASS_ANY && entry.itemClass != itemClass)
                    continue;
                if (entry.exclusiveSubClass >= 0 && uint32(entry.exclusiveSubClass) != proto->SubClass)
                    continue;
                if (std::find(alreadyChosen.begin(), alreadyChosen.end(), entry.enchantId) != alreadyChosen.end())
                    continue;

                candidates.push_back(entry.enchantId);
            }
        }

        if (candidates.empty())
            return 0;

        return candidates[urand(0, uint32(candidates.size()) - 1)];
    }

    namespace
    {
        // The roll itself. `stored` says whether the item is in the player's
        // inventory; `announce` allows the chat lines (still under AnnounceEnchants).
        void RollEnchants(Player* player, Item* item, bool stored, bool announce)
        {
            Config const& cfg = s_config;

            ItemTemplate const* proto = item->GetTemplate();
            if (!proto)
                return;

            // Only weapons and armor of a recognised quality are enchanted.
            if (proto->Quality < ITEM_QUALITY_NORMAL || proto->Quality > ITEM_QUALITY_LEGENDARY)
                return;
            if (proto->Class != ITEM_CLASS_WEAPON && proto->Class != ITEM_CLASS_ARMOR)
                return;

            std::vector<uint32> chosen;
            std::vector<EnchantmentSlot> usedSlots;
            std::vector<std::pair<EnchantmentSlot, uint32>> applied;

            for (uint8 i = 0; i < cfg.maxEnchants; ++i)
            {
                // Each additional enchant is only rolled when the previous one landed.
                if (rand_chance() >= cfg.chance[i])
                    break;

                EnchantmentSlot slot = ResolveSlot(item, cfg.slots[i], usedSlots);
                if (slot == MAX_ENCHANTMENT_SLOT)
                    break;

                uint32 enchantId = GetRandEnchantment(item, chosen);
                if (!enchantId)
                    break;

                chosen.push_back(enchantId);
                usedSlots.push_back(slot);

                if (stored)
                {
                    player->ApplyEnchantment(item, slot, false);
                    item->SetEnchantment(slot, enchantId, 0, 0);
                    player->ApplyEnchantment(item, slot, true);
                }
                else
                {
                    // An item that is not stored counts as equipped (m_slot is 0), so
                    // ApplyEnchantment would put the enchant's stats on the player, and
                    // SetEnchantment would queue the item for the inventory save and
                    // send an enchant log for an item the client does not have. Write
                    // the fields SetEnchantment writes and nothing else. The item is
                    // ITEM_NEW, so the caller's SaveToDB stores them.
                    uint16 base = ITEM_FIELD_ENCHANTMENT_1_1 + slot * MAX_ENCHANTMENT_OFFSET;
                    item->SetUInt32Value(base + ENCHANTMENT_ID_OFFSET, enchantId);
                    item->SetUInt32Value(base + ENCHANTMENT_DURATION_OFFSET, 0);
                    item->SetUInt32Value(base + ENCHANTMENT_CHARGES_OFFSET, 0);
                }

                applied.emplace_back(slot, enchantId);
            }

            if (applied.empty() || !announce || !cfg.announceEnchants)
                return;

            ChatHandler handler(player->GetSession());
            std::string itemName = GetItemName(player, item);

            if (applied.size() == 1)
                handler.PSendSysMessage("Newly acquired |cffFF0000{}|r has received |cffFF0000 1 |rrandom enchantment!", itemName);
            else
                handler.PSendSysMessage("Newly acquired |cffFF0000{}|r has received |cffFF0000 {} |rrandom enchantments!", itemName, applied.size());

            if (cfg.listEnchantNames)
                for (auto const& [slot, enchantId] : applied)
                    handler.PSendSysMessage("  |cff00FF00{}|r", GetEnchantName(player, enchantId));
        }
    }

    void RollPossibleEnchant(Player* player, Item* item)
    {
        Config const& cfg = s_config;

        if (!cfg.enable)
            return;

        if (!player || !item || !item->IsInWorld())
            return;

        RollEnchants(player, item, true, true);
    }

    void RollLevelUpReward(Player* player, Item* item, bool announce)
    {
        Config const& cfg = s_config;

        if (!cfg.enable || !cfg.onLevelUpReward || !player || !item)
            return;

        // The reward is in the bags.
        if (item->IsInWorld())
        {
            RollEnchants(player, item, true, announce);
            return;
        }

        // Stored but not in world: skipped, as for every other source.
        if (player->GetItemByGuid(item->GetGUID()))
            return;

        if (item->GetOwnerGUID() != player->GetGUID())
            return;

        // Created but not stored: the reward is about to be mailed.
        RollEnchants(player, item, false, announce);
    }
}

using namespace RandomEnchantsEnhanced;

class RandomEnchantsEnhancedWorld : public WorldScript
{
public:
    RandomEnchantsEnhancedWorld() : WorldScript("RandomEnchantsEnhancedWorld", {
        WORLDHOOK_ON_AFTER_CONFIG_LOAD,
        WORLDHOOK_ON_STARTUP
    }) { }

    void OnAfterConfigLoad(bool reload) override
    {
        LoadConfig();
        if (reload)
            LoadEnchantPool();
    }

    void OnStartup() override
    {
        LoadEnchantPool();
        // Not on reload: that must not reset marks for items still in transit.
        LoadPendingAuctionItems();
    }
};

class RandomEnchantsEnhancedAuction : public AuctionHouseScript
{
public:
    RandomEnchantsEnhancedAuction() : AuctionHouseScript("RandomEnchantsEnhancedAuction", {
        AUCTIONHOUSEHOOK_ON_BEFORE_AUCTIONHOUSEMGR_SEND_AUCTION_WON_MAIL
    }) { }

    // Only marks the item. It rolls when the buyer takes it out of the mailbox.
    void OnBeforeAuctionHouseMgrSendAuctionWonMail(AuctionHouseMgr* /*auctionHouseMgr*/, AuctionEntry* auction, Player* /*bidder*/, uint32& /*bidder_accId*/, bool& /*sendNotification*/, bool& /*updateAchievementCriteria*/, bool& /*sendMail*/) override
    {
        Config const& cfg = GetConfig();
        if (!cfg.enable || !cfg.onAuctionPurchase || !auction)
            return;

        Item* item = sAuctionMgr->GetAItem(auction->item_guid);
        if (!item)
            return;

        if (!IsEnchantableTemplate(item->GetTemplate()))
            return;

        if (!IsAllowedAuctionSeller(auction->owner))
            return;

        MarkPendingAuctionItem(item->GetGUID().GetCounter());
    }
};

class RandomEnchantsEnhancedPlayer : public PlayerScript
{
public:
    RandomEnchantsEnhancedPlayer() : PlayerScript("RandomEnchantsEnhancedPlayer", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOOT_ITEM,
        PLAYERHOOK_ON_CREATE_ITEM,
        PLAYERHOOK_ON_QUEST_REWARD_ITEM,
        PLAYERHOOK_ON_GROUP_ROLL_REWARD_ITEM,
        PLAYERHOOK_ON_AFTER_STORE_OR_EQUIP_NEW_ITEM,
        PLAYERHOOK_ON_AFTER_TAKE_ITEM_FROM_MAIL
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        Config const& cfg = GetConfig();
        if (cfg.enable && cfg.announceOnLogin)
            ChatHandler(player->GetSession()).SendSysMessage(cfg.loginMessage);
    }

    void OnPlayerLootItem(Player* player, Item* item, uint32 /*count*/, ObjectGuid /*lootguid*/) override
    {
        if (GetConfig().onLoot)
            RollPossibleEnchant(player, item);
    }

    void OnPlayerCreateItem(Player* player, Item* item, uint32 /*count*/) override
    {
        if (GetConfig().onCreate)
            RollPossibleEnchant(player, item);
    }

    void OnPlayerQuestRewardItem(Player* player, Item* item, uint32 /*count*/) override
    {
        if (GetConfig().onQuestReward)
            RollPossibleEnchant(player, item);
    }

    void OnPlayerGroupRollRewardItem(Player* player, Item* item, uint32 /*count*/, RollVote /*voteType*/, Roll* /*roll*/) override
    {
        if (GetConfig().onGroupRoll)
            RollPossibleEnchant(player, item);
    }

    void OnPlayerAfterStoreOrEquipNewItem(Player* player, uint32 /*vendorslot*/, Item* item, uint8 /*count*/, uint8 /*bag*/, uint8 /*slot*/, ItemTemplate const* /*pProto*/, Creature* /*pVendor*/, VendorItem const* /*crItem*/, bool /*bStore*/) override
    {
        Config const& cfg = GetConfig();
        if (!cfg.enable || !cfg.onVendorPurchase || !player || !item)
            return;

        // No refunds while vendor purchases roll: a refund would make rerolls free.
        if (item->IsRefundable())
            item->SetNotRefundable(player);

        RollPossibleEnchant(player, item);
    }

    void OnPlayerAfterTakeItemFromMail(Player* player, Item* item, uint32 /*count*/) override
    {
        if (!item)
            return;

        ObjectGuid::LowType guid = item->GetGUID().GetCounter();

        // The mark is removed whatever the settings are; the item only rolls
        // when the source is on.
        if (!TakePendingAuctionItem(guid))
            return;

        Config const& cfg = GetConfig();
        if (cfg.enable && cfg.onAuctionPurchase && player)
            RollPossibleEnchant(player, item);

        // The core has already committed the inventory, so the rolled item is
        // saved here, together with the row delete: a crash cannot leave the
        // row gone and the enchants unsaved.
        //
        // Rolling put the item on the player's item save queue, and SaveToDB
        // resets the item's queue position without unqueuing it. The stale
        // entry would outlive the item if it is mailed on to an offline
        // character before the next inventory save, and that save would then
        // read freed memory. So the item is unqueued first.
        if (player)
            item->RemoveFromUpdateQueueOf(player);

        CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
        trans->Append("DELETE FROM `mod_random_enchants_pending` WHERE `item_guid` = {}", guid);
        item->SaveToDB(trans);
        CharacterDatabase.CommitTransaction(trans);
    }
};

void AddRandomEnchantsEnhancedScripts()
{
    new RandomEnchantsEnhancedWorld();
    new RandomEnchantsEnhancedPlayer();
    new RandomEnchantsEnhancedAuction();
}
