"""Run profession progression policies against minimal core API fakes."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class ProfessionProgressionTests(unittest.TestCase):
    def test_recipe_rank_and_skill_policy(self):
        with tempfile.TemporaryDirectory() as tmp:
            executable = Path(tmp) / "profession-progression-tests"
            subprocess.run(
                [os.environ.get("CXX", "c++"), "-std=c++20", "-Wall", "-Wextra",
                 "-Werror", "-pedantic", "-I", str(ROOT / "tests/profession_fakes"),
                 str(ROOT / "tests/ProfessionProgressionTests.cpp"),
                 "-o", str(executable)], check=True
            )
            subprocess.run([str(executable)], check=True)

    def test_remote_rank_travel_uses_native_training_and_caps(self):
        manager = (ROOT / "src/Mgr/Profession/ProfessionMgr.cpp").read_text()
        actions = (ROOT / "src/Ai/World/Rpg/Action/ProfessionActions.cpp").read_text()
        self.assertIn("sTravelMgr.fastMapTransDistance(origin, candidate.Position)", manager)
        self.assertIn("search(map, true)", manager)
        self.assertIn("sPlayerbotAIConfig.ProfessionMaxSkill < 375", manager)
        self.assertIn("sPlayerbotAIConfig.ProfessionMaxSkill < 450", manager)
        self.assertIn("work.Phase == ProfessionPhase::Train ? MoveTo2", actions)
        self.assertIn("ProfessionOutcome::RankUpgrades", actions)
        self.assertIn('LOG_INFO("playerbots.profession"', manager)

    def test_action_and_trigger_registration(self):
        actions = (ROOT / "src/Ai/Base/ActionContext.h").read_text()
        triggers = (ROOT / "src/Ai/Base/TriggerContext.h").read_text()
        strategy = (ROOT / "src/Ai/World/Rpg/Strategy/NewRpgStrategy.cpp").read_text()
        implementation = (ROOT / "src/Ai/World/Rpg/Action/ProfessionActions.cpp").read_text()
        for phase in ("learn", "train"):
            name = f"profession {phase}"
            self.assertIn(f'creators["{name}"]', actions)
            self.assertIn(f'creators["{name}"]', triggers)
            self.assertIn(f'NextAction("{name}"', strategy)
            self.assertIn(f"Profession{phase.title()}Action::Execute", implementation)
        self.assertIn("trainer->TeachSpell(creature, bot, spellId)", implementation)
        self.assertNotIn("SetSkill(", implementation)
        self.assertNotIn("learnSpell(", implementation)
        self.assertIn("RecipeUsage::Classify(bot, proto) == RecipeUsage::State::Known", implementation)


if __name__ == "__main__":
    unittest.main()
