"""Host compile/run check for Team Leader VNext Training RPC constants and Result enum policy."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class TeamLeaderTrainTests(unittest.TestCase):
    def test_native_policy_and_constants(self):
        if os.name == "nt":
            self.skipTest("Host policy test is covered by Windows CI")
        compiler = shutil.which("c++") or shutil.which("g++")
        if not compiler:
            self.skipTest("No host C++ compiler is available")
        with tempfile.TemporaryDirectory(prefix="pgrazor-team-leader-") as directory:
            binary = Path(directory) / "team-leader-policy-test"
            subprocess.run(
                [compiler, "-std=c++17", "-Wall", "-Wextra", "-I", str(ROOT / "native"),
                 str(ROOT / "native/team_leader_train_policy_test.cpp"),
                 "-o", str(binary)],
                check=True, capture_output=True, text=True, timeout=120,
            )
            result = subprocess.run([str(binary)], check=True, capture_output=True, text=True, timeout=30)
            self.assertIn("PASS team_leader_train_policy", result.stdout)


if __name__ == "__main__":
    unittest.main()
