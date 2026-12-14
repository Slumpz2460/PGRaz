package dev.pgrazor;

import java.util.Properties;
import java.util.Locale;
import android.os.SystemClock;
import org.json.JSONObject;

/** Persisted configuration and native status for the standalone Mass PokéStop Spin automation. */
final class MassPokeStopSpinSettings {
    static final int MIN_RADIUS_M = 25, MAX_RADIUS_M = 5000;
    static final int MIN_DELAY_MS = 250, MAX_DELAY_MS = 10000;
    static final int MAX_SPINS = 500;
    private static int radiusM = 500, delayMs = 1500, maxSpins;
    private static long token;
    private static int mode;
    private static int eligible, spun, skipped;
    private static long startedAt;
    private static String phase = "idle", message = "";

    private MassPokeStopSpinSettings() {}

    static synchronized void read(Properties p) {
        advanceToken();
        radiusM = bounded(p, "massSpinRadiusM", 500, MIN_RADIUS_M, MAX_RADIUS_M);
        delayMs = bounded(p, "massSpinDelayMs", 1500, MIN_DELAY_MS, MAX_DELAY_MS);
        maxSpins = bounded(p, "massSpinMax", 0, 0, MAX_SPINS);
        mode = 0;
        eligible = spun = skipped = 0;
        phase = "idle";
        message = "";
        startedAt = 0;
    }

    static synchronized void write(Properties p) {
        p.setProperty("massSpinRadiusM", Integer.toString(radiusM));
        p.setProperty("massSpinDelayMs", Integer.toString(delayMs));
        p.setProperty("massSpinMax", Integer.toString(maxSpins));
    }

    static synchronized void configure(int radius, int delay, int max) {
        if (radius < MIN_RADIUS_M || radius > MAX_RADIUS_M ||
            delay < MIN_DELAY_MS || delay > MAX_DELAY_MS || max < 0 || max > MAX_SPINS) {
            throw new IllegalArgumentException("Invalid Mass Spin settings");
        }
        radiusM = radius;
        delayMs = delay;
        maxSpins = max;
        Control.saveSettings();
    }

    static synchronized void preview() {
        advanceToken();
        mode = 1;
        eligible = spun = skipped = 0;
        phase = "scanning";
        message = "Scanning loaded PokéStops";
        startedAt = SystemClock.elapsedRealtime();
    }

    static synchronized boolean start() {
        if (blocked()) return false;
        advanceToken();
        mode = 2;
        eligible = spun = skipped = 0;
        phase = "scanning";
        message = "Preparing batch";
        startedAt = SystemClock.elapsedRealtime();
        return true;
    }

    static synchronized void stop() {
        advanceToken();
        mode = 0;
        phase = "stopped";
        message = "Stopped";
    }

    static synchronized void reset() {
        advanceToken();
        mode = 0;
        eligible = spun = skipped = 0;
        startedAt = 0;
        phase = "stopped";
        message = "Stopped";
    }

    static synchronized boolean running() { return mode == 2; }
    static synchronized int radiusM() { return radiusM; }
    static synchronized int delayMs() { return delayMs; }
    static synchronized int maxSpins() { return maxSpins; }
    static synchronized int eligible() { return eligible; }
    static synchronized int spun() { return spun; }
    static synchronized int skipped() { return skipped; }

    static synchronized String status() {
        long seconds = startedAt == 0 ? 0 : Math.max(0, SystemClock.elapsedRealtime() - startedAt) / 1000;
        String counts = String.format(Locale.US, "Eligible %d · Spun %d · Skipped %d · Time %d:%02d",
            eligible, spun, skipped, seconds / 60, seconds % 60);
        return message.isEmpty() ? phase + "\n" + counts : message + "\n" + counts;
    }

    static synchronized String config() {
        if (mode == 2 && blocked()) stop();
        return "MS1|" + token + "|" + mode + "|" + radiusM + "|" + delayMs + "|" + maxSpins;
    }

    private static void advanceToken() {
        token = token == Long.MAX_VALUE ? 1 : token + 1;
    }

    private static int bounded(int value, int min, int max) {
        return Math.max(min, Math.min(max, value));
    }

    static synchronized void publish(String detail) {
        try {
            JSONObject o = new JSONObject(detail);
            long incoming = Long.parseLong(o.optString("token", "0"));
            if (incoming != token) return;
            phase = o.optString("phase", phase);
            message = o.optString("message", message);
            eligible = bounded(o.optInt("eligible", eligible), 0, MAX_SPINS);
            spun = bounded(o.optInt("spun", spun), 0, MAX_SPINS);
            skipped = bounded(o.optInt("skipped", skipped), 0, MAX_SPINS);
            if ("done".equals(phase) || "error".equals(phase) || "stopped".equals(phase)) mode = 0;
        } catch (Exception ignored) {}
    }

    private static boolean blocked() {
        return !Control.canEnable() ||
            BatchPurifySettings.enabled() || BatchShowcaseSettings.enabled() ||
            BatchEvolutionSettings.enabled() || AutoRaid.running() || AutoRocket.running() ||
            AutoMax.running() || AutoGym.running() || StampRally.running() ||
            EzDailies.running() || GiftBatchSettings.running() || Friends.running() ||
            Trade.running() || OneShotAutomation.enabled();
    }

    private static int bounded(Properties p, String key, int fallback, int min, int max) {
        try {
            int value = Integer.parseInt(p.getProperty(key, Integer.toString(fallback)));
            return value < min || value > max ? fallback : value;
        }
        catch (RuntimeException invalid) { return fallback; }
    }
}
