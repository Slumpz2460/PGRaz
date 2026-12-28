"""Host compile/run check for Team Leader Training RPC constants and Result enum policy."""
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

    def test_ez_dailies_chain_and_terminal_cleanup(self):
        src = ROOT / "src/dev/pgrazor"
        dailies = (src / "EzDailies.java").read_text(encoding="utf-8")
        dialog = (src / "EzDailiesDialog.java").read_text(encoding="utf-8")
        scanner = (src / "ShinyScanner.java").read_text(encoding="utf-8")
        native = ROOT / "native"
        dailies_cpp = (native / "dailies.cpp").read_text(encoding="utf-8")
        train = (native / "team_leader_train.cpp").read_text(encoding="utf-8")
        for token in ("chainMedalGrind", "ezChainMedalGrind", "shouldChain = chainMedalGrind && bad.length() == 0",
                      "!TeamLeaderTrain.running() && !TeamLeaderTrain.paused()",
                      "TeamLeaderTrain.enabled() && TeamLeaderTrain.completed() < TeamLeaderTrain.target()",
                      'Control.event("ez-dailies-chain"'):
            self.assertIn(token, dailies)
        # Start happens after the synchronized block; the start call must not sit inside LOCK.
        start = dailies.index("started = TeamLeaderTrain.start();")
        self.assertGreater(start, dailies.index("// Start the medal-grind handoff outside LOCK"))
        self.assertIn("EzDailies.chainMedalGrind()", dialog)
        self.assertIn("EzDailies.setChainMedalGrind(on)", dialog)
        self.assertIn('TeamLeaderTrain.running()', scanner)
        self.assertIn("pgr_team_leader_battle_reset", dailies_cpp)
        self.assertIn("clear_training_activity()", train)
        self.assertIn("pgr_team_leader_battle_reset", train)

    def test_ui_entry_fallback_and_rename(self):
        native = ROOT / "native"
        dailies_h = (native / "dailies.h").read_text(encoding="utf-8")
        dailies_cpp = (native / "dailies.cpp").read_text(encoding="utf-8")
        train = (native / "team_leader_train.cpp").read_text(encoding="utf-8")
        for symbol in ("pgr_team_leader_ui_entry", "pgr_team_leader_ui_entry_reset",
                       "pgr_team_leader_ui_entry_error"):
            self.assertIn(symbol, dailies_h)
            self.assertIn(symbol, dailies_cpp)
        # Leader selection by NpcTemplateId (9/10/11) or leader name key, plus hub spawn.
        for token in ("blanche", "candela", "spark", "SpawnCombatHub", "NpcTrainerWidget",
                      "PressChallenge", "SubmitButtonPressed", "CombatVNextGuiController",
                      "CombatResolveGuiController"):
            self.assertIn(token, dailies_cpp)
        # null_method_info no longer pauses: it enters the logged UI fallback while the
        # RPC path stays active when the methods are captured.
        self.assertIn("op=NpcTrainUiFallback", train)
        self.assertIn("kLocalNullMethodInfo", train)
        self.assertIn("pgr_team_leader_ui_entry", train)
        self.assertIn("poll_ui_entry", train)
        # User-facing rename applied in source; internal identifiers may keep VNext.
        for path in (ROOT / "src/dev/pgrazor").glob("*.java"):
            self.assertNotIn("Team Leader VNext Training", path.read_text(encoding="utf-8"), path.name)


if __name__ == "__main__":
    unittest.main()
