package dev.pgrazor;

import android.content.Context;
import android.content.SharedPreferences;
import android.util.Log;

/**
 * Java 8 configuration bridge for Smart Battle Gen automation.
 *
 * <p>The persisted preference {@link #PREF_POST_MATCH_CONTINUE} ("gbl_post_match_continue")
 * controls whether Batch PvP / Auto PvP may continue to the next match after the results
 * screen. The native side gates continuation on CombatRewardStatus: 1 (RewardsGranted),
 * 4 (NoRewards) and 5 (RewardsEligible) continue when enabled; 2 (MaxRewardsReceived)
 * and 3 (PlayerBagFull) back off. The preference is off by default.
 *
 * <p>Native methods are bound by JNI_OnLoad through RegisterNatives. A missing native
 * library is tolerated so the rest of the overlay still opens.
 */
public final class GblAutomationConfig {
    private static final String TAG = "PGRazorGBL";
    public static final String PREF_POST_MATCH_CONTINUE = "gbl_post_match_continue";
    private static final String PREFS_NAME = "pgrazor-gbl";
    private static final Object LOCK = new Object();
    private static volatile boolean loaded;
    private static volatile boolean postMatchContinue;

    private GblAutomationConfig() {
    }

    private static native void nativeSetPostMatchContinue(boolean enabled);

    private static native boolean nativeGetPostMatchContinue();

    /** Last loaded or set value; does not read SharedPreferences on its own. */
    public static boolean postMatchContinue() {
        synchronized (LOCK) {
            return postMatchContinue;
        }
    }

    /** Alias kept for callers that prefer the long form. */
    public static boolean isPostMatchContinueEnabled() {
        return postMatchContinue();
    }

    /** Loads the persisted preference once per process and pushes it to native. */
    public static void load(Context context) {
        if (context == null) return;
        SharedPreferences prefs = prefs(context);
        if (prefs == null) return;
        boolean enabled = prefs.getBoolean(PREF_POST_MATCH_CONTINUE, false);
        synchronized (LOCK) {
            postMatchContinue = enabled;
            loaded = true;
        }
        pushNative(enabled);
    }

    /** Persists the preference and updates the native gate immediately. */
    public static void setPostMatchContinue(Context context, boolean enabled) {
        synchronized (LOCK) {
            postMatchContinue = enabled;
            loaded = true;
        }
        SharedPreferences prefs = context == null ? null : prefs(context);
        if (prefs != null) {
            prefs.edit().putBoolean(PREF_POST_MATCH_CONTINUE, enabled).apply();
        }
        pushNative(enabled);
    }

    /** Returns the effective value, loading from SharedPreferences when needed. */
    public static boolean getPostMatchContinue(Context context) {
        synchronized (LOCK) {
            if (loaded) return postMatchContinue;
        }
        load(context);
        synchronized (LOCK) {
            return postMatchContinue;
        }
    }

    /** Reads the native gate directly; false when the native library is unavailable. */
    public static boolean nativePostMatchContinue() {
        try {
            return nativeGetPostMatchContinue();
        } catch (Throwable missing) {
            Log.w(TAG, "Native smart battle config unavailable: " + missing.getClass().getSimpleName());
            return postMatchContinue();
        }
    }

    /** Account reset hook: clears the in-memory state and the native gate. */
    public static void reset() {
        boolean previous;
        synchronized (LOCK) {
            previous = postMatchContinue;
            postMatchContinue = false;
            loaded = false;
        }
        if (previous) pushNative(false);
    }

    private static void pushNative(boolean enabled) {
        try {
            nativeSetPostMatchContinue(enabled);
        } catch (Throwable missing) {
            Log.w(TAG, "Native smart battle config unavailable: " + missing.getClass().getSimpleName());
        }
    }

    private static SharedPreferences prefs(Context context) {
        Context app = context.getApplicationContext();
        if (app == null) app = context;
        return app.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
    }
}
