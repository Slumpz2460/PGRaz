"""Host compile/run check for the cold-path GBL candidate freshness guard."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]


class PvpCandidateGuardTests(unittest.TestCase):
    def test_guard_header_and_runner(self):
        compiler = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("No host C++ compiler is available")
        with tempfile.TemporaryDirectory(prefix="pgrazor-candidate-guard-") as directory:
            binary = Path(directory) / ("pvp-candidate-guard-test" + (".exe" if os.name == "nt" else ""))
            subprocess.run(
                [compiler, "-std=c++17", "-O2", "-fno-exceptions", "-fno-rtti",
                 "-Wall", "-Wextra", "-Werror",
                 str(ROOT / "tools/test_pvp_candidate_guard.cpp"),
                 "-o", str(binary)],
                check=True, capture_output=True, text=True, timeout=120,
            )
            result = subprocess.run([str(binary)], check=True, capture_output=True, text=True, timeout=30)
            self.assertIn("PASS pvp_candidate_guard", result.stdout)

    def test_guard_files_have_no_shadowhook(self):
        for relative in (
            "pgrazor/native/smart_battle_gen/pvp_candidate_guard.hpp",
            "tools/test_pvp_candidate_guard.cpp",
        ):
            text = (ROOT / relative).read_text(encoding="utf-8").lower()
            self.assertNotIn("shadowhook", text)


if __name__ == "__main__":
    unittest.main()
