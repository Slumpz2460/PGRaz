"""Localization completeness/fallback checks for the new status string table."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_control_java import java_tools

ROOT = Path(__file__).resolve().parents[1]


class UiTextJavaTests(unittest.TestCase):
    def test_status_strings_complete_and_fallback(self):
        compiler, runtime = java_tools()
        with tempfile.TemporaryDirectory(prefix="pgrazor-uitext-") as work:
            sources = [
                ROOT / "src/dev/pgrazor/UiText.java",
                ROOT / "test/UiTextTest.java",
            ]
            result = subprocess.run([str(compiler), "-source", "8", "-target", "8", "-encoding", "UTF-8",
                                     "-d", work, *map(str, sources)], capture_output=True, text=True,
                                    encoding="utf-8", errors="replace", timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([str(runtime), "-cp", work, "dev.pgrazor.UiTextTest"],
                                    capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("UiTextTest: OK", result.stdout)


if __name__ == "__main__":
    unittest.main()
