"""Host compile/run check for the cold-path GBL team picker helpers."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]


class PvpTeamPickerColdTests(unittest.TestCase):
    def test_team_picker_header_and_runner(self):
        compiler = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("No host C++ compiler is available")
        with tempfile.TemporaryDirectory(prefix="pgrazor-team-picker-") as directory:
            binary = Path(directory) / ("pvp-team-picker-test" + (".exe" if os.name == "nt" else ""))
            subprocess.run(
                [compiler, "-std=c++17", "-O2", "-fno-exceptions", "-fno-rtti",
                 "-Wall", "-Wextra", "-Werror",
                 str(ROOT / "tools/test_pvp_team_picker_cold.cpp"),
                 "-o", str(binary)],
                check=True, capture_output=True, text=True, timeout=120,
            )
            result = subprocess.run([str(binary)], check=True, capture_output=True, text=True, timeout=30)
            self.assertIn("PASS pvp_team_picker_cold", result.stdout)


if __name__ == "__main__":
    unittest.main()
