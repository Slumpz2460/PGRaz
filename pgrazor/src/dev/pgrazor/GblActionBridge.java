package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Application;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.util.Log;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;
import java.io.IOException;
import java.util.Locale;
import java.util.TimeZone;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Java/overlay bridge for Auto PvP and Batch GBL. JNI calls {@link #dispatchAction(int, long)}
 * from the Unity owner thread; non-combat actions are queued on a daemon executor. Combat
 * actions (fast attack, charged move, shield) are dispatched natively in gbl_autopvp.cpp
 * through the shared VNext / smart-battle metadata handles, so they never use shell taps or
 * InputManager.injectInputEvent on non-root builds.
 *
 * <p>The engine only reads VNext BattleState / combat_host telemetry; this class handles
 * forfeit/reward screen taps and the overlay controls. It never calls a game RPC or spoofs an
 * outcome.
 */
public final class GblActionBridge {
    private static final String TAG = "PGRazorGBL";
    public static final int MODE_OFF = 0, MODE_AUTO_WIN = 1, MODE_AUTO_LOSS = 2, MODE_SCHEDULED = 3;
    public static final int ACTION_NONE = 0, ACTION_TAP_FAST = 1, ACTION_CHARGE_1 = 2, ACTION_CHARGE_2 = 3,
        ACTION_SHIELD_YES = 4, ACTION_SHIELD_NO = 5, ACTION_QUIT_MATCH = 6, ACTION_CLAIM_REWARD = 7;

    // Fixed internal tap zones for ordinary screen input; not persisted or user configurable.
    private static final int COORD_FAST = 0, COORD_CHARGE_1 = 1, COORD_CHARGE_2 = 2, COORD_SHIELD_YES = 3,
        COORD_SHIELD_NO = 4, COORD_BATTLE_MENU = 5, COORD_QUIT = 6, COORD_REWARD_DISMISS = 7;
    private static final double[][] DEFAULT_COORDS = {
        {0.50, 0.86}, {0.32, 0.84}, {0.68, 0.84}, {0.68, 0.76},
        {0.32, 0.76}, {0.93, 0.10}, {0.50, 0.80}, {0.50, 0.88}
    };

    /** Optional overlay/accessibility tap dispatcher. Coordinates are normalized 0..1. */
    public interface TapSink {
        boolean tap(float x, float y);
    }

    // coords must be initialized before INSTANCE: the constructor fills coords.
    private static final double[][] coords = new double[DEFAULT_COORDS == null ? 0 : DEFAULT_COORDS.length][2];
    private static final Object LOCK = new Object();
    private static final GblActionBridge INSTANCE = new GblActionBridge();
    private static final ExecutorService INPUT = Executors.newSingleThreadExecutor(task -> {
        Thread thread = new Thread(task, "PGRazor-GBL-input");
        thread.setDaemon(true);
        return thread;
    });
    private static volatile boolean registered;
    private static volatile boolean prefsLoaded;
    private static volatile TapSink tapSink;
    private static long nextToken = System.currentTimeMillis() > 0 ? System.currentTimeMillis() : 1;
    private static long lastIssuedToken;
    private static long activeToken;
    private static int activeMode;
    private static int selectedMode = MODE_SCHEDULED;
    private static int selectedDay = 1, selectedSet = 1;
    private static boolean shieldPolicy = true, customDay6Set5 = false;
    private static int day6Set5Wins = 0;
    private static boolean overlayEnabled = true;
    // HUD collapse state and the offline matchup card toggle (both persisted with overlay_enabled).
    private static boolean overlayCollapsed = false;
    private static boolean matchupCardEnabled = true;
    // Per-account league/team selection. Defaults keep prior behavior: AUTO rotation, any slot,
    // no preferred name, auto-pick on.
    private static int leagueTab = 0;  // 0 AUTO, 1 GREAT, 2 ULTRA, 3 MASTER, 4 CUP/EVENT
    private static int teamSlot = 0;
    private static String teamName = "";
    private static boolean autoTeam = true;
    private static String prefsAccount = "";
    // Kept as the English fallback label for the localized picker title below.
    private static final String LEAGUE_PICKER_TITLE = "League / cup";
    private static final String[] LEAGUE_TABS = {
        "AUTO (rotation)", "GREAT (GBL)", "ULTRA (UBL)", "MASTER (MBL)", "CUP / EVENT"
    };
    private static final String[] LEAGUE_KEYS = {"auto", "great", "ultra", "master", "cup"};
    private static final String[] MODE_LABELS = {"OFF", "AUTO_WIN (play to win)", "AUTO_LOSS (forfeit/tank)", "SCHEDULED (6-day plan)"};
    private static final String[] TEAM_SLOTS = {"Any party slot", "Preferred slot 1 (lead)", "Preferred slot 2", "Preferred slot 3"};
    private static final String[] DAYS = {"Day 1", "Day 2", "Day 3", "Day 4", "Day 5", "Day 6"};
    private static final String[] SETS = {"Set 1", "Set 2", "Set 3", "Set 4", "Set 5"};
    private static volatile boolean paused;
    // Overlay polling cache: the HUD refreshes at 10 Hz, so status/matchup JNI reads are
    // throttled and shared instead of hitting the native engine on every UI frame.
    private static final Object CACHE_LOCK = new Object();
    private static final long MATCHUP_TTL_MS = 400L;
    private static final long MATCHUP_FRESH_MS = 1600L;
    private static String cachedStatusJson = "";
    private static long cachedStatusAtMs;
    private static String cachedMatchupJson = "";
    private static long cachedMatchupAtMs;

    private GblActionBridge() {
        if (coords == null || DEFAULT_COORDS == null) return;
        int count = Math.min(coords.length, DEFAULT_COORDS.length);
        for (int i = 0; i < count; i++) {
            if (coords[i] == null || coords[i].length < 2) continue;
            if (DEFAULT_COORDS[i] == null || DEFAULT_COORDS[i].length < 2) continue;
            coords[i][0] = DEFAULT_COORDS[i][0];
            coords[i][1] = DEFAULT_COORDS[i][1];
        }
    }

    private static native void nativeSetGblBridge(GblActionBridge bridge);
    private static native void nativeSetGblMode(int mode, long sessionToken);
    private static native boolean nativeStartGblBatch(String dataDir, String accountId, String dayKey,
                                                      int startDay, int startSet, int mode,
                                                      long sessionToken, String options);
    private static native void nativeStopGblBatch();
    private static native String nativeGetGblStatusJson();
    private static native String nativeGetGblMatchupJson();
    private static native String nativeGetGblReaderLabels();
    private static native void nativeSetGblShieldPolicy(boolean enabled);

    /** Binds this singleton to the native callback trampoline. Safe to call repeatedly. */
    public static void ensureRegistered() {
        if (registered) return;
        synchronized (LOCK) {
            if (registered) return;
            if (INSTANCE == null) return;
            try {
                nativeSetGblBridge(INSTANCE);
                registered = true;
            } catch (Throwable missing) {
                Log.w(TAG, "Native GBL bridge unavailable: " + missing.getClass().getSimpleName());
            }
        }
        try {
            GblAutomationConfig.load(Control.application());
        } catch (Throwable ignored) { }
    }

    public static void setTapSink(TapSink sink) {
        tapSink = sink;
    }

    public static boolean running() {
        synchronized (LOCK) { return activeToken != 0; }
    }

    public static void reset() {
        final long token;
        final int mode, day, set;
        synchronized (LOCK) { token = activeToken; mode = activeMode; day = selectedDay; set = selectedSet; }
        logEntry("Stop", mode, day, set, token, "reset");
        ensureRegistered();
        try { nativeStopGblBatch(); } catch (Throwable ignored) { }
        synchronized (LOCK) {
            activeToken = 0;
            activeMode = 0;
        }
        paused = false;
        invalidateNativeCaches();
    }

    /** Immediate yield flag from the overlay: drops taps without stopping the session. */
    public static boolean paused() { return paused; }

    public static void setPaused(boolean value) {
        paused = value;
        final long token;
        final int mode;
        synchronized (LOCK) { token = activeToken; mode = activeMode != MODE_OFF ? activeMode : selectedMode; }
        if (token != 0 && running()) {
            ensureRegistered();
            boolean current;
            synchronized (LOCK) { current = activeToken == token; }
            if (current) {
                try { nativeSetGblMode(value ? MODE_OFF : mode, token); } catch (Throwable ignored) { }
            }
        }
        Log.i(TAG, "Overlay pause=" + value);
    }

    public static boolean overlayEnabled() {
        loadPrefs(Control.application());
        synchronized (LOCK) { return overlayEnabled; }
    }

    /** Persists the overlay switch for both the settings dialog and the overlay close button. */
    public static void setOverlayEnabled(boolean enabled) {
        Application app = Control.application();
        loadPrefs(app);
        synchronized (LOCK) { overlayEnabled = enabled; }
        savePrefs(app);
        Log.i(TAG, "Overlay enabled=" + enabled);
    }

    public static boolean overlayCollapsed() {
        loadPrefs(Control.application());
        synchronized (LOCK) { return overlayCollapsed; }
    }

    /** Persists the collapsed (compact W/L chip) state of the GBL overlay. */
    public static void setOverlayCollapsed(boolean collapsed) {
        Application app = Control.application();
        loadPrefs(app);
        synchronized (LOCK) { overlayCollapsed = collapsed; }
        savePrefs(app);
        Log.i(TAG, "Overlay collapsed=" + collapsed);
    }

    /** Clears any stale collapsed flag in memory and in prefs (battle start/end, relaunch). */
    public static void clearOverlayCollapsedState() {
        Application app = Control.application();
        boolean wasCollapsed;
        synchronized (LOCK) {
            wasCollapsed = overlayCollapsed;
            overlayCollapsed = false;
        }
        SharedPreferences p = prefs(app);
        if (p != null && p.contains("overlay_collapsed")) p.edit().remove("overlay_collapsed").apply();
        if (wasCollapsed) Log.i(TAG, "Overlay collapsed=false reason=stale_flag_cleared");
    }

    public static boolean matchupCardEnabled() {
        loadPrefs(Control.application());
        synchronized (LOCK) { return matchupCardEnabled; }
    }

    /** Persists the offline matchup card switch (read-only hint, never a combat decision). */
    public static void setMatchupCardEnabled(boolean enabled) {
        Application app = Control.application();
        loadPrefs(app);
        synchronized (LOCK) { matchupCardEnabled = enabled; }
        savePrefs(app);
        Log.i(TAG, "Matchup card enabled=" + enabled);
    }

    public static boolean shieldPolicy() {
        loadPrefs(Control.application());
        synchronized (LOCK) { return shieldPolicy; }
    }

    public static void setShieldPolicy(boolean enabled) {
        Application app = Control.application();
        loadPrefs(app);
        synchronized (LOCK) { shieldPolicy = enabled; }
        savePrefs(app);
        ensureRegistered();
        try { nativeSetGblShieldPolicy(enabled); } catch (Throwable ignored) { }
    }

    public static boolean tanking() {
        loadPrefs(Control.application());
        synchronized (LOCK) { return selectedMode == MODE_AUTO_LOSS; }
    }

    public static void setTanking(boolean on) {
        final long token;
        final int mode;
        Application app = Control.application();
        loadPrefs(app);
        synchronized (LOCK) {
            if (on) selectedMode = MODE_AUTO_LOSS;
            else if (selectedMode == MODE_AUTO_LOSS) selectedMode = MODE_SCHEDULED;
            mode = selectedMode;
            token = activeToken;
        }
        savePrefs(app);
        if (running() && token != 0) {
            ensureRegistered();
            boolean current;
            synchronized (LOCK) { current = activeToken == token; }
            if (current) {
                try { nativeSetGblMode(mode, token); } catch (Throwable ignored) { }
            }
        }
    }

    public static int leagueTab() {
        loadPrefs(Control.application());
        synchronized (LOCK) { return leagueTab; }
    }

    public static void setLeagueTab(int tab) {
        Application app = Control.application();
        loadPrefs(app);
        synchronized (LOCK) { leagueTab = clamp(tab, 0, LEAGUE_TABS.length - 1); }
        savePrefs(app);
    }

    public static String leagueTabLabel() {
        loadPrefs(Control.application());
        synchronized (LOCK) { return LEAGUE_TABS[clamp(leagueTab, 0, LEAGUE_TABS.length - 1)]; }
    }

    public static int teamSlot() {
        loadPrefs(Control.application());
        synchronized (LOCK) { return teamSlot; }
    }

    public static void setTeamSlot(int slot) {
        Application app = Control.application();
        loadPrefs(app);
        synchronized (LOCK) { teamSlot = clamp(slot, 0, 3); }
        savePrefs(app);
    }

    public static String teamName() {
        loadPrefs(Control.application());
        synchronized (LOCK) { return teamName == null ? "" : teamName; }
    }

    public static void setTeamName(String name) {
        Application app = Control.application();
        loadPrefs(app);
        String clean = name == null ? "" : name.trim();
        if (clean.length() > 64) clean = clean.substring(0, 64);
        synchronized (LOCK) { teamName = clean; }
        savePrefs(app);
    }

    public static boolean autoTeam() {
        loadPrefs(Control.application());
        synchronized (LOCK) { return autoTeam; }
    }

    public static void setAutoTeam(boolean enabled) {
        Application app = Control.application();
        loadPrefs(app);
        synchronized (LOCK) { autoTeam = enabled; }
        savePrefs(app);
    }

    /** On: starts a GBL session from the saved plan; off: stops the running session. */
    public static void setAutoBattle(boolean on) {
        if (on) {
            if (!running()) startSession(Control.application());
        } else if (running()) {
            stopSession();
        }
    }

    private static void invalidateNativeCaches() {
        synchronized (CACHE_LOCK) {
            cachedStatusJson = "";
            cachedStatusAtMs = 0;
            cachedMatchupJson = "";
            cachedMatchupAtMs = 0;
        }
    }

    /** Throttled native batch status JSON, shared by the HUD score/league reads. */
    private static String statusJsonCached(long ttlMs) {
        ensureRegistered();
        long now = System.currentTimeMillis();
        synchronized (CACHE_LOCK) {
            if (cachedStatusAtMs != 0 && now - cachedStatusAtMs < ttlMs) return cachedStatusJson;
        }
        String text = "";
        try {
            String raw = nativeGetGblStatusJson();
            if (raw != null) text = raw;
        } catch (Throwable ignored) { }
        synchronized (CACHE_LOCK) {
            cachedStatusJson = text;
            cachedStatusAtMs = now;
        }
        return text;
    }

    /** Detected active leagues and rules from the live league panel, for HUD/status text. */
    public static String leagueSummary() {
        try {
            String text = statusJsonCached(800L);
            if (!text.isEmpty()) {
                JSONObject o = new JSONObject(text);
                return o.optString("leagueSummary", "");
            }
        } catch (Throwable ignored) { }
        return "";
    }

    private static String leagueFallbackLine() {
        String tab = leagueTabLabel();
        if (tab != null && !tab.isEmpty() && !tab.startsWith("AUTO")) {
            // The chosen league is already cached/selected even before the panel scan finishes.
            return "using selected " + tab + (running() ? " (scan pending)" : "");
        }
        return "AUTO rotation (scan pending)";
    }

    /** League status with a clear non-blocking fallback instead of a stuck "detecting...". */
    public static String leagueStatusLine() {
        String summary = leagueSummary();
        return summary != null && !summary.isEmpty() ? summary : leagueFallbackLine();
    }

    /** Live CombatStateV2 / ICombatChallengeService reader labels for audit logs. */
    public static String readerLabels() {
        try {
            String labels = nativeGetGblReaderLabels();
            if (labels != null && !labels.isEmpty()) return labels;
        } catch (Throwable ignored) { }
        return "CombatStateV2=n/a ICombatChallengeService=n/a";
    }

    private static String telemetryStatusLine() {
        String labels = readerLabels();
        if (labels.contains("n/a")) labels += " (UI-button fallback)";
        return labels;
    }

    /** Read-only compact matchup snapshot for the overlay card ("" when unavailable). */
    public static String matchupJson() {
        ensureRegistered();
        try {
            String text = nativeGetGblMatchupJson();
            return text == null ? "" : text;
        } catch (Throwable ignored) { return ""; }
    }

    /** Matchup JSON shared between combat suppression and the card at a 400 ms cadence. */
    public static String cachedMatchupJson() {
        long now = System.currentTimeMillis();
        synchronized (CACHE_LOCK) {
            if (cachedMatchupAtMs != 0 && now - cachedMatchupAtMs < MATCHUP_TTL_MS) return cachedMatchupJson;
        }
        String text = matchupJson();
        synchronized (CACHE_LOCK) {
            // Never keep a stale inBattle/valid sample alive after the native side stops
            // reporting: the HUD hides on battle exit and the R menu stays open on the map.
            cachedMatchupJson = text == null ? "" : text;
            cachedMatchupAtMs = now;
            return cachedMatchupJson;
        }
    }

    /** True only while the native engine reports a fresh, valid live battle gate. */
    public static boolean inBattle() {
        if (!running()) return false;
        String text = cachedMatchupJson();
        if (text.isEmpty()) return false;
        long now = System.currentTimeMillis();
        synchronized (CACHE_LOCK) {
            if (cachedMatchupAtMs == 0 || now - cachedMatchupAtMs > MATCHUP_FRESH_MS) return false;
        }
        try {
            JSONObject o = new JSONObject(text);
            return o.optInt("valid", 0) != 0 && o.optInt("inBattle", 0) != 0;
        } catch (Throwable ignored) { return false; }
    }

    /** True when the active Pokemon has enough energy for a charged move (full charge). */
    public static boolean chargedReady() {
        if (!running()) return false;
        String text = cachedMatchupJson();
        if (text.isEmpty()) return false;
        try {
            JSONObject o = new JSONObject(text);
            if (o.optInt("valid", 0) == 0 || o.optInt("inBattle", 0) == 0) return false;
            JSONObject active = o.optJSONObject("active");
            if (active == null) return false;
            int energy = active.optInt("energy", -1);
            int c0 = 0, c1 = 0;
            JSONArray charged = active.optJSONArray("charged");
            if (charged != null) {
                JSONObject m0 = charged.optJSONObject(0);
                if (m0 != null) c0 = m0.optInt("energy", 0);
                JSONObject m1 = charged.optJSONObject(1);
                if (m1 != null) c1 = m1.optInt("energy", 0);
            }
            return GblSessionGuard.chargedReady(energy, c0, c1);
        } catch (Throwable ignored) { return false; }
    }

    /** Session wins/losses from the native batch status. Returns {wins, losses}. */
    public static int[] winsLosses() {
        try {
            String text = statusJsonCached(800L);
            if (!text.isEmpty()) {
                JSONObject o = new JSONObject(text);
                return new int[]{Math.max(0, o.optInt("wins", 0)), Math.max(0, o.optInt("losses", 0))};
            }
        } catch (Throwable ignored) { }
        return new int[]{0, 0};
    }

    /**
     * Clears a stale Java session token when the native batch session is inactive or its
     * token no longer matches. Called by the HUD/tick so runs never sit on Autodetecting...
     * or 0/0 after a native stop/restart. Returns true when a stale session was cleared.
     */
    public static boolean syncNativeStatus() {
        ensureRegistered();
        String text;
        synchronized (CACHE_LOCK) {
            // Read native status directly so a stale token is detected immediately.
            cachedStatusAtMs = 0;
        }
        text = statusJsonCached(0L);
        if (text.isEmpty()) return false;
        try {
            JSONObject o = new JSONObject(text);
            boolean active = o.optBoolean("active", false);
            long nativeToken = o.optLong("sessionToken", o.optLong("token", 0L));
            long staleToken = 0;
            int staleMode = 0, day = 0, set = 0;
            String reason = null;
            synchronized (LOCK) {
                reason = GblSessionGuard.staleReason(active, nativeToken, activeToken);
                if (reason != null) {
                    staleToken = activeToken;
                    staleMode = activeMode;
                    day = selectedDay;
                    set = selectedSet;
                    activeToken = 0;
                    activeMode = 0;
                }
            }
            if (staleToken != 0) {
                paused = false;
                logEntry("Stop", staleMode, day, set, staleToken, reason);
                invalidateNativeCaches();
                return true;
            }
        } catch (Throwable ignored) { }
        return false;
    }

    /** Starts a session from the current persisted settings; used by the dialog and overlay. */
    public static boolean startSession(Context context) {
        Application app = Control.application();
        if (app == null && context != null) {
            Context appCtx = context.getApplicationContext();
            app = appCtx instanceof Application ? (Application) appCtx : null;
        }
        if (app == null) {
            logEntry("Start", selectedMode, selectedDay, selectedSet, 0L, "early_return:game_context_unavailable");
            return false;
        }
        loadPrefs(app);
        // Only a live Team Leader round blocks Batch GBL. Stopped, paused or errored-out
        // training clears the busy flag so Batch GBL can start at once.
        if (TeamLeaderTrain.running()) {
            logEntry("Start", selectedMode, selectedDay, selectedSet, 0L, "early_return:team_leader_training_active");
            return false;
        }
        final int mode, day, set;
        final boolean shield, custom;
        final int customWins, accountLeagueTab, accountTeamSlot;
        final String accountTeamName;
        final boolean accountAutoTeam;
        synchronized (LOCK) {
            mode = selectedMode; day = selectedDay; set = selectedSet;
            shield = shieldPolicy; custom = customDay6Set5; customWins = day6Set5Wins;
            accountLeagueTab = clamp(leagueTab, 0, LEAGUE_KEYS.length - 1);
            accountTeamSlot = clamp(teamSlot, 0, 3);
            accountTeamName = teamName == null ? "" : teamName;
            accountAutoTeam = autoTeam;
        }
        if (mode == MODE_OFF) {
            logEntry("Start", mode, day, set, 0L, "early_return:mode_off");
            return false;
        }
        ensureRegistered();
        String account = AccountProfiles.currentId();
        if (account == null || account.isEmpty()) account = "local";
        String dayKey = String.valueOf(BatchShowcasePolicy.dayKey(System.currentTimeMillis(), TimeZone.getDefault()));
        // Options are built directly from the UI/prefs values (no hardcoded overrides).
        String options = GblTeamOptions.buildOptions(shield, custom, customWins, accountLeagueTab,
            accountTeamSlot, accountTeamName, accountAutoTeam);
        // Fresh Settings start: always allocate a new token and drop any stale local session
        // state before calling native, so a previous battle/session token cannot be reused.
        final long token = freshToken();
        paused = false;
        synchronized (LOCK) { activeToken = 0; activeMode = 0; }
        logEntry("Start", mode, day, set, token, "entry");
        boolean ok = false;
        try {
            ok = nativeStartGblBatch(app.getFilesDir().getAbsolutePath(), account, dayKey,
                day, set, mode, token, options);
        } catch (Throwable failure) {
            Log.w(TAG, "Start failed: " + failure);
            logEntry("Start", mode, day, set, token,
                "native_start_exception:" + failure.getClass().getSimpleName());
        }
        if (ok) {
            synchronized (LOCK) { activeToken = token; activeMode = mode; }
            paused = false;
            logEntry("Start", mode, day, set, token, "started");
            savePrefs(app);
        } else {
            logEntry("Start", mode, day, set, token, "native_start_rejected");
        }
        invalidateNativeCaches();
        return ok;
    }

    public static void stopSession() {
        final long token;
        final int mode, day, set;
        synchronized (LOCK) { token = activeToken; mode = activeMode; day = selectedDay; set = selectedSet; }
        logEntry("Stop", mode, day, set, token, "ui_stop");
        ensureRegistered();
        try { nativeStopGblBatch(); } catch (Throwable failure) {
            Log.w(TAG, "Stop failed: " + failure);
            logEntry("Stop", mode, day, set, token, "native_stop_exception:" + failure.getClass().getSimpleName());
        }
        synchronized (LOCK) { activeToken = 0; activeMode = 0; }
        paused = false;
        invalidateNativeCaches();
    }

    /** Called by the JNI trampoline after its token check. Never blocks the Unity thread. */
    public void dispatchAction(int actionCode, long sessionToken) {
        final long expected;
        synchronized (LOCK) { expected = activeToken; }
        if (expected == 0 || sessionToken != expected) return;
        if (paused) return;
        if (actionCode <= ACTION_NONE || actionCode > ACTION_CLAIM_REWARD) return;
        enqueue(actionCode);
    }

    private static void enqueue(final int actionCode) {
        INPUT.execute(() -> performAction(actionCode));
    }

    private static void performAction(int actionCode) {
        switch (actionCode) {
            // Fast-taps, charged moves and shield decisions are dispatched natively in
            // gbl_autopvp.cpp through the VNext / smart-battle metadata handles. Never
            // call InputManager.injectInputEvent (or a shell `input tap`) for them: on a
            // non-root UID that fails with a permission denial and stalls GBL.
            case ACTION_TAP_FAST:
            case ACTION_CHARGE_1:
            case ACTION_CHARGE_2:
            case ACTION_SHIELD_YES:
            case ACTION_SHIELD_NO:
                break;
            case ACTION_QUIT_MATCH:
                tapCoordinate(COORD_BATTLE_MENU);
                try { Thread.sleep(320); } catch (InterruptedException interrupted) { Thread.currentThread().interrupt(); return; }
                tapCoordinate(COORD_QUIT);
                break;
            case ACTION_CLAIM_REWARD: tapCoordinate(COORD_REWARD_DISMISS); break;
            default: break;
        }
    }

    private static void tapCoordinate(int index) {
        if (coords == null || index < 0 || index >= coords.length) return;
        final double x, y;
        synchronized (LOCK) {
            if (coords[index] == null || coords[index].length < 2) return;
            x = coords[index][0];
            y = coords[index][1];
        }
        TapSink sink = tapSink;
        if (sink != null) {
            try { if (sink.tap((float) x, (float) y)) return; }
            catch (Throwable failure) { Log.w(TAG, "Tap sink failed: " + failure); }
        }
        Application app = Control.application();
        if (app == null) return;
        int[] point = mapTap(app, x, y);
        runInputTap(point[0], point[1]);
    }

    /** Maps normalized game coordinates into the safe content area, with aspect/Y-offset scaling. */
    private static int[] mapTap(Application app, double x, double y) {
        int width = app.getResources().getDisplayMetrics().widthPixels;
        int height = app.getResources().getDisplayMetrics().heightPixels;
        int left = 0, top = 0, contentW = width, contentH = height;
        try {
            android.view.WindowManager wm =
                (android.view.WindowManager) app.getSystemService(Context.WINDOW_SERVICE);
            if (wm != null && android.os.Build.VERSION.SDK_INT >= 30) {
                android.view.WindowMetrics metrics = wm.getCurrentWindowMetrics();
                android.graphics.Rect bounds = metrics.getBounds();
                width = bounds.width();
                height = bounds.height();
                android.graphics.Insets bars = metrics.getWindowInsets().getInsetsIgnoringVisibility(
                    android.view.WindowInsets.Type.systemBars() | android.view.WindowInsets.Type.displayCutout());
                left = bars.left;
                top = bars.top;
                contentW = Math.max(1, width - bars.left - bars.right);
                contentH = Math.max(1, height - bars.top - bars.bottom);
            } else if (wm != null) {
                android.util.DisplayMetrics real = new android.util.DisplayMetrics();
                wm.getDefaultDisplay().getRealMetrics(real);
                width = real.widthPixels;
                height = real.heightPixels;
                contentW = width;
                contentH = height;
            }
        } catch (Throwable ignored) { }
        double ny = y;
        double aspect = (double) contentH / Math.max(1, contentW);
        if (y > 0.6) {
            double extra = Math.max(0.0, aspect - (16.0 / 9.0));
            ny = Math.min(0.98, y + extra * 0.18);
        }
        int px = Math.max(0, Math.min(width - 1, (int) Math.round(left + x * contentW)));
        int py = Math.max(0, Math.min(height - 1, (int) Math.round(top + ny * contentH)));
        return new int[]{px, py};
    }

    /** Shell input fallback. Runs only on the daemon input executor, never the UI thread. */
    private static void runInputTap(int x, int y) {
        // Non-root builds never call su, so Magisk cannot prompt for root.
        if (PgAssets.rooted()) {
            final String command = "input tap " + x + " " + y;
            Process process = null;
            try {
                process = new ProcessBuilder("su", "-c", command).redirectErrorStream(true).start();
                process.getOutputStream().close();
                process.getInputStream().close();
                if (process.waitFor(2, TimeUnit.SECONDS) && process.exitValue() == 0) return;
            } catch (IOException | InterruptedException failure) {
                if (failure instanceof InterruptedException) Thread.currentThread().interrupt();
            } finally {
                if (process != null) process.destroy();
            }
        }
        Process process = null;
        try {
            process = new ProcessBuilder("input", "tap", String.valueOf(x), String.valueOf(y))
                .redirectErrorStream(true).start();
            process.getOutputStream().close();
            process.getInputStream().close();
            process.waitFor(2, TimeUnit.SECONDS);
        } catch (IOException | InterruptedException failure) {
            if (failure instanceof InterruptedException) Thread.currentThread().interrupt();
            Log.w(TAG, "Input tap failed: " + failure.getClass().getSimpleName());
        } finally {
            if (process != null) process.destroy();
        }
    }

    private static long freshToken() {
        synchronized (LOCK) {
            do {
                if (nextToken == Long.MAX_VALUE) nextToken = 1;
                else nextToken++;
            } while (nextToken == 0 || nextToken == activeToken || nextToken == lastIssuedToken);
            lastIssuedToken = nextToken;
            return nextToken;
        }
    }

    /** Days 1..6 x sets 1..5. Returns {wins, losses, win_cap, loss_cap}. */
    static int[] schedule(int day, int set, boolean customSet5, int customWins) {
        final int[][] table = {
            {0,5, 0,5, 0,5, 0,5, 0,5},
            {1,4, 1,4, 1,4, 1,4, 0,5},
            {5,0, 3,2, 3,2, 4,1, 3,2},
            {4,1, 4,1, 0,5, 5,0, 5,0},
            {5,0, 5,0, 5,0, 5,0, 5,0},
            {5,0, 5,0, 0,5, 3,2, 0,5}
        };
        if (day < 1 || day > 6 || set < 1 || set > 5) return new int[]{0, 0, 0, 0};
        int wins = table[day - 1][(set - 1) * 2], losses = table[day - 1][(set - 1) * 2 + 1];
        if (day == 6 && set == 5 && customSet5) {
            wins = Math.max(0, Math.min(5, customWins));
            losses = 5 - wins;
        }
        int winCap = wins, lossCap = losses;
        if (day == 6 && set == 4) winCap = 3;
        return new int[]{wins, losses, winCap, lossCap};
    }

    private static SharedPreferences prefs(Context context) {
        if (context == null) return null;
        return context.getApplicationContext().getSharedPreferences("pgrazor-gbl", Context.MODE_PRIVATE);
    }

    private static String jsonEscape(String value) {
        if (value == null) return "";
        return value.replace("\\", "\\\\").replace("\"", "\\\"");
    }

    private static String accountKey() {
        String account = null;
        try { account = AccountProfiles.currentId(); } catch (Throwable ignored) { }
        return (account == null || account.isEmpty()) ? "local" : account;
    }

    private static void loadPrefs(Context context) {
        String account = accountKey();
        if (prefsLoaded && account.equals(prefsAccount)) return;
        SharedPreferences p = prefs(context);
        if (p == null) return;
        final boolean firstLoad = !prefsLoaded;
        synchronized (LOCK) {
            selectedMode = clampMode(p.getInt("mode", MODE_SCHEDULED));
            selectedDay = clamp(p.getInt("day", 1), 1, 6);
            selectedSet = clamp(p.getInt("set", 1), 1, 5);
            shieldPolicy = p.getBoolean("shieldPolicy", true);
            customDay6Set5 = p.getBoolean("customDay6Set5", false);
            day6Set5Wins = clamp(p.getInt("day6Set5Wins", 0), 0, 5);
            overlayEnabled = p.getBoolean("overlay_enabled", true);
            // App relaunch starts expanded: a collapsed flag persisted by a previous process
            // is stale and must not strand the overlay as a compact bar/chip.
            overlayCollapsed = firstLoad ? false : p.getBoolean("overlay_collapsed", false);
            matchupCardEnabled = p.getBoolean("matchup_card_enabled", true);
            // Per-account league tab and team prefs; legacy keys remain the defaults.
            leagueTab = clamp(p.getInt("league_" + account, p.getInt("league", 0)), 0, LEAGUE_TABS.length - 1);
            teamSlot = clamp(p.getInt("teamSlot_" + account, p.getInt("teamSlot", 0)), 0, 3);
            teamName = p.getString("teamName_" + account, p.getString("teamName", ""));
            if (teamName == null) teamName = "";
            if (teamName.length() > 64) teamName = teamName.substring(0, 64);
            autoTeam = p.getBoolean("autoTeam_" + account, p.getBoolean("autoTeam", true));
            prefsAccount = account;
        }
        if (firstLoad && p.contains("overlay_collapsed")) p.edit().remove("overlay_collapsed").apply();
        prefsLoaded = true;
    }

    private static void savePrefs(Context context) {
        SharedPreferences p = prefs(context);
        if (p == null) return;
        SharedPreferences.Editor editor = p.edit();
        String account = accountKey();
        synchronized (LOCK) {
            editor.putInt("mode", selectedMode).putInt("day", selectedDay).putInt("set", selectedSet)
                .putBoolean("shieldPolicy", shieldPolicy).putBoolean("customDay6Set5", customDay6Set5)
                .putInt("day6Set5Wins", day6Set5Wins)
                .putBoolean("overlay_enabled", overlayEnabled)
                .putBoolean("overlay_collapsed", overlayCollapsed)
                .putBoolean("matchup_card_enabled", matchupCardEnabled)
                .putInt("league_" + account, leagueTab).putInt("teamSlot_" + account, teamSlot)
                .putString("teamName_" + account, teamName == null ? "" : teamName)
                .putBoolean("autoTeam_" + account, autoTeam);
        }
        editor.apply();
    }

    private static int clamp(int value, int low, int high) {
        return Math.max(low, Math.min(high, value));
    }
    private static double clamp(double value, double low, double high) {
        return Math.max(low, Math.min(high, value));
    }
    private static int clampMode(int mode) {
        return mode >= MODE_OFF && mode <= MODE_SCHEDULED ? mode : MODE_SCHEDULED;
    }

    private static String modeName(int mode) {
        switch (mode) {
            case MODE_AUTO_WIN: return "AUTO_WIN";
            case MODE_AUTO_LOSS: return "AUTO_LOSS";
            case MODE_SCHEDULED: return "SCHEDULED";
            default: return "OFF";
        }
    }

    private static void logEntry(String op, int mode, int day, int set, long token, String reason) {
        boolean runtimeEnabled = false;
        boolean foregroundGate = false;
        try {
            runtimeEnabled = Control.engine != null && Control.engine.enabled;
            foregroundGate = Control.connected() && (Control.spoofing() || Control.active());
        } catch (Throwable ignored) { }
        int busyFlags = 0;
        synchronized (LOCK) {
            if (activeToken != 0) busyFlags |= 1;
            if (registered) busyFlags |= 2;
            if (prefsLoaded) busyFlags |= 4;
        }
        Log.i(TAG, op + " mode=" + mode + "(" + modeName(mode) + ") day=" + day + " set=" + set
            + " sessionToken=" + token + " runtimeEnabled=" + runtimeEnabled
            + " foregroundGate=" + foregroundGate + " busyFlags=0x" + Integer.toHexString(busyFlags)
            + " guardReason=" + (reason == null ? "none" : reason)
            + " " + readerLabels());
    }

    public static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        ensureRegistered();
        loadPrefs(activity);
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui);
        body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16);
        body.setPadding(pad, pad, pad, pad + Theme.dp(ui, 12));

        TextView explanation = new TextView(ui);
        explanation.setText("Auto PvP opens the Battle hub, locates and clicks the chosen league tab/card "
            + "(AUTO rotation, Great, Ultra, Master or Cup/Event), auto-picks and confirms a legal team, and starts "
            + "the match through the game's own buttons. Inside a battle it reads the live VNext state and sends "
            + "ordinary taps: fast attack, charged attacks as soon as energy meets the move cost, Protect Shields "
            + "with the kPvp policy, forfeit on tank matches, and reward dismiss on results. SCHEDULED follows the "
            + "6-day / 5-set GBL tanking plan and saves progress per account and day. It never spoofs a win or "
            + "calls a game RPC.");
        body.addView(explanation);

        final Button modePick = SettingsUi.button(ui, "Mode: " + MODE_LABELS[clamp(selectedMode, 0, MODE_LABELS.length - 1)]);
        body.addView(modePick);

        final Switch shield = toggleRow(ui, body, "Use Protect Shields in win matches (battle_tactics kPvp policy)");
        final Switch showOverlay = toggleRow(ui, body, "Show in-battle W/L & GBL control box");
        showOverlay.setChecked(overlayEnabled());
        showOverlay.setOnCheckedChangeListener((v, checked) -> setOverlayEnabled(checked));
        final Switch matchupCard = toggleRow(ui, body, "Show compact matchup card while the GBL box is expanded (offline, read-only)");
        matchupCard.setChecked(matchupCardEnabled());
        matchupCard.setOnCheckedChangeListener((v, checked) -> setMatchupCardEnabled(checked));

        final Button leaguePick = SettingsUi.button(ui, "League tab: " + LEAGUE_TABS[clamp(leagueTab, 0, LEAGUE_TABS.length - 1)]);
        body.addView(leaguePick);

        final Switch autoTeamBox = toggleRow(ui, body, "Auto-pick and confirm team (CP cap, cup types, Mega rules)");
        final Button teamSlotPick = SettingsUi.button(ui, "Party slot: " + TEAM_SLOTS[clamp(teamSlot, 0, TEAM_SLOTS.length - 1)]);
        body.addView(teamSlotPick);
        EditText teamNameEdit = new EditText(ui);
        teamNameEdit.setSingleLine(true);
        teamNameEdit.setHint("Preferred party name (optional, species or nickname)");
        body.addView(teamNameEdit);

        LinearLayout selectors = new LinearLayout(ui);
        selectors.setOrientation(LinearLayout.HORIZONTAL);
        final Button dayPick = SettingsUi.button(ui, "Day: " + DAYS[clamp(selectedDay, 1, DAYS.length) - 1]);
        final Button setPick = SettingsUi.button(ui, "Set: " + SETS[clamp(selectedSet, 1, SETS.length) - 1]);
        LinearLayout.LayoutParams pickLeft = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        pickLeft.rightMargin = Theme.dp(ui, 4);
        LinearLayout.LayoutParams pickRight = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        pickRight.leftMargin = Theme.dp(ui, 4);
        selectors.addView(dayPick, pickLeft);
        selectors.addView(setPick, pickRight);
        body.addView(selectors);

        final Switch customD6 = toggleRow(ui, body, "Custom Day 6 Set 5 (default 0/5)");
        EditText d6Wins = new EditText(ui);
        d6Wins.setSingleLine(true);
        d6Wins.setInputType(InputType.TYPE_CLASS_NUMBER);
        d6Wins.setHint("Day 6 Set 5 wins (0-5)");
        body.addView(d6Wins);

        final TextView planText = new TextView(ui);
        body.addView(planText);
        LinearLayout statusCard = new LinearLayout(ui);
        statusCard.setOrientation(LinearLayout.VERTICAL);
        statusCard.setTag(SettingsUi.TAG_CARD, Boolean.TRUE);
        statusCard.setPadding(Theme.dp(ui, 12), Theme.dp(ui, 10), Theme.dp(ui, 12), Theme.dp(ui, 12));
        final TextView statusTitle = new TextView(ui);
        statusTitle.setText("SESSION · W/L");
        statusTitle.setTextSize(Theme.TYPE_MICRO);
        statusTitle.setTypeface(Theme.medium());
        statusTitle.setLetterSpacing(0.06f);
        statusCard.addView(statusTitle);
        final TextView status = new TextView(ui);
        status.setTypeface(Theme.mono());
        status.setTextSize(Theme.TYPE_META);
        status.setPadding(0, Theme.dp(ui, 6), 0, 0);
        status.setLineSpacing(0f, 1.25f);
        statusCard.addView(status);
        body.addView(statusCard);

        Button start = new Button(ui); start.setAllCaps(false); start.setText("Start");
        LinearLayout.LayoutParams startParams = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        startParams.topMargin = Theme.dp(ui, 8);
        body.addView(start, startParams);
        Button stop = new Button(ui); stop.setAllCaps(false); stop.setText("Stop"); body.addView(stop);

        synchronized (LOCK) {
            shield.setChecked(shieldPolicy);
            autoTeamBox.setChecked(autoTeam);
            teamNameEdit.setText(teamName);
            customD6.setChecked(customDay6Set5);
            d6Wins.setText(String.valueOf(day6Set5Wins));
        }
        showOverlay.setChecked(overlayEnabled());

        ScrollView scroll = new ScrollView(ui);
        scroll.setFillViewport(true);
        scroll.setClipToPadding(false);
        scroll.addView(body);
        AlertDialog dialog = new AlertDialog.Builder(ui).setTitle("Auto PvP / Batch GBL").setView(scroll)
            .setPositiveButton("Close", null).create();
        Handler handler = new Handler(Looper.getMainLooper());

        Runnable[] update = new Runnable[1];
        Runnable refreshControls = () -> {
            synchronized (LOCK) {
                if (selectedMode < 0 || selectedMode > 3) selectedMode = MODE_SCHEDULED;
                if (selectedDay < 1 || selectedDay > DAYS.length) selectedDay = 1;
                if (selectedSet < 1 || selectedSet > SETS.length) selectedSet = 1;
                shieldPolicy = shield.isChecked();
                customDay6Set5 = customD6.isChecked();
                try { day6Set5Wins = clamp(Integer.parseInt(d6Wins.getText().toString().trim()), 0, 5); }
                catch (NumberFormatException ignored) { day6Set5Wins = 0; }
                leagueTab = clamp(leagueTab, 0, LEAGUE_TABS.length - 1);
                teamSlot = clamp(teamSlot, 0, TEAM_SLOTS.length - 1);
                autoTeam = autoTeamBox.isChecked();
                teamName = teamNameEdit.getText().toString().trim();
                if (teamName.length() > 64) teamName = teamName.substring(0, 64);
            }
            modePick.setText("Mode: " + MODE_LABELS[clamp(selectedMode, 0, MODE_LABELS.length - 1)]);
            leaguePick.setText("League tab: " + LEAGUE_TABS[clamp(leagueTab, 0, LEAGUE_TABS.length - 1)]);
            teamSlotPick.setText("Party slot: " + TEAM_SLOTS[clamp(teamSlot, 0, TEAM_SLOTS.length - 1)]);
            dayPick.setText(DAYS[clamp(selectedDay, 1, DAYS.length) - 1]);
            setPick.setText(SETS[clamp(selectedSet, 1, SETS.length) - 1]);
            int[] plan = schedule(selectedDay, selectedSet, customDay6Set5, day6Set5Wins);
            planText.setText(String.format(Locale.US, "Plan Day %d Set %d: %d wins / %d losses (win cap %d, loss cap %d)",
                selectedDay, selectedSet, plan[0], plan[1], plan[2], plan[3]));
            boolean active = running();
            boolean scheduled = selectedMode == MODE_SCHEDULED;
            shield.setEnabled(!active);
            modePick.setEnabled(!active);
            dayPick.setEnabled(!active && scheduled);
            setPick.setEnabled(!active && scheduled);
            customD6.setEnabled(!active && scheduled);
            d6Wins.setEnabled(!active && scheduled && customD6.isChecked());
            leaguePick.setEnabled(!active);
            autoTeamBox.setEnabled(!active);
            teamSlotPick.setEnabled(!active && autoTeam);
            teamNameEdit.setEnabled(!active && autoTeam);
            start.setEnabled(!active && selectedMode != MODE_OFF);
            stop.setEnabled(active);
            boolean showBox = overlayEnabled();
            if (showOverlay.isChecked() != showBox) showOverlay.setChecked(showBox);
            boolean showCard = matchupCardEnabled();
            if (matchupCard.isChecked() != showCard) matchupCard.setChecked(showCard);
            status.setText(statusText());
        };
        update[0] = refreshControls;

        Runnable refresh = new Runnable() {
            public void run() {
                if (!dialog.isShowing()) return;
                refreshNativeStatus();
                refreshControls.run();
                handler.postDelayed(this, 500);
            }
        };

        modePick.setOnClickListener(v -> {
            if (running()) return;
            SheetPicker.show(activity, "Mode", MODE_LABELS, selectedMode, index -> {
                if (running() || index < 0 || index >= MODE_LABELS.length) return;
                final int day, set;
                final long token;
                final boolean changed;
                synchronized (LOCK) {
                    changed = index != selectedMode;
                    selectedMode = index;
                    day = selectedDay;
                    set = selectedSet;
                    token = activeToken;
                }
                if (changed) logEntry("ModeChange", index, day, set, token, "ui_mode_selection");
                refreshControls.run();
            });
        });
        shield.setOnCheckedChangeListener((v, checked) -> refreshControls.run());
        leaguePick.setOnClickListener(v -> {
            if (running()) return;
            String pickerTitle = I18n.t("league_cup_picker");
            if (pickerTitle == null || pickerTitle.isEmpty()
                || pickerTitle.equals("league_cup_picker")) pickerTitle = LEAGUE_PICKER_TITLE;
            SheetPicker.show(activity, pickerTitle, LEAGUE_TABS, clamp(leagueTab, 0, LEAGUE_TABS.length - 1), index -> {
                if (!running()) setLeagueTab(index);
                refreshControls.run();
            });
        });
        autoTeamBox.setOnCheckedChangeListener((v, checked) -> {
            if (!running()) setAutoTeam(checked);
            refreshControls.run();
        });
        teamSlotPick.setOnClickListener(v -> {
            if (running() || !autoTeamBox.isChecked()) return;
            SheetPicker.show(activity, "Party / team slot", TEAM_SLOTS, clamp(teamSlot, 0, TEAM_SLOTS.length - 1), index -> {
                if (!running()) setTeamSlot(index);
                refreshControls.run();
            });
        });
        teamNameEdit.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int start, int count, int after) { }
            public void onTextChanged(CharSequence s, int start, int before, int count) {
                if (!running()) setTeamName(s == null ? "" : s.toString());
                refreshControls.run();
            }
            public void afterTextChanged(Editable s) { }
        });
        customD6.setOnCheckedChangeListener((v, checked) -> refreshControls.run());
        dayPick.setOnClickListener(v -> {
            if (running()) return;
            SheetPicker.show(activity, "Schedule day", DAYS, clamp(selectedDay, 1, DAYS.length) - 1, index -> {
                selectedDay = index + 1;
                refreshControls.run();
            });
        });
        setPick.setOnClickListener(v -> {
            if (running()) return;
            SheetPicker.show(activity, "Schedule set", SETS, clamp(selectedSet, 1, SETS.length) - 1, index -> {
                selectedSet = index + 1;
                refreshControls.run();
            });
        });
        TextWatcher watcher = new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int start, int count, int after) { }
            public void onTextChanged(CharSequence s, int start, int before, int count) { refreshControls.run(); }
            public void afterTextChanged(Editable s) { }
        };
        d6Wins.addTextChangedListener(watcher);

        start.setOnClickListener(v -> {
            synchronized (LOCK) {
                if (selectedDay < 1 || selectedDay > DAYS.length) selectedDay = 1;
                if (selectedSet < 1 || selectedSet > SETS.length) selectedSet = 1;
                shieldPolicy = shield.isChecked();
                customDay6Set5 = customD6.isChecked();
                try { day6Set5Wins = clamp(Integer.parseInt(d6Wins.getText().toString().trim()), 0, 5); }
                catch (NumberFormatException ignored) { day6Set5Wins = 0; }
                leagueTab = clamp(leagueTab, 0, LEAGUE_TABS.length - 1);
                teamSlot = clamp(teamSlot, 0, TEAM_SLOTS.length - 1);
                autoTeam = autoTeamBox.isChecked();
                teamName = teamNameEdit.getText().toString().trim();
                if (teamName.length() > 64) teamName = teamName.substring(0, 64);
            }
            if (selectedMode == MODE_OFF) {
                logEntry("Start", selectedMode, selectedDay, selectedSet, 0L, "early_return:mode_off");
                return;
            }
            boolean ok = startSession(activity);
            if (!ok) showAnchoredToast(activity, "Could not start Batch GBL.");
            refreshControls.run();
        });

        stop.setOnClickListener(v -> {
            stopSession();
            refreshControls.run();
        });

        DialogLifecycle.bind(activity, dialog, () -> handler.removeCallbacks(refresh));
        dialog.setOnShowListener(d -> {
            Theme.style(body);
            statusTitle.setTextColor(Theme.accent());
            status.setTextColor(Theme.muted());
            Theme.chrome(dialog);
            Theme.card(dialog);
            handler.post(refresh);
        });
        dialog.show();
    }

    /** Error toast anchored at the top so it never covers the Stop button at the bottom. */
    private static void showAnchoredToast(Activity activity, String message) {
        if (activity == null || message == null) return;
        try {
            Toast toast = Toast.makeText(activity, message, Toast.LENGTH_SHORT);
            toast.setGravity(Gravity.TOP | Gravity.CENTER_HORIZONTAL, 0, Theme.dp(activity, 72));
            toast.show();
        } catch (Throwable ignored) { }
    }

    /** One inline switch row: label on the left, standard switch on the right. */
    private static Switch toggleRow(Context ui, LinearLayout body, String label) {
        LinearLayout row = new LinearLayout(ui);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(Theme.dp(ui, 48));
        row.setPadding(Theme.dp(ui, 8), Theme.dp(ui, 4), Theme.dp(ui, 4), Theme.dp(ui, 4));
        TextView text = new TextView(ui);
        text.setText(label);
        text.setTextSize(Theme.TYPE_BODY);
        text.setMaxLines(2);
        row.addView(text, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        Switch sw = new Switch(ui);
        sw.setContentDescription(label);
        row.addView(sw, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        body.addView(row);
        return sw;
    }

    private static void refreshNativeStatus() {
        syncNativeStatus();
    }

    private static String statusText() {
        ensureRegistered();
        String json = null;
        try { json = nativeGetGblStatusJson(); } catch (Throwable ignored) { }
        if (json != null) {
            try {
                JSONObject o = new JSONObject(json);
                int day = o.optInt("day", selectedDay);
                int set = o.optInt("setIndex", selectedSet);
                int wins = o.optInt("wins", 0), losses = o.optInt("losses", 0);
                int matchIndex = o.optInt("matchIndex", wins + losses);
                int winCap = o.optInt("winCap", schedule(day, set, customDay6Set5, day6Set5Wins)[2]);
                int lossCap = o.optInt("lossCap", schedule(day, set, customDay6Set5, day6Set5Wins)[3]);
                int completed = o.optInt("completedSets", 0);
                String phase = o.optString("phase", running() ? "running" : "idle");
                if (!running() && "running".equals(phase)) phase = "idle";
                String message = o.optString("message", "");
                String leagues = o.optString("leagueSummary", "");
                StringBuilder sb = new StringBuilder();
                sb.append(phase).append(": ").append(message)
                    .append("\nActive set ").append(Math.min(5, matchIndex + 1)).append("/5")
                    .append("  |  W/L: ").append(wins).append("/").append(losses)
                    .append(" (caps ").append(winCap).append("/").append(lossCap).append(")")
                    .append("  |  Completed sets: ").append(completed)
                    .append("\nLeague tab: ").append(leagueTabLabel())
                    .append("  |  Leagues: ").append(leagues.isEmpty() ? leagueFallbackLine() : leagues);
                final long token = activeToken;
                if (running() && token > 0) sb.append("\nSession token: ").append(token);
                sb.append("\nTelemetry: ").append(telemetryStatusLine());
                return sb.toString();
            } catch (Throwable ignored) { }
        }
        synchronized (LOCK) {
            String base = String.format(Locale.US, "%s  |  %s selected  |  Day %d Set %d  |  Tab: %s  |  Team: %s",
                running() ? "Running" : "Idle", modeName(selectedMode), selectedDay, selectedSet,
                LEAGUE_TABS[clamp(leagueTab, 0, LEAGUE_TABS.length - 1)],
                GblTeamOptions.teamPinned(autoTeam, teamSlot, teamName) ? "current" : "auto-pick");
            if (running() && activeToken > 0) base += "  |  Session token: " + activeToken;
            return base;
        }
    }

}
