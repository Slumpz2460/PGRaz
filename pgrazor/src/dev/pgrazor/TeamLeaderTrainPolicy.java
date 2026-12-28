package dev.pgrazor;

/**
 * Platform-free rules for Team Leader Training.
 *
 * <p>Holds the Ace Trainer medal presets (Platinum is 2,000 wins), the leader ids
 * (Blanche = 9, Candela = 10, Spark = 11), the exact StartTeamLeaderBattleOutProto /
 * CompleteTeamLeaderBattleOutProto Result enums, cooldown/jitter, transient-error
 * backoff and the consecutive-error pause gate. No Android classes are used here so
 * the state machine is covered by plain host JVM tests.
 */
final class TeamLeaderTrainPolicy {
    private TeamLeaderTrainPolicy() {}

    static final int LEADER_BLANCHE = 9, LEADER_CANDELA = 10, LEADER_SPARK = 11;
    static final int[] LEADER_IDS = {LEADER_BLANCHE, LEADER_CANDELA, LEADER_SPARK};
    static final String[] LEADER_NAMES = {"Blanche", "Candela", "Spark"};
    static final String[] LEADER_TEMPLATE_IDS = {"9", "10", "11"};

    static final int PRESET_BRONZE = 10, PRESET_SILVER = 100, PRESET_GOLD = 1000, PRESET_PLATINUM = 2000;
    static final int[] PRESETS = {PRESET_BRONZE, PRESET_SILVER, PRESET_GOLD, PRESET_PLATINUM};
    static final String[] PRESET_LABELS = {"Bronze", "Silver", "Gold", "Platinum"};
    static final String[] PRESET_TIERS = {"Bronze", "Silver", "Gold", "Platinum"};

    static final int MIN_TARGET = 1, MAX_TARGET = 100000, DEFAULT_TARGET = PRESET_PLATINUM;
    static final int MIN_COOLDOWN_MS = 0, MAX_COOLDOWN_MS = 600000, DEFAULT_COOLDOWN_MS = 1500;
    static final int MIN_JITTER_MS = 0, MAX_JITTER_MS = 60000, DEFAULT_JITTER_MS = 300;
    static final int MIN_PAUSE_THRESHOLD = 1, MAX_PAUSE_THRESHOLD = 100, DEFAULT_PAUSE_THRESHOLD = 3;
    static final int MAX_NPC_TEMPLATE_LENGTH = 64;
    static final long BASE_BACKOFF_MS = 1000, MAX_BACKOFF_MS = 30000;

    /** Exact StartTeamLeaderBattleOutProto.Types.Result values. */
    enum StartResult {
        UNSET(0, "Unset", Outcome.TRANSIENT),
        SUCCESS(1, "Success", Outcome.SUCCESS),
        ERROR_PLAYER_BELOW_MINIMUM_LEVEL(2, "ErrorPlayerBelowMinimumLevel", Outcome.HARD_STOP),
        ERROR_POKEMON_LINEUP_INELIGIBLE_FOR_LEAGUE(3, "ErrorPokemonLineupIneligibleForLeague", Outcome.HARD_STOP),
        ERROR_PLAYER_INELIGIBLE_FOR_COMBAT(4, "ErrorPlayerIneligibleForCombat", Outcome.HARD_STOP),
        ERROR_VNEXT_DISABLED(5, "ErrorVnextDisabled", Outcome.HARD_STOP),
        ERROR_RVN_CONNECTION(6, "ErrorRvnConnection", Outcome.TRANSIENT),
        ERROR(7, "Error", Outcome.TRANSIENT);

        final int code;
        final String label;
        final Outcome outcome;

        StartResult(int code, String label, Outcome outcome) {
            this.code = code;
            this.label = label;
            this.outcome = outcome;
        }

        static StartResult of(int code) {
            for (StartResult value : values()) if (value.code == code) return value;
            return null;
        }

        static String nameOf(int code) {
            StartResult value = of(code);
            return value != null ? value.label : "Unknown(" + code + ")";
        }

        static Outcome outcomeOf(int code) {
            StartResult value = of(code);
            // An unset or unknown reply is a failed attempt: retry with backoff, never hard stop.
            return value != null ? value.outcome : Outcome.TRANSIENT;
        }
    }

    /** Exact CompleteTeamLeaderBattleOutProto.Types.Result values. */
    enum CompleteResult {
        UNSET(0, "Unset", Outcome.TRANSIENT),
        SUCCESS(1, "Success", Outcome.SUCCESS),
        ERROR_BATTLE_RECORD_NOT_FOUND(2, "ErrorBattleRecordNotFound", Outcome.TRANSIENT),
        ERROR_BATTLE_NOT_COMPLETED(3, "ErrorBattleNotCompleted", Outcome.TRANSIENT),
        ERROR(4, "Error", Outcome.TRANSIENT);

        final int code;
        final String label;
        final Outcome outcome;

        CompleteResult(int code, String label, Outcome outcome) {
            this.code = code;
            this.label = label;
            this.outcome = outcome;
        }

        static CompleteResult of(int code) {
            for (CompleteResult value : values()) if (value.code == code) return value;
            return null;
        }

        static String nameOf(int code) {
            CompleteResult value = of(code);
            return value != null ? value.label : "Unknown(" + code + ")";
        }

        static Outcome outcomeOf(int code) {
            CompleteResult value = of(code);
            return value != null ? value.outcome : Outcome.TRANSIENT;
        }
    }

    enum Outcome { SUCCESS, TRANSIENT, HARD_STOP }

    static int normalizeLeader(int leaderId) {
        for (int id : LEADER_IDS) if (id == leaderId) return id;
        return LEADER_BLANCHE;
    }

    static String leaderName(int leaderId) {
        final int id = normalizeLeader(leaderId);
        for (int i = 0; i < LEADER_IDS.length; i++) if (LEADER_IDS[i] == id) return LEADER_NAMES[i];
        return LEADER_NAMES[0];
    }

    static String defaultNpcTemplateId(int leaderId) {
        final int id = normalizeLeader(leaderId);
        for (int i = 0; i < LEADER_IDS.length; i++) if (LEADER_IDS[i] == id) return LEADER_TEMPLATE_IDS[i];
        return LEADER_TEMPLATE_IDS[0];
    }

    /** Optional override: trimmed, printable ASCII only, at most 64 characters; empty falls back. */
    static String normalizeNpcTemplateOverride(String value) {
        if (value == null) return "";
        String trimmed = value.trim();
        StringBuilder clean = new StringBuilder();
        for (int i = 0; i < trimmed.length() && clean.length() < MAX_NPC_TEMPLATE_LENGTH; i++) {
            char c = trimmed.charAt(i);
            if (c >= 0x20 && c <= 0x7e) clean.append(c);
        }
        return clean.toString();
    }

    static String resolveNpcTemplateId(int leaderId, String override) {
        String clean = normalizeNpcTemplateOverride(override);
        return clean.isEmpty() ? defaultNpcTemplateId(leaderId) : clean;
    }

    static int clampTarget(int value) { return Math.max(MIN_TARGET, Math.min(MAX_TARGET, value)); }

    /** Ace Trainer medal tier for a chosen medal win count. */
    static String medalTier(int target) {
        final int value = clampTarget(target);
        if (value >= PRESET_PLATINUM) return PRESET_TIERS[3];
        if (value >= PRESET_GOLD) return PRESET_TIERS[2];
        if (value >= PRESET_SILVER) return PRESET_TIERS[1];
        return PRESET_TIERS[0];
    }

    /** Progress toward the chosen medal win count, clamped to 0..100. */
    static int progressPercent(int completed, int target) {
        final int goal = clampTarget(target);
        final int done = Math.max(0, Math.min(goal, completed));
        return (int) Math.round(done * 100.0 / goal);
    }
    static int clampCooldownMs(int value) { return Math.max(MIN_COOLDOWN_MS, Math.min(MAX_COOLDOWN_MS, value)); }
    static int clampJitterMs(int value) { return Math.max(MIN_JITTER_MS, Math.min(MAX_JITTER_MS, value)); }
    static int clampPauseThreshold(int value) {
        return Math.max(MIN_PAUSE_THRESHOLD, Math.min(MAX_PAUSE_THRESHOLD, value));
    }

    /** Exponential backoff after consecutive failures: 1 s, 2 s, 4 s ... capped at 30 s. */
    static long backoffMs(int consecutiveFailures) {
        if (consecutiveFailures <= 0) return 0;
        long delay = BASE_BACKOFF_MS;
        for (int i = 1; i < consecutiveFailures && delay < MAX_BACKOFF_MS; i++) delay *= 2;
        return Math.min(MAX_BACKOFF_MS, delay);
    }

    /** Cooldown plus a bounded jitter sample (the caller supplies a random sample in [0, jitter]). */
    static long cooldownWithJitterMs(int cooldownMs, int jitterMs, int jitterSample) {
        final int cooldown = clampCooldownMs(cooldownMs);
        final int jitter = clampJitterMs(jitterMs);
        if (jitter <= 0) return cooldown;
        final long span = jitter + 1L;
        long sample = jitterSample % span;
        if (sample < 0) sample += span;
        return cooldown + sample;
    }

    static final int ACTION_NONE = 0, ACTION_CONTINUE = 1, ACTION_RETRY = 2,
            ACTION_PAUSED = 3, ACTION_HARD_STOP = 4, ACTION_DONE = 5, ACTION_UNSUPPORTED = 6;

    static final String REASON_NO_SERVICE_INSTANCE = "no_service_instance";
    static final String REASON_EMPTY_OPPONENT_ID = "empty_opponent_id";
    static final String REASON_EMPTY_ROSTER = "empty_roster";
    static final String REASON_NULL_METHOD_INFO = "null_method_info";
    static final String REASON_PROMISE_NULL = "promise_null";
    static final String REASON_UI_ENTRY_TIMEOUT = "ui_entry_timeout";

    /** True for capture pre-check reasons: pause at once instead of retrying the same missing state. */
    static boolean isGuardReason(String reason) {
        if (reason == null) return false;
        String clean = reason.trim();
        return REASON_NO_SERVICE_INSTANCE.equals(clean)
                || REASON_EMPTY_OPPONENT_ID.equals(clean)
                || REASON_EMPTY_ROSTER.equals(clean)
                || REASON_NULL_METHOD_INFO.equals(clean)
                || REASON_PROMISE_NULL.equals(clean)
                || REASON_UI_ENTRY_TIMEOUT.equals(clean);
    }

    /** One training session state; every durable change goes through this class. */
    static final class Session {
        boolean enabled;
        boolean running;
        boolean paused;
        boolean inFlight;
        int leaderId = LEADER_BLANCHE;
        String npcOverride = "";
        int target = DEFAULT_TARGET;
        int cooldownMs = DEFAULT_COOLDOWN_MS;
        int jitterMs = DEFAULT_JITTER_MS;
        int pauseThreshold = DEFAULT_PAUSE_THRESHOLD;
        int completed;
        int failures;
        int lastStartResult = -1;
        int lastCompleteResult = -1;
        int lastLocalError;
        String lastErrorReason = "";
        long backoffMs;
        long nextRoundAtMs;
        String message = "Off";
        boolean unsupported;
        String lastGuardCaller = "";
        String lastGuardKey = "";
        String lastBuild = "";

        void setLeader(int id) { leaderId = normalizeLeader(id); }
        void setNpcTemplateOverride(String value) { npcOverride = normalizeNpcTemplateOverride(value); }
        String npcTemplateId() { return resolveNpcTemplateId(leaderId, npcOverride); }
        void setTarget(int value) { target = clampTarget(value); }
        void setCooldownMs(int value) { cooldownMs = clampCooldownMs(value); }
        void setJitterMs(int value) { jitterMs = clampJitterMs(value); }
        void setPauseThreshold(int value) { pauseThreshold = clampPauseThreshold(value); }

        /** Enable is default OFF and cannot turn on while GBL/PvP is active. */
        boolean setEnabled(boolean on, boolean gblActive) {
            if (on && gblActive) {
                message = "Blocked: GBL/PvP match active";
                return false;
            }
            if (!on) {
                stop();
                enabled = false;
                message = "Off";
                return true;
            }
            enabled = true;
            if (!running && !paused) message = "Enabled";
            return true;
        }

        boolean start(long nowMs, boolean gblActive) {
            if (!enabled) {
                message = "Enable Team Leader Training first";
                return false;
            }
            if (gblActive) {
                message = "Blocked: GBL/PvP match active";
                return false;
            }
            if (running) return true;
            running = true;
            paused = false;
            inFlight = false;
            completed = 0;
            failures = 0;
            lastStartResult = -1;
            lastCompleteResult = -1;
            lastLocalError = 0;
            lastErrorReason = "";
            unsupported = false;
            lastGuardCaller = "";
            lastGuardKey = "";
            backoffMs = 0;
            nextRoundAtMs = nowMs;
            message = "Running";
            return true;
        }

        void stop() {
            running = false;
            paused = false;
            unsupported = false;
            inFlight = false;
            nextRoundAtMs = 0;
            message = "Stopped";
        }

        void reset() {
            running = false;
            paused = false;
            unsupported = false;
            inFlight = false;
            enabled = false;
            completed = 0;
            failures = 0;
            lastStartResult = -1;
            lastCompleteResult = -1;
            lastLocalError = 0;
            lastErrorReason = "";
            lastGuardCaller = "";
            lastGuardKey = "";
            lastBuild = "";
            backoffMs = 0;
            nextRoundAtMs = 0;
            message = "Off";
        }

        /** Throttle: one in-flight round and a wait until the cooldown/backoff deadline. */
        boolean readyToStartRound(long nowMs) {
            return running && !paused && !unsupported && !inFlight && nowMs >= nextRoundAtMs;
        }

        void noteRoundStarted() {
            inFlight = true;
            message = "Auto-battling selected Team Leader";
        }

        int progressPercent() {
            return TeamLeaderTrainPolicy.progressPercent(completed, target);
        }

        /** Applies one finished round; returns one of the ACTION_* decisions. */
        int onRound(long nowMs, int startCode, int completeCode, int localError, int jitterSample) {
            return onRound(nowMs, startCode, completeCode, localError, "", jitterSample);
        }

        /** Applies one finished round with the native error reason (guard reasons pause at once). */
        int onRound(long nowMs, int startCode, int completeCode, int localError, String reason,
                    int jitterSample) {
            return onRound(nowMs, startCode, completeCode, localError, reason, "", "", "", jitterSample);
        }

        /**
         * Applies one finished round with caller/key/build metadata. A missing RPC MethodInfo
         * (null_method_info) is a capture-pending guard: the session pauses with structured
         * recovery metadata, keeps the native capture roots, and lets Start retry once the
         * 0.441.2 VNext or legacy Team Leader service is observed.
         */
        int onRound(long nowMs, int startCode, int completeCode, int localError, String reason,
                    String caller, String key, String build, int jitterSample) {
            inFlight = false;
            lastStartResult = startCode;
            lastCompleteResult = completeCode;
            lastLocalError = localError;
            lastErrorReason = localError == 0 || reason == null ? "" : reason.trim();
            lastGuardCaller = caller == null ? "" : caller.trim();
            lastGuardKey = key == null ? "" : key.trim();
            lastBuild = build == null ? "" : build.trim();
            final boolean success = localError == 0 && startCode == 1 && completeCode == 1;
            if (success) {
                completed++;
                failures = 0;
                backoffMs = 0;
                if (completed >= target) {
                    running = false;
                    paused = false;
                    inFlight = false;
                    nextRoundAtMs = 0;
                    message = "Done: " + completed + "/" + target;
                    return ACTION_DONE;
                }
                nextRoundAtMs = nowMs + cooldownWithJitterMs(cooldownMs, jitterMs, jitterSample);
                message = "Running";
                return ACTION_CONTINUE;
            }
            if (localError == 0 && startCode != 1 && StartResult.outcomeOf(startCode) == Outcome.HARD_STOP) {
                running = false;
                paused = false;
                failures = 0;
                backoffMs = 0;
                nextRoundAtMs = 0;
                message = "Stopped: " + StartResult.nameOf(startCode) + " (" + startCode + ")";
                return ACTION_HARD_STOP;
            }
            failures++;
            backoffMs = backoffMs(failures);
            if (localError != 0 && isGuardReason(lastErrorReason)) {
                if (REASON_NULL_METHOD_INFO.equals(lastErrorReason)) {
                    running = false;
                    paused = true;
                    inFlight = false;
                    unsupported = false;
                    failures = 0;
                    backoffMs = 0;
                    nextRoundAtMs = 0;
                    message = "Capture pending: null_method_info (RPC MethodInfo not captured yet). "
                            + "Open a Team Leader battle once, then Start again.";
                    return ACTION_PAUSED;
                }
                running = false;
                paused = true;
                inFlight = false;
                unsupported = false;
                nextRoundAtMs = 0;
                message = "Blocked: " + lastErrorReason + " (local error " + localError + ")";
                return ACTION_PAUSED;
            }
            if (failures >= pauseThreshold) {
                running = false;
                paused = true;
                inFlight = false;
                nextRoundAtMs = 0;
                message = "Paused after " + failures + " consecutive errors: " + resultSummary();
                return ACTION_PAUSED;
            }
            nextRoundAtMs = nowMs + backoffMs;
            message = "Retry #" + failures + " in " + backoffMs + " ms: " + resultSummary();
            return ACTION_RETRY;
        }

        String resultSummary() {
            if (lastLocalError != 0) {
                return lastErrorReason.isEmpty()
                        ? "local error " + lastLocalError
                        : "local error " + lastLocalError + " " + lastErrorReason;
            }
            if (lastStartResult >= 0 && lastCompleteResult >= 0) {
                return "Start " + StartResult.nameOf(lastStartResult) + "(" + lastStartResult + ") / Complete "
                        + CompleteResult.nameOf(lastCompleteResult) + "(" + lastCompleteResult + ")";
            }
            if (lastStartResult >= 0) {
                return "Start " + StartResult.nameOf(lastStartResult) + "(" + lastStartResult + ")";
            }
            if (lastCompleteResult >= 0) {
                return "Complete " + CompleteResult.nameOf(lastCompleteResult) + "(" + lastCompleteResult + ")";
            }
            return "no result";
        }

        /** completed/target, countdown, last Result name + code. */
        String statusLine(long nowMs) {
            final String state = unsupported ? "Unsupported" : paused ? "Paused" : running ? "Running" : enabled ? "Enabled" : "Off";
            final String countdown;
            if (inFlight) countdown = "waiting";
            else if (running && !paused) {
                final long remaining = Math.max(0L, nextRoundAtMs - nowMs);
                countdown = remaining <= 0 ? "now" : ((remaining + 999) / 1000) + "s";
            } else countdown = "-";
            final String last;
            if (lastStartResult < 0 && lastCompleteResult < 0 && lastLocalError == 0) last = "none";
            else last = resultSummary();
            return completed + "/" + target + " | " + state + " | next " + countdown + " | last " + last;
        }

        /** Exact op=NpcTrain audit line with the requested fields. */
        String npcTrainLogLine() {
            return "op=NpcTrain NpcTemplateId=" + npcTemplateId()
                    + " completed=" + completed + " target=" + target
                    + " cooldown_ms=" + cooldownMs + " backoff_ms=" + backoffMs
                    + " start_result=" + lastStartResult + " complete_result=" + lastCompleteResult
                    + " start_result_name=" + (lastStartResult >= 0 ? StartResult.nameOf(lastStartResult) : "none")
                    + " complete_result_name=" + (lastCompleteResult >= 0 ? CompleteResult.nameOf(lastCompleteResult) : "none")
                    + " local_error=" + lastLocalError
                    + " local_error_reason=" + (lastErrorReason.isEmpty() ? "none" : lastErrorReason)
                    + " caller=" + (lastGuardCaller.isEmpty() ? "unknown" : lastGuardCaller)
                    + " key=" + (lastGuardKey.isEmpty() ? "unknown" : lastGuardKey)
                    + " build=" + (lastBuild.isEmpty() ? "unknown" : lastBuild);
        }

        /** Structured capture-pending audit line for null_method_info. */
        String capturePendingLogLine() {
            return "op=NpcTrainCapturePending NpcTemplateId=" + npcTemplateId()
                    + " status=" + (paused && REASON_NULL_METHOD_INFO.equals(lastErrorReason)
                            ? "capture_pending" : "not_capture_pending")
                    + " reason=" + (lastErrorReason.isEmpty() ? "none" : lastErrorReason)
                    + " local_error=" + lastLocalError
                    + " caller=" + (lastGuardCaller.isEmpty() ? "unknown" : lastGuardCaller)
                    + " key=" + (lastGuardKey.isEmpty() ? "method:TeamLeaderVNextRpc" : lastGuardKey)
                    + " build=" + (lastBuild.isEmpty() ? "unknown" : lastBuild)
                    + " recovery=open_team_leader_battle_once_or_retry";
        }
    }
}
