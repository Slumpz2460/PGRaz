"""Host checks for stale-session guards and UI->native Auto PvP option propagation."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_control_java import java_tools

ROOT = Path(__file__).resolve().parents[1]


class GblSelectionJavaTests(unittest.TestCase):
    def test_session_guard_and_team_options(self):
        compiler, runtime = java_tools()
        with tempfile.TemporaryDirectory(prefix="pgrazor-gbl-sel-") as work:
            sources = [
                ROOT / "src/dev/pgrazor/GblSessionGuard.java",
                ROOT / "src/dev/pgrazor/GblTeamOptions.java",
                ROOT / "test/GblSelectionTest.java",
            ]
            result = subprocess.run([str(compiler), "-source", "8", "-target", "8", "-encoding", "UTF-8",
                                     "-d", work, *map(str, sources)], capture_output=True, text=True,
                                    encoding="utf-8", errors="replace", timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([str(runtime), "-cp", work, "dev.pgrazor.GblSelectionTest"],
                                    capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("GblSelectionTest: OK", result.stdout)


if __name__ == "__main__":
    unittest.main()
