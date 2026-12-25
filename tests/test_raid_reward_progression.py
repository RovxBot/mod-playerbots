"""Source-contract checks for the core adapters, with no realm or database required."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
ACTIONS = ROOT / "src/Ai/Base/Actions"


class RaidRewardContract(unittest.TestCase):
    def test_discovery_and_core_redemption(self):
        source = (ACTIONS / "TierTokenAction.cpp").read_text()
        for api in ("GetNpcVendorItemList", "sItemExtendedCostStore", "GetQuestTemplates",
                    "RequiredItemId", "RewardChoiceItemId", "RewardItemId"):
            self.assertIn(api, source)
        for api in ("GetConditionsForVendorItem", "IsObjectMeetToConditions", "CanTakeQuest",
                    "CanRewardQuest", "RewardQuest", "GetRepObjectiveFaction",
                    "GetCreatureQuestRelationMap", "GetCreatureQuestInvolvedRelationMap",
                    "GetReputationPriceDiscount", "RequiredReputationFaction"):
            self.assertIn(api, source)
        for bypass in ("SetReputation(", "SetMoney(", "SetQuestStatus(", "BuyItemFromVendorSlot("):
            self.assertNotIn(bypass, source)
        self.assertIn("IsHeadless()", source)
        self.assertIn("CanReconcile(", source)
        self.assertIn("ReserveOwnedPlans", source)
        self.assertIn("ChainGain", source)
        self.assertIn("Mode::Roll", source)
        self.assertIn("Mode::Redeem", source)

    def test_integration(self):
        roll = (ACTIONS / "LootRollAction.cpp").read_text()
        self.assertIn("ShouldNeedRaidReward(bot, itemId)", roll)
        self.assertIn("pendingRewardRoll", roll)
        self.assertIn("IsRaidRewardQuest(entry)", (ACTIONS / "QuestAction.cpp").read_text())
        self.assertIn("TryRaidRewardQuest", (ACTIONS / "TalkToQuestGiverAction.cpp").read_text())
        for name in ("DestroyItemAction.cpp", "SellAction.cpp", "GuildBankAction.cpp"):
            self.assertIn("IsReservedRaidRewardItem", (ACTIONS / name).read_text())
        self.assertIn("IsReservedRaidRewardItem",
                      (ROOT / "src/Ai/World/Rpg/Action/ProfessionActions.cpp").read_text())
        ai = (ROOT / "src/Bot/PlayerbotAI.cpp").read_text()
        self.assertIn("ReconcileRaidRewards(bot, pending)", ai)
        slot_lookup = ai.split("uint8 PlayerbotAI::FindEquipSlot", 1)[1].split("bool PlayerbotAI::IsSafe", 1)[0]
        self.assertNotIn("AutoUnequipOffhandIfNeed", slot_lookup)
        travel = (ACTIONS / "ChooseTravelTargetAction.cpp").read_text()
        self.assertNotIn("FindRaidRewardDestination", travel)

    def test_remote_exchange_preflight_and_payment(self):
        source = (ACTIONS / "TierTokenAction.cpp").read_text()
        vendor = source.split("bool TryVendor(", 1)[1].split("bool TryQuest(", 1)[0]
        terms = source.split("bool VendorTerms(", 1)[1].split("bool QuestEligible(", 1)[0]
        quest = source.split("bool TryQuest(", 1)[1].split("}  // namespace", 1)[0]
        reconcile = source.split("bool ReconcileRaidRewards(", 1)[1].split("bool TryRaidRewardQuest(", 1)[0]
        for blocked in ("nearest npcs", "GetNPCIfCanInteractWith", "GetGroup()", "TeleportTo"):
            self.assertNotIn(blocked, reconcile)
        self.assertIn("TryVendor(bot, reward)", reconcile)
        self.assertIn("TryQuest(bot, reward)", reconcile)
        for check in ("IsSafeToExchange", "Eligible", "Affordable", "VendorTerms", "PreparePayment",
                      "CanStoreItem", "CommitPreparedExchange"):
            self.assertIn(check, vendor)
        self.assertLess(vendor.index("CanStoreItem"), vendor.index("StoreItem(dest"))
        self.assertLess(vendor.index("StoreItem(dest"), vendor.index("DestroyItemCount"))
        self.assertIn("if (price)", vendor)
        self.assertIn("item->maxcount", terms)
        self.assertIn("bot->GetMoney() >= price", terms)
        self.assertIn("bot->CanTakeQuest", quest)
        self.assertIn("bot->CanCompleteQuest", quest)
        self.assertIn("bot->CanRewardQuest", quest)
        self.assertIn("bot->RewardQuest(quest, reward.CostId, bot, true)", quest)

    def test_all_bot_awards_and_reset_protection(self):
        source = (ACTIONS / "TierTokenAction.cpp").read_text()
        gate = source.split("bool IsRaidRewardBot(", 1)[1].split("bool IsConvertibleTierToken", 1)[0]
        reconcile = source.split("bool ReconcileRaidRewards(", 1)[1].split("bool TryRaidRewardQuest(", 1)[0]
        for excluded in ("GetGuild", "GetGroup", "IsRandomBot", "IsAltBot", "IsSelfBot",
                         "GetMaster", "HasGameClientMaster", "RoutineMaintenance"):
            self.assertNotIn(excluded, gate)
            self.assertNotIn(excluded, reconcile)
        self.assertIn("GET_PLAYERBOT_AI(bot)", gate)
        self.assertIn("IsHeadless()", gate)
        self.assertIn("HasOwnedAward", reconcile)
        self.assertIn("Mode::Award", reconcile)
        self.assertIn("Mode::Redeem", reconcile)
        self.assertIn("for (Plan const& plan : awardPlans)", reconcile)
        ai = (ROOT / "src/Bot/PlayerbotAI.cpp").read_text()
        tick = ai.split("void PlayerbotAI::UpdateTierTokens", 1)[1].split(
            "void PlayerbotAI::ForEachItemInInventory", 1)[0]
        self.assertIn("IsRaidRewardBot(bot)", tick)
        self.assertNotIn("IsSelfBot", tick)
        factory = (ROOT / "src/Bot/Factory/PlayerbotFactory.cpp").read_text()
        visitor = factory.split("class DestroyItemsVisitor", 1)[1].split("private:", 1)[0]
        self.assertIn("PreserveRaidRewardOnReset", visitor)
        self.assertLess(visitor.index("PreserveRaidRewardOnReset"), visitor.index("bot->DestroyItem"))
        self.assertIn("PreserveRaidRewardOnReset(bot, oldItem->GetEntry())", factory)
        script = (ROOT / "src/Script/Playerbots.cpp").read_text()
        self.assertIn("ScheduleTierTokenConversion(player, item)", script)
        self.assertIn("ScheduleTierTokenConversionFromPacket(player, packet)", script)
        self.assertIn("botAI->UpdateAI(diff)", script)

    def test_early_acquisition_and_retention(self):
        source = (ACTIONS / "TierTokenAction.cpp").read_text()
        compatible = source.split("bool CompatibleReward(", 1)[1].split("bool PlanEligible(", 1)[0]
        planning = source.split("bool PlanEligible(", 1)[1].split("bool QuestEligible(", 1)[0]
        evaluate = source.split("Plan Evaluate(", 1)[1].split("Plan Select(", 1)[0]
        reserve = source.split("uint32 ReserveOwnedPlans(", 1)[1].split("bool IsSafeToExchange(", 1)[0]
        need = source.split("bool ShouldNeedRaidReward(", 1)[1].split("bool IsReservedRaidRewardItem(", 1)[0]
        keep = source.split("bool IsReservedRaidRewardItem(", 1)[1].split("bool PreserveRaidRewardOnReset(", 1)[0]
        for gate in ("GetRepObjective", "GetReputationRank", "VendorTerms", "CanTakeQuest",
                     "HasOwnedAward", "GetMoney"):
            self.assertNotIn(gate, compatible)
            self.assertNotIn(gate, planning)
        self.assertIn("planning ? PlanEligible(bot, reward) : Eligible(bot, reward)", evaluate)
        self.assertIn("Mode::Plan", reserve)
        self.assertIn("ReserveAvailable", reserve)
        self.assertIn("unreservedAward", reserve)
        self.assertIn("heldDemand->second > count", need)
        self.assertIn("Mode::Roll", need)
        self.assertIn("plannedOutputs", need)
        self.assertIn("CompatibleReward(bot, reward)", keep)
        self.assertNotIn("hasToken", keep)
        self.assertNotIn("HasOwnedAward", keep)
        roll = (ACTIONS / "LootRollAction.cpp").read_text()
        self.assertIn("pendingRewardRoll.count(itemId)", roll)
        self.assertIn("pendingRewardRoll.insert(itemId)", roll)
        self.assertIn("roll->itemid == itemId", roll)
        self.assertNotIn("pendingRewardRoll = true", roll)


if __name__ == "__main__":
    unittest.main()
