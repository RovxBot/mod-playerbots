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
        for api in ("BuyItemFromVendorSlot", "GetNPCIfCanInteractWith", "CanTakeQuest",
                    "CanRewardQuest", "RewardQuest", "GetRepObjectiveFaction"):
            self.assertIn(api, source)
        for bypass in ("DestroyItem(", "DestroyItemCount(", "CreateItem(", "StoreNewItem(",
                       "SetReputation(", "ModifyMoney(", "SetMoney("):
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
        self.assertIn("!bot->GetGroup() && !botAI->HasGameClientMaster()", travel)
        self.assertIn("Action::RandomTeleport", travel)


if __name__ == "__main__":
    unittest.main()
