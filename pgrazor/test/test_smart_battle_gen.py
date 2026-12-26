"""Host compile/run check for the Smart Battle Gen native module and cold predictor."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class SmartBattleGenTests(unittest.TestCase):
    def test_native_snapshot_and_cold_predictor(self):
        if os.name == "nt":
            self.skipTest("Host stub build uses POSIX weak symbols; Windows CI covers the NDK build")
        compiler = shutil.which("c++") or shutil.which("g++")
        if not compiler:
            self.skipTest("No host C++ compiler is available")
        with tempfile.TemporaryDirectory(prefix="pgrazor-smart-battle-gen-") as directory:
            binary = Path(directory) / "smart-battle-gen-test"
            try:
                subprocess.run(
                    [compiler, "-std=c++17", "-Wall", "-Wextra", "-I", str(ROOT / "native"),
                     str(ROOT / "native/smart_battle_gen_test.cpp"), "-pthread", "-lm",
                     "-o", str(binary)],
                    check=True, capture_output=True, text=True, timeout=180,
                )
            except subprocess.CalledProcessError as error:
                self.fail("Host compile failed:\n" + (error.stdout or "") + (error.stderr or ""))
            result = subprocess.run([str(binary)], check=True, capture_output=True, text=True, timeout=30)
            self.assertIn("PASS smart_battle_gen", result.stdout)

    def test_scope_lock_script(self):
        script = ROOT.parent / "tools" / "verify_scope_lock.py"
        self.assertTrue(script.is_file())
        text = script.read_text(encoding="utf-8")
        self.assertIn("batch_purify", text)
        self.assertIn("res/values", text)


if __name__ == "__main__":
    unittest.main()
