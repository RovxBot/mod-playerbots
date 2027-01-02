"""Execute the production duel boundary against small deterministic core fakes."""
from pathlib import Path
import os
import subprocess
import shutil
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class BotDuelTests(unittest.TestCase):
    def test_native_duel_boundary(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for header in (
                "ObjectGuid", "DBCStores", "LFGMgr", "Map", "Player", "PlayerbotAI",
                "Playerbots", "RandomPlayerbotMgr", "SpellInfo", "SpellMgr", "WorldSession",
                "WorldSessionMgr", "MapMgr", "MovementActions",
            ):
                (root / f"{header}.h").write_text('#include "BotDuelFakes.h"\n')
            # Copy the production sources to a temporary directory so quoted
            # sibling includes resolve to the explicit fake boundary headers.
            for name in ("BotDuel.cpp", "BotDuel.h", "BotDuelTravel.cpp", "BotDuelTravel.h"):
                shutil.copyfile(ROOT / "src/Bot" / name, root / name)
            binary = root / "duel-tests"
            subprocess.run([
                os.environ.get("CXX", "c++"), "-std=c++20", "-Wall", "-Wextra",
                "-Werror", "-pedantic", "-I", str(root), "-I", str(ROOT / "tests"),
                str(root / "BotDuel.cpp"), str(root / "BotDuelTravel.cpp"),
                str(ROOT / "tests/BotDuelTests.cpp"),
                "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)

    def test_stale_request_and_countdown_guards(self):
        request = (ROOT / "src/Ai/Base/Actions/AcceptDuelAction.cpp").read_text()
        self.assertLess(request.index("!= flagGuid"), request.index("HandleDuelCancelledOpcode"))
        value = (ROOT / "src/Ai/Base/Value/DuelTargetValue.cpp").read_text()
        self.assertIn("DUEL_STATE_IN_PROGRESS", value)


if __name__ == "__main__":
    unittest.main()
