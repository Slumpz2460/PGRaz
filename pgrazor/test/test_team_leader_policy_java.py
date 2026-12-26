"""Pure Java Team Leader VNext Training policy checks (state, throttle, backoff, enum handling)."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_control_java import java_tools

ROOT = Path(__file__).resolve().parents[1]


class TeamLeaderTrainPolicyJavaTests(unittest.TestCase):
    def test_policy_contract(self):
        compiler, runtime = java_tools()
        with tempfile.TemporaryDirectory(prefix="pgrazor-team-leader-") as work:
            sources = [
                ROOT / "src/dev/pgrazor/TeamLeaderTrainPolicy.java",
                ROOT / "test/TeamLeaderTrainPolicyTest.java",
            ]
            result = subprocess.run([str(compiler), "-source", "8", "-target", "8", "-encoding", "UTF-8",
                                     "-d", work, *map(str, sources)], capture_output=True, text=True,
                                    encoding="utf-8", errors="replace", timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([str(runtime), "-cp", work, "dev.pgrazor.TeamLeaderTrainPolicyTest"],
                                    capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("TeamLeaderTrainPolicyTest: OK", result.stdout)


if __name__ == "__main__":
    unittest.main()
