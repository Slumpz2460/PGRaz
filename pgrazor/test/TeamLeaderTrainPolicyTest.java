package dev.pgrazor;

/** Host JVM checks for the Team Leader Training entry state, throttling, backoff and enums. */
public final class TeamLeaderTrainPolicyTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) {
            failures++;
            System.out.println("FAIL: " + what);
        }
    }

    public static void main(String[] args) {
        TeamLeaderTrainPolicy.Session s = new TeamLeaderTrainPolicy.Session();
        check(!s.enabled && !s.running && !s.paused, "default entry is OFF");
        check(s.statusLine(0).startsWith("0/2000"), "default target is Platinum 2000");
        check(!s.start(1000, false), "start refused while disabled");
        check(!s.setEnabled(true, true) && !s.enabled, "enable refused while GBL/PvP active");
        check(s.setEnabled(true, false) && s.enabled, "enable with no GBL/PvP");
        check(s.start(1000, false) && s.running, "start while enabled");
        check(!s.start(1000, true), "start refused while GBL becomes active (already running returns true?)");

        // Leader selector and optional NpcTemplateId override.
        check(TeamLeaderTrainPolicy.LEADER_BLANCHE == 9 && TeamLeaderTrainPolicy.LEADER_CANDELA == 10
                && TeamLeaderTrainPolicy.LEADER_SPARK == 11, "leader ids 9/10/11");
        check("9".equals(TeamLeaderTrainPolicy.defaultNpcTemplateId(9)), "Blanche default 9");
        check("10".equals(TeamLeaderTrainPolicy.defaultNpcTemplateId(10)), "Candela default 10");
        check("11".equals(TeamLeaderTrainPolicy.defaultNpcTemplateId(11)), "Spark default 11");
        check("Blanche".equals(TeamLeaderTrainPolicy.leaderName(9)), "Blanche name");
        check("Candela".equals(TeamLeaderTrainPolicy.leaderName(10)), "Candela name");
        check("Spark".equals(TeamLeaderTrainPolicy.leaderName(11)), "Spark name");
        check("9".equals(TeamLeaderTrainPolicy.defaultNpcTemplateId(12345)), "unknown leader falls back to Blanche");
        s.setLeader(10);
        check("10".equals(s.npcTemplateId()), "leader template id selected");
        s.setNpcTemplateOverride("  42  ");
        check("42".equals(s.npcTemplateId()), "NpcTemplateId override trimmed");
        s.setNpcTemplateOverride("   ");
        check("10".equals(s.npcTemplateId()), "blank override falls back to leader id");
        s.setNpcTemplateOverride("bad\u0007id");
        check("badid".equals(s.npcTemplateId()), "override keeps printable ASCII only");
        s.setNpcTemplateOverride("0123456789012345678901234567890123456789012345678901234567890123456789");
        check(s.npcTemplateId().length() == 64, "override capped at 64 characters");
        s.setNpcTemplateOverride("");

        // Presets include Platinum (Ace Trainer 2000).
        check(TeamLeaderTrainPolicy.PRESETS.length == 4, "four medal presets");
        check(TeamLeaderTrainPolicy.PRESET_BRONZE == 10 && TeamLeaderTrainPolicy.PRESET_SILVER == 100
                && TeamLeaderTrainPolicy.PRESET_GOLD == 1000 && TeamLeaderTrainPolicy.PRESET_PLATINUM == 2000,
                "Bronze 10 / Silver 100 / Gold 1000 / Platinum 2000");
        check("Platinum".equals(TeamLeaderTrainPolicy.PRESET_LABELS[3])
                && "Bronze".equals(TeamLeaderTrainPolicy.PRESET_LABELS[0])
                && "Silver".equals(TeamLeaderTrainPolicy.PRESET_LABELS[1])
                && "Gold".equals(TeamLeaderTrainPolicy.PRESET_LABELS[2]), "exact medal preset labels");
        check("Bronze".equals(TeamLeaderTrainPolicy.medalTier(10))
                && "Silver".equals(TeamLeaderTrainPolicy.medalTier(100))
                && "Gold".equals(TeamLeaderTrainPolicy.medalTier(1000))
                && "Platinum".equals(TeamLeaderTrainPolicy.medalTier(2000)), "medal tiers map to presets");
        check(TeamLeaderTrainPolicy.medalTier(0).equals("Bronze")
                && TeamLeaderTrainPolicy.medalTier(5000).equals("Platinum"), "medal tier clamps target");
        check(TeamLeaderTrainPolicy.progressPercent(0, 2000) == 0
                && TeamLeaderTrainPolicy.progressPercent(1, 2000) == 0
                && TeamLeaderTrainPolicy.progressPercent(1000, 2000) == 50
                && TeamLeaderTrainPolicy.progressPercent(2000, 2000) == 100
                && TeamLeaderTrainPolicy.progressPercent(3000, 2000) == 100, "medal progress percent clamps");
        s.setTarget(2000);
        s.setCooldownMs(100);
        s.setJitterMs(0);
        s.setPauseThreshold(3);

        // Exact Start and Complete Result enum names and codes.
        String[] startNames = {"Unset", "Success", "ErrorPlayerBelowMinimumLevel",
                "ErrorPokemonLineupIneligibleForLeague", "ErrorPlayerIneligibleForCombat",
                "ErrorVnextDisabled", "ErrorRvnConnection", "Error"};
        for (int i = 0; i < startNames.length; i++) {
            check(startNames[i].equals(TeamLeaderTrainPolicy.StartResult.nameOf(i)), "Start Result " + i);
        }
        String[] completeNames = {"Unset", "Success", "ErrorBattleRecordNotFound",
                "ErrorBattleNotCompleted", "Error"};
        for (int i = 0; i < completeNames.length; i++) {
            check(completeNames[i].equals(TeamLeaderTrainPolicy.CompleteResult.nameOf(i)), "Complete Result " + i);
        }
        check(TeamLeaderTrainPolicy.StartResult.outcomeOf(1) == TeamLeaderTrainPolicy.Outcome.SUCCESS, "Start 1 success");
        for (int i = 2; i <= 5; i++) {
            check(TeamLeaderTrainPolicy.StartResult.outcomeOf(i) == TeamLeaderTrainPolicy.Outcome.HARD_STOP,
                    "Start " + i + " hard stop");
        }
        for (int code : new int[]{6, 7, 0, 99}) {
            check(TeamLeaderTrainPolicy.StartResult.outcomeOf(code) == TeamLeaderTrainPolicy.Outcome.TRANSIENT,
                    "Start " + code + " transient");
        }
        check(TeamLeaderTrainPolicy.CompleteResult.outcomeOf(1) == TeamLeaderTrainPolicy.Outcome.SUCCESS, "Complete 1 success");
        for (int code : new int[]{2, 3, 4, 0}) {
            check(TeamLeaderTrainPolicy.CompleteResult.outcomeOf(code) == TeamLeaderTrainPolicy.Outcome.TRANSIENT,
                    "Complete " + code + " transient");
        }

        // Throttle: one round in flight, cooldown gate, retry after backoff.
        check(s.readyToStartRound(1000), "first round ready");
        s.noteRoundStarted();
        check(s.message.contains("Auto-battling"), "in-flight message describes auto-battle");
        check(s.progressPercent() == 0, "progress starts at 0 percent");
        check(!s.readyToStartRound(1000), "no double start while in flight");
        int action = s.onRound(5000, 1, 1, 0, 0);
        check(action == TeamLeaderTrainPolicy.ACTION_CONTINUE && s.completed == 1 && s.failures == 0,
                "success increments completed and resets failures");
        check(s.progressPercent() == 0, "one win of 2000 rounds stays at 0 percent");
        check(s.nextRoundAtMs == 5100, "cooldown delay applied");
        check(!s.readyToStartRound(5099) && s.readyToStartRound(5100), "throttle waits for cooldown");
        check(TeamLeaderTrainPolicy.cooldownWithJitterMs(100, 50, 17) == 117, "cooldown + jitter sample");
        check(TeamLeaderTrainPolicy.cooldownWithJitterMs(100, 50, 50) == 150, "cooldown + max jitter");
        check(TeamLeaderTrainPolicy.cooldownWithJitterMs(100, 0, 50) == 100, "zero jitter keeps cooldown");

        // Hard-ineligible Start errors stop immediately without retry.
        s.noteRoundStarted();
        action = s.onRound(6000, 5, -1, 0, 0);
        check(action == TeamLeaderTrainPolicy.ACTION_HARD_STOP && !s.running && !s.paused
                && !s.inFlight && s.nextRoundAtMs == 0 && !s.unsupported,
                "ErrorVnextDisabled stops immediately and clears in-flight state");
        check(s.statusLine(6000).contains("ErrorVnextDisabled(5)"), "hard stop status has Result name+code");

        // Restart; transient errors back off 1s/2s and auto-pause after 3 consecutive failures.
        s.start(7000, false);
        check(s.onRound(7100, 6, -1, 0, 0) == TeamLeaderTrainPolicy.ACTION_RETRY && s.failures == 1
                && s.nextRoundAtMs == 8100 && s.backoffMs == 1000, "transient Start 6 backoff 1s");
        s.noteRoundStarted();
        check(s.onRound(8200, 1, 2, 0, 0) == TeamLeaderTrainPolicy.ACTION_RETRY && s.failures == 2
                && s.nextRoundAtMs == 10200 && s.backoffMs == 2000, "transient Complete 2 backoff 2s");
        s.noteRoundStarted();
        check(s.onRound(10300, 1, 3, 0, 0) == TeamLeaderTrainPolicy.ACTION_PAUSED && s.paused && !s.running
                && !s.inFlight && s.nextRoundAtMs == 0 && s.failures == 3,
                "pause after 3 consecutive failures clears in-flight state");
        check(s.statusLine(10300).contains("Paused"), "paused status");
        check(TeamLeaderTrainPolicy.backoffMs(1) == 1000 && TeamLeaderTrainPolicy.backoffMs(2) == 2000
                && TeamLeaderTrainPolicy.backoffMs(5) == 16000 && TeamLeaderTrainPolicy.backoffMs(20) == 30000,
                "backoff schedule capped at 30s");

        // Restart resets failures; successful rounds reach the target and stop done.
        s.setTarget(2);
        s.setCooldownMs(0);
        check(s.start(20000, false) && s.failures == 0 && s.completed == 0, "restart resets session counters");
        s.noteRoundStarted();
        check(s.onRound(20100, 1, 1, 0, 0) == TeamLeaderTrainPolicy.ACTION_CONTINUE, "first success");
        s.noteRoundStarted();
        check(s.onRound(20200, 1, 1, 0, 0) == TeamLeaderTrainPolicy.ACTION_DONE && !s.running
                && !s.paused && !s.inFlight && s.nextRoundAtMs == 0 && s.completed == 2,
                "done at target clears terminal state");
        check(s.progressPercent() == 100, "progress reaches 100 percent at target");
        String line = s.npcTrainLogLine();
        check(line.startsWith("op=NpcTrain NpcTemplateId=10 completed=2 target=2"),
                "op=NpcTrain fields in order: " + line);
        check(line.contains(" cooldown_ms=0 ") && line.contains(" backoff_ms=0 ")
                && line.contains(" start_result=1 ") && line.contains(" complete_result=1"),
                "op=NpcTrain includes cooldown/backoff/results: " + line);
        check(line.contains("start_result_name=Success") && line.contains("complete_result_name=Success"),
                "op=NpcTrain includes Result names: " + line);
        String status = s.statusLine(20200);
        check(status.startsWith("2/2") && status.contains("Success(1)"),
                "status line has completed/target and last Result name+code: " + status);

        // A finished round that did not win (started but no completed battle) must not count as a medal win.
        s.setTarget(5);
        s.start(20500, false);
        s.noteRoundStarted();
        check(s.onRound(20600, 1, 0, 0, 0) == TeamLeaderTrainPolicy.ACTION_RETRY && s.completed == 0,
                "unfinished battle does not count as legitimate win");
        s.stop();

        // Local RPC bridge error counts as a transient failure; reset returns to default OFF.
        s.setTarget(2000);
        s.start(30000, false);
        s.noteRoundStarted();
        check(s.onRound(30100, -1, -1, 3, 0) == TeamLeaderTrainPolicy.ACTION_RETRY && s.failures == 1,
                "local error retries with backoff");

        // Explicit capture pre-check reasons pause at once and show in status + op=NpcTrain log.
        String[] guardReasons = {"no_service_instance", "empty_opponent_id", "empty_roster",
                "promise_null", "ui_entry_timeout"};
        for (String reason : guardReasons) {
            s.start(31000, false);
            s.noteRoundStarted();
            int guardAction = s.onRound(31100, -1, -1, 10, reason, 0);
            check(guardAction == TeamLeaderTrainPolicy.ACTION_PAUSED && s.paused && !s.running
                    && !s.inFlight && s.nextRoundAtMs == 0,
                    "guard reason pauses at once and clears terminal state: " + reason);
            check(s.statusLine(31100).contains(reason), "status shows guard reason: " + reason);
            check(s.npcTrainLogLine().contains("local_error_reason=" + reason),
                    "op=NpcTrain shows guard reason: " + reason);
            check(TeamLeaderTrainPolicy.isGuardReason(reason), "guard reason classified: " + reason);
        }
        // null_method_info: capture-pending guard (0.441.2 VNext/legacy fallback), never dead-end.
        s.start(31200, false);
        s.noteRoundStarted();
        int captureAction = s.onRound(31300, -1, -1, 11, "null_method_info",
                "advance_complete", "method:CompleteTeamLeaderVNextCombatSession",
                "0.441.2/2026121002", 0);
        check(captureAction == TeamLeaderTrainPolicy.ACTION_PAUSED && s.paused
                && !s.unsupported && !s.running, "null_method_info reports capture pending, not unsupported");
        check(!s.readyToStartRound(31300), "capture-pending session does not schedule rounds");
        String captureStatus = s.statusLine(31300);
        check(captureStatus.contains("Paused") && captureStatus.contains("null_method_info"),
                "capture-pending status line shows Paused and guard reason: " + captureStatus);
        check(s.message.contains("Capture pending") && s.message.contains("Start again")
                && !s.message.contains("Unsupported"), "capture-pending message offers capture retry");
        String log = s.npcTrainLogLine();
        check(log.contains("caller=advance_complete") && log.contains("build=0.441.2/2026121002")
                && log.contains("key=method:CompleteTeamLeaderVNextCombatSession"),
                "op=NpcTrain carries caller/key/build metadata: " + log);
        String captureLog = s.capturePendingLogLine();
        check(captureLog.startsWith("op=NpcTrainCapturePending")
                && captureLog.contains("status=capture_pending")
                && captureLog.contains("caller=advance_complete")
                && captureLog.contains("key=method:CompleteTeamLeaderVNextCombatSession")
                && captureLog.contains("build=0.441.2/2026121002")
                && captureLog.contains("recovery=open_team_leader_battle_once_or_retry"),
                "capture-pending audit line has caller/key/build/recovery: " + captureLog);
        // Start must still be able to retry after the missing state/capture is fixed.
        check(s.start(31400, false) && s.running && !s.unsupported && !s.paused,
                "capture-pending session can retry without reset");
        s.stop();
        check(!s.unsupported, "stop clears unsupported state");
        check(!TeamLeaderTrainPolicy.isGuardReason("some_other_error"), "unknown reason stays transient");
        s.reset();
        check(!s.enabled && !s.running && !s.paused && s.completed == 0 && s.failures == 0
                && s.target == 2000 && s.lastStartResult == -1 && s.lastCompleteResult == -1,
                "reset restores default OFF state");

        // Clamps.
        check(TeamLeaderTrainPolicy.clampTarget(0) == 1 && TeamLeaderTrainPolicy.clampTarget(999999) == 100000,
                "target clamp");
        check(TeamLeaderTrainPolicy.clampCooldownMs(-5) == 0 && TeamLeaderTrainPolicy.clampJitterMs(-1) == 0,
                "cooldown/jitter clamp");
        check(TeamLeaderTrainPolicy.clampPauseThreshold(0) == 1, "pause threshold clamp");

        if (failures > 0) {
            System.out.println("TeamLeaderTrainPolicyTest: " + failures + " failure(s)");
            System.exit(1);
        }
        System.out.println("TeamLeaderTrainPolicyTest: OK");
    }
}
