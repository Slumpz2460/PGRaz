from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class BatchPurifyPolicyTests(unittest.TestCase):
    def test_native_policy(self):
        compiler = shutil.which("c++") or shutil.which("g++")
        if not compiler:
            self.skipTest("No host C++ compiler is available")
        with tempfile.TemporaryDirectory(prefix="pgrazor-purify-policy-") as directory:
            binary = Path(directory) / "batch-purify-policy-test"
            subprocess.run(
                [compiler, "-std=c++17", "-Wall", "-Wextra", "-I", str(ROOT / "native"),
                 str(ROOT / "native/batch_purify_policy_test.cpp"), "-o", str(binary)],
                check=True, capture_output=True, text=True, timeout=60,
            )
            result = subprocess.run([str(binary)], check=True, capture_output=True, text=True, timeout=10)
            self.assertIn("batch_purify_policy_test ok", result.stdout)


if __name__ == "__main__":
    unittest.main()
