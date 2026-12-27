package dev.pgrazor;

import android.app.Application;
import android.os.SystemClock;
import android.util.Log;

import org.json.JSONObject;

import java.util.Random;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Team Leader Training controller.
 *
 * <p>Runs a GBL-style auto-battle medal loop: the native bridge opens the selected Team Leader
 * battle, drives fast attacks, Smart charged moves and shields until the game resolves that
 * battle, closes the result screen, then rematches after the cooldown. No instant-win Complete RPC
 * is invoked; only a battle that the game itself finishes counts as a win toward the chosen medal
 * count. All IL2CPP work happens on the game owner thread; this class only queues round requests
 * and polls the native result mailbox. Default state is OFF, and training cannot run while a
 * GBL/PvP match or session is active.
 */
public final class TeamLeaderTrain {
    private static final String TAG = "PGRazorGBL";
    private static final Object LOCK = new Object();
    private static final TeamLeaderTrainPolicy.Session session = new TeamLeaderTrainPolicy.Session();
    private static final Random RANDOM = new Random();
    private static ExecutorService scheduler;
    private static boolean loopRunning;
    private static long lastSeq;

    private TeamLeaderTrain() {}

    private static native boolean nativeStartRound(String npcTemplateId, int completed, int target,
                                                   int cooldownMs, int backoffMs);
    private static native void nativeStopRound();
    private static native String nativePollResult();

    private static boolean gblActive() {
        return GblActionBridge.running() || GblActionBridge.inBattle();
    }

    public static boolean enabled() { synchronized (LOCK) { return session.enabled; } }
    public static boolean running() { synchronized (LOCK) { return session.running; } }
    public static boolean paused() { synchronized (LOCK) { return session.paused; } }
    public static int completed() { synchronized (LOCK) { return session.completed; } }
    public static int target() { synchronized (LOCK) { return session.target; } }
    public static int progressPercent() { synchronized (LOCK) { return session.progressPercent(); } }
    public static int leaderId() { synchronized (LOCK) { return session.leaderId; } }
    public static String npcOverride() { synchronized (LOCK) { return session.npcOverride; } }
    public static int cooldownMs() { synchronized (LOCK) { return session.cooldownMs; } }
    public static int jitterMs() { synchronized (LOCK) { return session.jitterMs; } }
    public static int pauseThreshold() { synchronized (LOCK) { return session.pauseThreshold; } }
    public static String message() { synchronized (LOCK) { return session.message; } }
    public static String lastErrorReason() { synchronized (LOCK) { return session.lastErrorReason; } }
    public static boolean unsupported() { synchronized (LOCK) { return session.unsupported; } }
    public static String guardCaller() { synchronized (LOCK) { return session.lastGuardCaller; } }
    public static String guardKey() { synchronized (LOCK) { return session.lastGuardKey; } }
    public static String buildLabel() { synchronized (LOCK) { return session.lastBuild; } }

    public static String statusLine() {
        synchronized (LOCK) {
            return session.statusLine(SystemClock.elapsedRealtime());
        }
    }

    /** Enables the entry; default is OFF and GBL/PvP activity blocks enabling. */
    public static boolean setEnabled(boolean on) {
        final boolean blocked = on && gblActive();
        boolean ok;
        synchronized (LOCK) {
            ok = session.setEnabled(on, blocked);
            if (!ok) Log.i(TAG, "TeamLeader enable blocked: GBL/PvP active");
            else Log.i(TAG, "TeamLeader enabled=" + on + " template=" + session.npcTemplateId());
        }
        if (!on || !ok) stopNative();
        return ok;
    }

    public static void setLeader(int id) {
        synchronized (LOCK) { session.setLeader(id); }
    }

    public static void setNpcOverride(String value) {
        synchronized (LOCK) { session.setNpcTemplateOverride(value); }
    }

    public static void setTarget(int value) {
        synchronized (LOCK) { session.setTarget(value); }
    }

    public static void setCooldownMs(int value) {
        synchronized (LOCK) { session.setCooldownMs(value); }
    }

    public static void setJitterMs(int value) {
        synchronized (LOCK) { session.setJitterMs(value); }
    }

    public static void setPauseThreshold(int value) {
        synchronized (LOCK) { session.setPauseThreshold(value); }
    }

    public static boolean start() {
        final boolean blocked = gblActive();
        final long now = SystemClock.elapsedRealtime();
        boolean started;
        synchronized (LOCK) {
            started = session.start(now, blocked);
            if (started) {
                stopNative();
                discardNativeResult();
                Log.i(TAG, "op=NpcTrainStart NpcTemplateId=" + session.npcTemplateId()
                        + " target=" + session.target + " cooldown_ms=" + session.cooldownMs
                        + " jitter_ms=" + session.jitterMs + " pause_threshold=" + session.pauseThreshold);
            }
        }
        if (!started) {
            Log.i(TAG, "TeamLeader start refused: " + message());
            return false;
        }
        ensureLoop();
        return true;
    }

    public static void stop() {
        synchronized (LOCK) { session.stop(); }
        stopNative();
        Log.i(TAG, "TeamLeader stopped completed=" + completed() + "/" + target());
    }

    public static void reset() {
        synchronized (LOCK) { session.reset(); }
        stopNative();
        discardNativeResult();
        Log.i(TAG, "TeamLeader reset");
    }

    private static void stopNative() {
        try { nativeStopRound(); } catch (Throwable missing) { }
    }

    private static void discardNativeResult() {
        try {
            String json = nativePollResult();
            if (json == null) return;
            long seq = new JSONObject(json).optLong("seq", 0L);
            if (seq > lastSeq) lastSeq = seq;
        } catch (Throwable ignored) { }
    }

    private static void ensureLoop() {
        synchronized (LOCK) {
            if (loopRunning) return;
            loopRunning = true;
            if (scheduler == null) {
                scheduler = Executors.newSingleThreadExecutor(task -> {
                    Thread thread = new Thread(task, "PGRazor-TeamLeader");
                    thread.setDaemon(true);
                    return thread;
                });
            }
            scheduler.execute(() -> {
                try {
                    while (true) {
                        boolean keep;
                        synchronized (LOCK) { keep = session.running; }
                        if (!keep) break;
                        step();
                        try { Thread.sleep(100L); } catch (InterruptedException stopped) {
                            Thread.currentThread().interrupt();
                            break;
                        }
                    }
                } finally {
                    boolean restart;
                    synchronized (LOCK) {
                        loopRunning = false;
                        restart = session.running;
                    }
                    if (restart) ensureLoop();
                }
            });
        }
    }

    private static void step() {
        String json = null;
        try { json = nativePollResult(); } catch (Throwable missing) { }
        String logLine = null;
        String guardLine = null;
        String unsupportedLine = null;
        final String build = BuildVersion.NAME + "/0.441.2";
        if (json != null) {
            try {
                JSONObject o = new JSONObject(json);
                final long seq = o.optLong("seq", 0L);
                final boolean done = o.optInt("done", 0) != 0;
                final int start = o.optInt("start_result", -1);
                final int complete = o.optInt("complete_result", -1);
                final int localError = o.optInt("local_error", 0);
                final String errorText = o.optString("error", "");
                final String templateId = o.optString("npc_template_id", "");
                final long now = SystemClock.elapsedRealtime();
                final boolean gblNow = gblActive();
                boolean gblBlocked = false;
                boolean stopNow = false;
                synchronized (LOCK) {
                    if (seq > lastSeq) {
                        lastSeq = seq;
                        if (done && session.inFlight) {
                            int sample = session.jitterMs > 0 ? RANDOM.nextInt(session.jitterMs + 1) : 0;
                            final String caller = "TeamLeaderTrain.step";
                            final String key = errorText.isEmpty()
                                    ? "method:TeamLeaderVNextRpc" : "method:" + errorText;
                            session.onRound(now, start, complete, localError, errorText,
                                    caller, key, build, sample);
                            if (!session.running) stopNow = true;
                            logLine = session.npcTrainLogLine();
                            if (localError != 0 && !errorText.isEmpty()) {
                                guardLine = "op=NpcTrainGuard NpcTemplateId=" + templateId
                                        + " reason=" + errorText + " local_error=" + localError
                                        + " caller=" + caller + " key=" + key + " build=" + build;
                            }
                            if (localError != 0 && TeamLeaderTrainPolicy.REASON_NULL_METHOD_INFO.equals(errorText)) {
                                unsupportedLine = session.capturePendingLogLine();
                            }
                        }
                    }
                    if (session.running && !session.inFlight) {
                        if (gblNow) {
                            session.stop();
                            session.message = "Stopped: GBL/PvP match active";
                            gblBlocked = true;
                        } else if (session.readyToStartRound(now)) {
                            final String template = session.npcTemplateId();
                            final int completed = session.completed, target = session.target;
                            final int cooldown = session.cooldownMs, backoff = (int) session.backoffMs;
                            boolean ok = false;
                            try {
                                ok = nativeStartRound(template, completed, target, cooldown, backoff);
                            } catch (Throwable missing) {
                                session.onRound(now, -1, -1, 254, "native_start_round_failed",
                                        "TeamLeaderTrain.step", "method:TeamLeaderVNextRpc", build, 0);
                                logLine = session.npcTrainLogLine();
                            }
                            if (ok) session.noteRoundStarted();
                        }
                    }
                }
                if (stopNow || gblBlocked) {
                    // Stopping, pausing after errors or exhausting retries always clears the
                    // native busy flag so Batch GBL can start immediately.
                    stopNative();
                }
                if (gblBlocked) {
                    Log.i(TAG, "TeamLeader stopped: GBL/PvP match active");
                }
            } catch (Throwable bad) {
                Log.w(TAG, "TeamLeader result parse failed: " + bad.getClass().getSimpleName());
            }
        }
        if (guardLine != null) Log.i(TAG, guardLine);
        if (unsupportedLine != null) {
            Log.i(TAG, unsupportedLine);
            // Capture-pending keeps the native service roots alive for the next Start retry.
        }
        if (logLine != null) Log.i(TAG, logLine);
    }
}
