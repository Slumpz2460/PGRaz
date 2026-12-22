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
import android.view.ViewGroup;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;
import java.io.IOException;
import java.util.Locale;
import java.util.TimeZone;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;
import org.json.JSONObject;

/**
 * Java/overlay bridge for Auto PvP and Batch GBL. JNI calls {@link #dispatchAction(int, long)}
 * from the Unity owner thread; the action is queued on a daemon executor and delivered through
 * an optional accessibility/overlay tap sink or the root/Shizuku {@code input tap} fallback.
 *
 * <p>The engine only reads VNext BattleState / combat_host telemetry; this class sends ordinary
 * screen taps (fast attack, charged attack, shield, forfeit, reward dismiss). It never calls a
 * game RPC or spoofs an outcome.
 */
public final class GblActionBridge {
    private static final String TAG = "PGRazorGBL";
    public static final int MODE_OFF = 0, MODE_AUTO_WIN = 1, MODE_AUTO_LOSS = 2, MODE_SCHEDULED = 3;
    public static final int ACTION_NONE = 0, ACTION_TAP_FAST = 1, ACTION_CHARGE_1 = 2, ACTION_CHARGE_2 = 3,
        ACTION_SHIELD_YES = 4, ACTION_SHIELD_NO = 5, ACTION_QUIT_MATCH = 6, ACTION_CLAIM_REWARD = 7;

    private static final int COORD_FAST = 0, COORD_CHARGE_1 = 1, COORD_CHARGE_2 = 2, COORD_SHIELD_YES = 3,
        COORD_SHIELD_NO = 4, COORD_BATTLE_MENU = 5, COORD_QUIT = 6, COORD_REWARD_DISMISS = 7;
    private static final String[] COORD_KEYS = {
        "fast", "charge1", "charge2", "shieldYes", "shieldNo", "battleMenu", "quit", "rewardDismiss"
    };
    private static final String[] COORD_LABELS = {
        "Fast attack", "Charged attack 1", "Charged attack 2", "Shield: yes", "Shield: no",
        "Battle menu (forfeit)", "Quit match", "Claim reward / dismiss"
    };
    private static final double[][] DEFAULT_COORDS = {
        {0.50, 0.82}, {0.35, 0.78}, {0.65, 0.78}, {0.65, 0.70},
        {0.35, 0.70}, {0.92, 0.10}, {0.50, 0.78}, {0.50, 0.86}
    };
    private static final String[] ACTION_LABELS = {
        "Fast attack", "Charged attack 1", "Charged attack 2", "Shield: yes", "Shield: no",
        "Forfeit match", "Claim reward / dismiss"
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
    private static long activeToken;
    private static int activeMode;
    private static int selectedMode = MODE_SCHEDULED;
    private static int selectedDay = 1, selectedSet = 1;
    private static boolean shieldPolicy = true, customDay6Set5 = false;
    private static int day6Set5Wins = 0;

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
    }

    /** Called by the JNI trampoline after its token check. Never blocks the Unity thread. */
    public void dispatchAction(int actionCode, long sessionToken) {
        final long expected;
        synchronized (LOCK) { expected = activeToken; }
        if (expected == 0 || sessionToken != expected) return;
        if (actionCode <= ACTION_NONE || actionCode > ACTION_CLAIM_REWARD) return;
        enqueue(actionCode);
    }

    private static void enqueue(final int actionCode) {
        INPUT.execute(() -> performAction(actionCode));
    }

    private static void performAction(int actionCode) {
        switch (actionCode) {
            case ACTION_TAP_FAST: tapCoordinate(COORD_FAST); break;
            case ACTION_CHARGE_1: tapCoordinate(COORD_CHARGE_1); break;
            case ACTION_CHARGE_2: tapCoordinate(COORD_CHARGE_2); break;
            case ACTION_SHIELD_YES: tapCoordinate(COORD_SHIELD_YES); break;
            case ACTION_SHIELD_NO: tapCoordinate(COORD_SHIELD_NO); break;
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
        int width = app.getResources().getDisplayMetrics().widthPixels;
        int height = app.getResources().getDisplayMetrics().heightPixels;
        int px = Math.max(0, Math.min(width - 1, (int) Math.round(x * width)));
        int py = Math.max(0, Math.min(height - 1, (int) Math.round(y * height)));
        runInputTap(px, py);
    }

    /** Root/Shizuku shell fallback. Runs only on the daemon input executor, never the UI thread. */
    private static void runInputTap(int x, int y) {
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
        process = null;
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

    private static void previewAction(Activity activity, int actionCode) {
        if (!(actionCode >= ACTION_TAP_FAST && actionCode <= ACTION_CLAIM_REWARD)) return;
        if (ACTION_LABELS == null || actionCode - 1 >= ACTION_LABELS.length) return;
        enqueue(actionCode);
        String label = ACTION_LABELS[actionCode - 1];
        Toast.makeText(activity, "Test sent: " + (label == null ? "action" : label), Toast.LENGTH_SHORT).show();
    }

    private static long freshToken() {
        synchronized (LOCK) {
            if (nextToken == Long.MAX_VALUE) nextToken = 1;
            else nextToken++;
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

    private static void loadPrefs(Context context) {
        if (prefsLoaded) return;
        SharedPreferences p = prefs(context);
        if (p == null) return;
        synchronized (LOCK) {
            selectedMode = clampMode(p.getInt("mode", MODE_SCHEDULED));
            selectedDay = clamp(p.getInt("day", 1), 1, 6);
            selectedSet = clamp(p.getInt("set", 1), 1, 5);
            shieldPolicy = p.getBoolean("shieldPolicy", true);
            customDay6Set5 = p.getBoolean("customDay6Set5", false);
            day6Set5Wins = clamp(p.getInt("day6Set5Wins", 0), 0, 5);
            if (COORD_KEYS != null && coords != null && DEFAULT_COORDS != null) {
                int count = Math.min(COORD_KEYS.length, Math.min(coords.length, DEFAULT_COORDS.length));
                for (int i = 0; i < count; i++) {
                    if (COORD_KEYS[i] == null || coords[i] == null || coords[i].length < 2) continue;
                    if (DEFAULT_COORDS[i] == null || DEFAULT_COORDS[i].length < 2) continue;
                    coords[i][0] = clamp((float) p.getFloat("x_" + COORD_KEYS[i], (float) DEFAULT_COORDS[i][0]), 0.0, 1.0);
                    coords[i][1] = clamp((float) p.getFloat("y_" + COORD_KEYS[i], (float) DEFAULT_COORDS[i][1]), 0.0, 1.0);
                }
            }
        }
        prefsLoaded = true;
    }

    private static void savePrefs(Context context) {
        SharedPreferences p = prefs(context);
        if (p == null) return;
        SharedPreferences.Editor editor = p.edit();
        synchronized (LOCK) {
            editor.putInt("mode", selectedMode).putInt("day", selectedDay).putInt("set", selectedSet)
                .putBoolean("shieldPolicy", shieldPolicy).putBoolean("customDay6Set5", customDay6Set5)
                .putInt("day6Set5Wins", day6Set5Wins);
            if (COORD_KEYS != null && coords != null) {
                int count = Math.min(COORD_KEYS.length, coords.length);
                for (int i = 0; i < count; i++) {
                    if (COORD_KEYS[i] == null || coords[i] == null || coords[i].length < 2) continue;
                    editor.putFloat("x_" + COORD_KEYS[i], (float) coords[i][0])
                        .putFloat("y_" + COORD_KEYS[i], (float) coords[i][1]);
                }
            }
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
            + " CombatStateV2=n/a ICombatChallengeService=n/a");
    }

    public static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        ensureRegistered();
        loadPrefs(activity);
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui);
        body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16);
        body.setPadding(pad, pad, pad, pad);

        TextView explanation = new TextView(ui);
        explanation.setText("Auto PvP reads the live VNext battle state and sends ordinary taps: fast attack, "
            + "charged attacks, Protect Shields, forfeit on tank matches, and reward dismiss on results. "
            + "SCHEDULED follows the 6-day / 5-set GBL tanking plan and saves progress per account and day. "
            + "It never spoofs a win or calls a game RPC.");
        body.addView(explanation);

        TextView modeLabel = new TextView(ui); modeLabel.setText("Mode"); body.addView(modeLabel);
        RadioGroup modeGroup = new RadioGroup(ui);
        String[] modeLabels = {"OFF", "AUTO_WIN (play to win)", "AUTO_LOSS (forfeit/tank)", "SCHEDULED (6-day plan)"};
        if (modeLabels != null) {
            for (int i = 0; i < modeLabels.length; i++) {
                RadioButton rb = new RadioButton(ui);
                rb.setId(i + 1);
                rb.setText(modeLabels[i]);
                modeGroup.addView(rb);
            }
        }
        body.addView(modeGroup);

        CheckBox shield = new CheckBox(ui);
        shield.setText("Use Protect Shields in win matches (battle_tactics kPvp policy)");
        body.addView(shield);

        TextView dayLabel = new TextView(ui); dayLabel.setText("Day / Set"); body.addView(dayLabel);
        LinearLayout selectors = new LinearLayout(ui);
        selectors.setOrientation(LinearLayout.HORIZONTAL);
        Spinner daySpinner = new Spinner(ui);
        String[] days = {"Day 1", "Day 2", "Day 3", "Day 4", "Day 5", "Day 6"};
        daySpinner.setAdapter(new ArrayAdapter<>(ui, android.R.layout.simple_spinner_dropdown_item, days));
        Spinner setSpinner = new Spinner(ui);
        String[] sets = {"Set 1", "Set 2", "Set 3", "Set 4", "Set 5"};
        setSpinner.setAdapter(new ArrayAdapter<>(ui, android.R.layout.simple_spinner_dropdown_item, sets));
        selectors.addView(daySpinner, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        selectors.addView(setSpinner, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        body.addView(selectors);

        CheckBox customD6 = new CheckBox(ui);
        customD6.setText("Custom Day 6 Set 5 (default 0/5)");
        body.addView(customD6);
        EditText d6Wins = new EditText(ui);
        d6Wins.setSingleLine(true);
        d6Wins.setInputType(InputType.TYPE_CLASS_NUMBER);
        d6Wins.setHint("Day 6 Set 5 wins (0-5)");
        body.addView(d6Wins);

        TextView planText = new TextView(ui);
        body.addView(planText);
        TextView status = new TextView(ui);
        body.addView(status);

        Button start = new Button(ui); start.setAllCaps(false); start.setText("Start"); body.addView(start);
        Button stop = new Button(ui); stop.setAllCaps(false); stop.setText("Stop"); body.addView(stop);
        Button coordinates = new Button(ui); coordinates.setAllCaps(false);
        coordinates.setText("Calibrate / test coordinates"); body.addView(coordinates);

        synchronized (LOCK) {
            modeGroup.check(selectedMode + 1);
            shield.setChecked(shieldPolicy);
            daySpinner.setSelection(selectedDay - 1);
            setSpinner.setSelection(selectedSet - 1);
            customD6.setChecked(customDay6Set5);
            d6Wins.setText(String.valueOf(day6Set5Wins));
        }

        ScrollView scroll = new ScrollView(ui);
        scroll.addView(body);
        AlertDialog dialog = new AlertDialog.Builder(ui).setTitle("Auto PvP / Batch GBL").setView(scroll)
            .setPositiveButton("Close", null).create();
        Handler handler = new Handler(Looper.getMainLooper());

        Runnable[] update = new Runnable[1];
        Runnable refreshControls = () -> {
            synchronized (LOCK) {
                selectedMode = modeGroup.getCheckedRadioButtonId() - 1;
                if (selectedMode < 0 || selectedMode > 3) selectedMode = MODE_SCHEDULED;
                selectedDay = daySpinner.getSelectedItemPosition() + 1;
                selectedSet = setSpinner.getSelectedItemPosition() + 1;
                shieldPolicy = shield.isChecked();
                customDay6Set5 = customD6.isChecked();
                try { day6Set5Wins = clamp(Integer.parseInt(d6Wins.getText().toString().trim()), 0, 5); }
                catch (NumberFormatException ignored) { day6Set5Wins = 0; }
            }
            int[] plan = schedule(selectedDay, selectedSet, customDay6Set5, day6Set5Wins);
            planText.setText(String.format(Locale.US, "Plan Day %d Set %d: %d wins / %d losses (win cap %d, loss cap %d)",
                selectedDay, selectedSet, plan[0], plan[1], plan[2], plan[3]));
            boolean active = running();
            boolean scheduled = selectedMode == MODE_SCHEDULED;
            shield.setEnabled(!active);
            modeGroup.setEnabled(!active);
            for (int i = 0; i < modeGroup.getChildCount(); i++) modeGroup.getChildAt(i).setEnabled(!active);
            daySpinner.setEnabled(!active && scheduled);
            setSpinner.setEnabled(!active && scheduled);
            customD6.setEnabled(!active && scheduled);
            d6Wins.setEnabled(!active && scheduled && customD6.isChecked());
            start.setEnabled(!active && selectedMode != MODE_OFF);
            stop.setEnabled(active);
            coordinates.setEnabled(!active);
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

        RadioGroup.OnCheckedChangeListener modeListener = (group, id) -> {
            final int nextMode = id - 1;
            final int day, set;
            final long token;
            final boolean changed;
            synchronized (LOCK) {
                changed = !running() && nextMode >= 0 && nextMode <= 3 && nextMode != selectedMode;
                if (!running()) selectedMode = nextMode;
                day = selectedDay;
                set = selectedSet;
                token = activeToken;
            }
            if (changed) logEntry("ModeChange", nextMode, day, set, token, "ui_mode_selection");
            refreshControls.run();
        };
        modeGroup.setOnCheckedChangeListener(modeListener);
        shield.setOnCheckedChangeListener((v, checked) -> refreshControls.run());
        customD6.setOnCheckedChangeListener((v, checked) -> refreshControls.run());
        daySpinner.setOnItemSelectedListener(new android.widget.AdapterView.OnItemSelectedListener() {
            public void onItemSelected(android.widget.AdapterView<?> parent, android.view.View view, int position, long id) {
                refreshControls.run();
            }
            public void onNothingSelected(android.widget.AdapterView<?> parent) { }
        });
        setSpinner.setOnItemSelectedListener(new android.widget.AdapterView.OnItemSelectedListener() {
            public void onItemSelected(android.widget.AdapterView<?> parent, android.view.View view, int position, long id) {
                refreshControls.run();
            }
            public void onNothingSelected(android.widget.AdapterView<?> parent) { }
        });
        TextWatcher watcher = new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int start, int count, int after) { }
            public void onTextChanged(CharSequence s, int start, int before, int count) { refreshControls.run(); }
            public void afterTextChanged(Editable s) { }
        };
        d6Wins.addTextChangedListener(watcher);

        start.setOnClickListener(v -> {
            synchronized (LOCK) {
                selectedMode = modeGroup.getCheckedRadioButtonId() - 1;
                selectedDay = daySpinner.getSelectedItemPosition() + 1;
                selectedSet = setSpinner.getSelectedItemPosition() + 1;
                shieldPolicy = shield.isChecked();
                customDay6Set5 = customD6.isChecked();
                try { day6Set5Wins = clamp(Integer.parseInt(d6Wins.getText().toString().trim()), 0, 5); }
                catch (NumberFormatException ignored) { day6Set5Wins = 0; }
            }
            if (selectedMode == MODE_OFF) {
                logEntry("Start", selectedMode, selectedDay, selectedSet, 0L, "early_return:mode_off");
                return;
            }
            Application app = Control.application();
            if (app == null) {
                logEntry("Start", selectedMode, selectedDay, selectedSet, 0L, "early_return:game_context_unavailable");
                Toast.makeText(activity, "Game context unavailable.", Toast.LENGTH_SHORT).show();
                return;
            }
            ensureRegistered();
            String account = AccountProfiles.currentId();
            if (account == null || account.isEmpty()) account = "local";
            String dayKey = String.valueOf(BatchShowcasePolicy.dayKey(System.currentTimeMillis(), TimeZone.getDefault()));
            String options = "shield=" + (shieldPolicy ? 1 : 0)
                + ";day6_set5_wins=" + (customDay6Set5 ? day6Set5Wins : 0)
                + ";day6_set5_losses=" + (customDay6Set5 ? 5 - day6Set5Wins : 5);
            final long token = freshToken();
            logEntry("Start", selectedMode, selectedDay, selectedSet, token, "entry");
            boolean ok = false;
            try {
                ok = nativeStartGblBatch(app.getFilesDir().getAbsolutePath(), account, dayKey,
                    selectedDay, selectedSet, selectedMode, token, options);
            } catch (Throwable failure) {
                Log.w(TAG, "Start failed: " + failure);
                logEntry("Start", selectedMode, selectedDay, selectedSet, token,
                    "native_start_exception:" + failure.getClass().getSimpleName());
            }
            if (ok) {
                synchronized (LOCK) { activeToken = token; activeMode = selectedMode; }
                logEntry("Start", selectedMode, selectedDay, selectedSet, token, "started");
                savePrefs(activity);
            } else {
                logEntry("Start", selectedMode, selectedDay, selectedSet, token, "native_start_rejected");
                Toast.makeText(activity, "Could not start Batch GBL.", Toast.LENGTH_SHORT).show();
            }
            refreshControls.run();
        });

        stop.setOnClickListener(v -> {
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
            refreshControls.run();
        });

        coordinates.setOnClickListener(v -> showCoordinatesDialog(activity, refreshControls));

        DialogLifecycle.bind(activity, dialog, () -> handler.removeCallbacks(refresh));
        dialog.setOnShowListener(d -> {
            Theme.style(body);
            Theme.chrome(dialog);
            Theme.card(dialog);
            handler.post(refresh);
        });
        dialog.show();
    }

    private static void refreshNativeStatus() {
        ensureRegistered();
        try {
            String text = nativeGetGblStatusJson();
            if (text == null) return;
            JSONObject object = new JSONObject(text);
            boolean active = object.optBoolean("active", false);
            long staleToken = 0;
            int staleMode = 0, day = 0, set = 0;
            synchronized (LOCK) {
                if (!active && activeToken != 0) {
                    staleToken = activeToken;
                    staleMode = activeMode;
                    day = selectedDay;
                    set = selectedSet;
                    activeToken = 0;
                    activeMode = 0;
                }
            }
            if (staleToken != 0) logEntry("Stop", staleMode, day, set, staleToken, "native_status_inactive");
        } catch (Throwable ignored) { }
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
                String message = o.optString("message", "");
                return String.format(Locale.US,
                    "%s: %s\nActive set %d/5  |  W/L: %d/%d (caps %d/%d)  |  Completed sets: %d\nSession token: %d",
                    phase, message, Math.min(5, matchIndex + 1), wins, losses, winCap, lossCap, completed, activeToken);
            } catch (Throwable ignored) { }
        }
        synchronized (LOCK) {
            return String.format(Locale.US, "%s  |  %s selected  |  Day %d Set %d",
                running() ? "Running" : "Idle", modeName(selectedMode), selectedDay, selectedSet);
        }
    }

    private static void showCoordinatesDialog(Activity activity, Runnable onChange) {
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui);
        body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16);
        body.setPadding(pad, pad, pad, pad);
        TextView help = new TextView(ui);
        help.setText("Normalized screen coordinates (0.0 to 1.0). Taps use su input tap, or the direct "
            + "input fallback; an accessibility/overlay TapSink is used when installed. Test sends the "
            + "selected action without starting a set.");
        body.addView(help);

        if (COORD_KEYS == null || coords == null) return;
        EditText[] xs = new EditText[COORD_KEYS.length];
        EditText[] ys = new EditText[COORD_KEYS.length];
        if (xs == null || ys == null) return;
        for (int i = 0; i < COORD_KEYS.length; i++) {
            if (xs.length <= i || ys.length <= i) break;
            double cx = coords[i] != null && coords[i].length >= 2 ? coords[i][0] : 0.5;
            double cy = coords[i] != null && coords[i].length >= 2 ? coords[i][1] : 0.5;
            TextView label = new TextView(ui);
            String labelText = COORD_LABELS != null && i < COORD_LABELS.length ? COORD_LABELS[i] : COORD_KEYS[i];
            label.setText(labelText + "  (x, y)");
            body.addView(label);
            LinearLayout row = new LinearLayout(ui);
            row.setOrientation(LinearLayout.HORIZONTAL);
            xs[i] = coordinateField(ui, "", cx);
            ys[i] = coordinateField(ui, "", cy);
            row.addView(xs[i], new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            row.addView(ys[i], new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            body.addView(row);
        }
        TextView testLabel = new TextView(ui); testLabel.setText("Test action"); body.addView(testLabel);
        Spinner actionSpinner = new Spinner(ui);
        actionSpinner.setAdapter(new ArrayAdapter<>(ui, android.R.layout.simple_spinner_dropdown_item,
            ACTION_LABELS == null ? new String[0] : ACTION_LABELS));
        body.addView(actionSpinner);
        Button test = new Button(ui);
        test.setAllCaps(false);
        test.setText("Save coordinates");
        body.addView(test);

        ScrollView scroll = new ScrollView(ui);
        scroll.addView(body);
        AlertDialog dialog = new AlertDialog.Builder(ui).setTitle("GBL tap coordinates").setView(scroll)
            .setNegativeButton("Close", null).create();
        test.setOnClickListener(v -> {
            synchronized (LOCK) {
                if (xs != null && ys != null && coords != null) {
                    int count = Math.min(xs.length, Math.min(ys.length, coords.length));
                    for (int i = 0; i < count; i++) {
                        if (xs[i] == null || ys[i] == null || coords[i] == null || coords[i].length < 2) continue;
                        coords[i][0] = parseCoordinate(xs[i], coords[i][0]);
                        coords[i][1] = parseCoordinate(ys[i], coords[i][1]);
                    }
                }
            }
            savePrefs(activity);
            if (onChange != null) onChange.run();
            Toast.makeText(activity, "Coordinates saved.", Toast.LENGTH_SHORT).show();
        });
        Button sendTest = new Button(ui);
        sendTest.setAllCaps(false);
        sendTest.setText("Test selected action");
        body.addView(sendTest);
        sendTest.setOnClickListener(v -> {
            synchronized (LOCK) {
                if (xs != null && ys != null && coords != null) {
                    int count = Math.min(xs.length, Math.min(ys.length, coords.length));
                    for (int i = 0; i < count; i++) {
                        if (xs[i] == null || ys[i] == null || coords[i] == null || coords[i].length < 2) continue;
                        coords[i][0] = parseCoordinate(xs[i], coords[i][0]);
                        coords[i][1] = parseCoordinate(ys[i], coords[i][1]);
                    }
                }
            }
            savePrefs(activity);
            if (onChange != null) onChange.run();
            int index = actionSpinner.getSelectedItemPosition();
            previewAction(activity, index + 1);
        });
        DialogLifecycle.bind(activity, dialog, null);
        dialog.setOnShowListener(d -> {
            Theme.style(body);
            Theme.chrome(dialog);
            Theme.card(dialog);
        });
        dialog.show();
    }

    private static EditText coordinateField(Context ui, String hint, double value) {
        EditText field = new EditText(ui);
        field.setSingleLine(true);
        field.setInputType(InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_FLAG_DECIMAL);
        field.setHint(hint);
        field.setText(String.format(Locale.US, "%.3f", value));
        return field;
    }

    private static double parseCoordinate(EditText field, double fallback) {
        try {
            double value = Double.parseDouble(field.getText().toString().trim());
            if (!Double.isFinite(value) || value < 0 || value > 1) throw new NumberFormatException();
            return value;
        } catch (NumberFormatException invalid) {
            field.setError("Enter a number from 0.0 to 1.0");
            return fallback;
        }
    }
}
