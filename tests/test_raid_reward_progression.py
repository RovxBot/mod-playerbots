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
        self.assertIn("!IsSelfBot(bot)", source)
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


if __name__ == "__main__":
    unittest.main()
