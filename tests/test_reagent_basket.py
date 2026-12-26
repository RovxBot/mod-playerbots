"""Run the standalone C++20 basket policy in the existing source-contract CI."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class ReagentBasketTests(unittest.TestCase):
    def test_basket_policy(self):
        with tempfile.TemporaryDirectory() as tmp:
            executable = Path(tmp) / "reagent-basket-tests"
            subprocess.run(
                [os.environ.get("CXX", "c++"), "-std=c++20", "-Wall", "-Wextra",
                 "-Werror", "-pedantic", str(ROOT / "tests/ReagentBasketTests.cpp"),
                 "-o", str(executable)], check=True
            )
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
