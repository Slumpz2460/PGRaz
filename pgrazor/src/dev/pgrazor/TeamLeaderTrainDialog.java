package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

/**
 * Team Leader Training entry dialog, opened from the Battles group of the existing
 * Automation tab. Uses programmatic views only (no res/values changes): START/END gravity,
 * clipped rows and ellipsized labels. Loads assets/team-leader.png through the AssetManager
 * for the Automation row icon.
 */
public final class TeamLeaderTrainDialog {
    private static final String TAG = "PGRazorGBL";

    private TeamLeaderTrainDialog() {}

    public static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        final Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui);
        body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16);
        body.setPadding(pad, pad, pad, pad);
        body.setClipChildren(true);
        body.setClipToPadding(true);

        TextView description = label(ui, "GBL-style auto-battle medal mode: battles the selected Team Leader "
                + "to completion with fast attacks, Smart charged moves and shields, then rematches after the result. "
                + "Only legitimate battle wins count toward the chosen medal target. Off by default; cannot run during a GBL/PvP match.");
        description.setMaxLines(4);
        description.setSingleLine(false);
        description.setEllipsize(TextUtils.TruncateAt.END);
        body.addView(description);

        final boolean[] updating = {true};
        LinearLayout enableRow = new LinearLayout(ui);
        enableRow.setOrientation(LinearLayout.HORIZONTAL);
        enableRow.setGravity(Gravity.CENTER_VERTICAL);
        enableRow.setMinimumHeight(Theme.dp(ui, 48));
        TextView enableLabel = label(ui, I18n.t("team_leader_enable"));
        enableLabel.setSingleLine(false);
        enableLabel.setMaxLines(2);
        enableLabel.setEllipsize(null);
        enableRow.addView(enableLabel, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        final Switch enable = new Switch(ui);
        enable.setContentDescription(I18n.t("team_leader_enable"));
        enable.setChecked(TeamLeaderTrain.enabled());
        enable.setOnCheckedChangeListener((button, on) -> {
            if (updating[0]) return;
            if (!TeamLeaderTrain.setEnabled(on)) {
                Toast.makeText(activity, TeamLeaderTrain.message(), Toast.LENGTH_SHORT).show();
                updating[0] = true;
                button.setChecked(TeamLeaderTrain.enabled());
                updating[0] = false;
            } else if (on) {
                Toast.makeText(activity, "Team Leader training enabled", Toast.LENGTH_SHORT).show();
            }
        });
        enableRow.addView(enable, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        body.addView(enableRow);

        final EditText targetInput = numberInput(ui);
        targetInput.setText(String.valueOf(TeamLeaderTrain.target()));
        body.addView(fieldRow(ui, label(ui, I18n.t("team_leader_target")), targetInput));

        // Medal chips: two rows of two so Bronze/Silver/Gold/Platinum never clip to "Bron...".
        LinearLayout presets = new LinearLayout(ui);
        presets.setOrientation(LinearLayout.VERTICAL);
        presets.setClipChildren(true);
        presets.setClipToPadding(true);
        LinearLayout presetRow = null;
        for (int i = 0; i < TeamLeaderTrainPolicy.PRESETS.length; i++) {
            final int preset = TeamLeaderTrainPolicy.PRESETS[i];
            final String presetLabel = TeamLeaderTrainPolicy.PRESET_LABELS[i];
            if (i % 2 == 0) {
                presetRow = new LinearLayout(ui);
                presetRow.setOrientation(LinearLayout.HORIZONTAL);
                presetRow.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
                presetRow.setClipChildren(true);
                presetRow.setClipToPadding(true);
                presets.addView(presetRow, new LinearLayout.LayoutParams(
                        LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
            }
            Button button = new Button(ui);
            button.setText(presetLabel);
            button.setContentDescription(presetLabel + " " + preset);
            button.setAllCaps(false);
            button.setSingleLine(true);
            button.setEllipsize(null);
            button.setGravity(Gravity.CENTER);
            button.setTextSize(11);
            button.setIncludeFontPadding(false);
            button.setMinWidth(0);
            button.setMinimumWidth(0);
            button.setMinHeight(Theme.dp(ui, 32));
            button.setMinimumHeight(Theme.dp(ui, 32));
            button.setPadding(Theme.dp(ui, 2), 0, Theme.dp(ui, 2), 0);
            button.setOnClickListener(v -> {
                targetInput.setText(String.valueOf(preset));
                TeamLeaderTrain.setTarget(preset);
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
            lp.setMargins(Theme.dp(ui, 2), Theme.dp(ui, 1), Theme.dp(ui, 2), Theme.dp(ui, 1));
            presetRow.addView(button, lp);
        }
        body.addView(presets);

        TextView leaderLabel = label(ui, I18n.t("team_leader_leader"));
        body.addView(leaderLabel);
        final RadioGroup leaders = new RadioGroup(ui);
        leaders.setOrientation(RadioGroup.HORIZONTAL);
        leaders.setGravity(Gravity.START);
        leaders.setClipChildren(true);
        final RadioButton[] leaderButtons = new RadioButton[TeamLeaderTrainPolicy.LEADER_IDS.length];
        int selected = 0;
        final int currentLeader = TeamLeaderTrain.leaderId();
        for (int i = 0; i < TeamLeaderTrainPolicy.LEADER_IDS.length; i++) {
            final int id = TeamLeaderTrainPolicy.LEADER_IDS[i];
            RadioButton choice = new RadioButton(ui);
            choice.setId(i + 1);
            // Exact leader names ("Blanche", "Candela", "Spark") with tight radio padding
            // so no label clips to "Blanch..."; the id stays in the content description.
            choice.setText(TeamLeaderTrainPolicy.LEADER_NAMES[i]);
            choice.setContentDescription(TeamLeaderTrainPolicy.LEADER_NAMES[i] + " (" + id + ")");
            choice.setSingleLine(true);
            choice.setEllipsize(null);
            choice.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
            choice.setTextSize(11);
            choice.setIncludeFontPadding(false);
            choice.setMinWidth(0);
            choice.setMinimumWidth(0);
            choice.setPadding(0, 0, Theme.dp(ui, 2), 0);
            RadioGroup.LayoutParams choiceLp = new RadioGroup.LayoutParams(0,
                    LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
            choiceLp.setMargins(0, 0, Theme.dp(ui, 2), 0);
            leaders.addView(choice, choiceLp);
            leaderButtons[i] = choice;
            if (id == currentLeader) selected = i;
        }
        leaders.check(leaderButtons[selected].getId());
        leaders.setOnCheckedChangeListener((group, checkedId) -> {
            if (checkedId >= 1 && checkedId <= TeamLeaderTrainPolicy.LEADER_IDS.length) {
                TeamLeaderTrain.setLeader(TeamLeaderTrainPolicy.LEADER_IDS[checkedId - 1]);
            }
        });
        body.addView(leaders);

        final EditText overrideInput = textInput(ui);
        overrideInput.setHint("9, 10, 11 or custom ID");
        overrideInput.setText(TeamLeaderTrain.npcOverride());
        TextView overrideLabel = label(ui, "Optional NpcTemplateId");
        overrideLabel.setSingleLine(false);
        overrideLabel.setMaxLines(2);
        overrideLabel.setEllipsize(null);
        overrideLabel.setTextSize(11);
        body.addView(fieldRow(ui, overrideLabel, overrideInput));

        final EditText cooldownInput = numberInput(ui);
        cooldownInput.setText(String.valueOf(TeamLeaderTrain.cooldownMs()));
        body.addView(fieldRow(ui, label(ui, "Cooldown (ms)"), cooldownInput));

        final EditText jitterInput = numberInput(ui);
        jitterInput.setText(String.valueOf(TeamLeaderTrain.jitterMs()));
        body.addView(fieldRow(ui, label(ui, "Jitter (ms)"), jitterInput));

        final EditText thresholdInput = numberInput(ui);
        thresholdInput.setText(String.valueOf(TeamLeaderTrain.pauseThreshold()));
        body.addView(fieldRow(ui, label(ui, "Pause after N errors"), thresholdInput));

        Runnable applyFields = () -> {
            if (updating[0]) return;
            applyNumber(targetInput, 0);
            applyNumber(cooldownInput, 1);
            applyNumber(jitterInput, 2);
            applyNumber(thresholdInput, 3);
            TeamLeaderTrain.setNpcOverride(overrideInput.getText().toString());
        };
        TextWatcher watcher = new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            public void onTextChanged(CharSequence s, int start, int before, int count) {}
            public void afterTextChanged(Editable s) { applyFields.run(); }
        };
        targetInput.addTextChangedListener(watcher);
        overrideInput.addTextChangedListener(watcher);
        cooldownInput.addTextChangedListener(watcher);
        jitterInput.addTextChangedListener(watcher);
        thresholdInput.addTextChangedListener(watcher);

        LinearLayout actions = new LinearLayout(ui);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        actions.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        actions.setClipChildren(true);
        final Button start = actionButton(ui, I18n.t("start"));
        final Button stop = actionButton(ui, I18n.t("stop"));
        final Button reset = actionButton(ui, I18n.t("reset"));
        actions.addView(start);
        actions.addView(stop);
        actions.addView(reset);
        body.addView(actions);

        final ProgressBar progress = new ProgressBar(ui, null, android.R.attr.progressBarStyleHorizontal);
        progress.setMax(TeamLeaderTrainPolicy.MAX_TARGET);
        progress.setProgress(0);
        progress.setMinimumHeight(Theme.dp(ui, 10));
        body.addView(progress, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Theme.dp(ui, 10)));

        final TextView progressText = label(ui, "Medal wins: 0 / " + TeamLeaderTrain.target() + " (0%)");
        progressText.setGravity(Gravity.START);
        body.addView(progressText);

        final TextView status = label(ui, TeamLeaderTrain.statusLine());
        status.setMaxLines(2);
        status.setEllipsize(TextUtils.TruncateAt.END);
        status.setGravity(Gravity.START);
        body.addView(status);

        final TextView reasonView = label(ui, "");
        reasonView.setMaxLines(2);
        reasonView.setEllipsize(TextUtils.TruncateAt.END);
        reasonView.setGravity(Gravity.START);
        body.addView(reasonView);

        final String[] lastReason = {""};

        ScrollView scroll = new ScrollView(ui);
        scroll.setFillViewport(true);
        scroll.setClipChildren(true);
        scroll.addView(body);
        AlertDialog dialog = Theme.builder(ui).setTitle(I18n.t("team_leader_training_title")).setView(scroll)
                .setPositiveButton(I18n.t("close"), null).create();
        Handler handler = new Handler(Looper.getMainLooper());
        Runnable refresh = new Runnable() {
            public void run() {
                if (!dialog.isShowing()) return;
                boolean running = TeamLeaderTrain.running();
                boolean paused = TeamLeaderTrain.paused();
                boolean unsupported = TeamLeaderTrain.unsupported();
                updating[0] = true;
                enable.setChecked(TeamLeaderTrain.enabled());
                updating[0] = false;
                // Paused sessions stay editable so Start can resume after the missing state is fixed.
                boolean editable = !running;
                targetInput.setEnabled(editable);
                overrideInput.setEnabled(editable);
                cooldownInput.setEnabled(editable);
                jitterInput.setEnabled(editable);
                thresholdInput.setEnabled(editable);
                leaders.setEnabled(editable);
                for (RadioButton choice : leaderButtons) choice.setEnabled(editable);
                if (presets.getChildCount() > 0) for (int i = 0; i < presets.getChildCount(); i++) presets.getChildAt(i).setEnabled(editable);
                start.setEnabled(TeamLeaderTrain.enabled() && editable);
                stop.setEnabled(running || paused || unsupported);
                reset.setEnabled(TeamLeaderTrain.enabled() || running || paused || unsupported || TeamLeaderTrain.completed() > 0);
                final int achieved = TeamLeaderTrain.completed();
                final int goal = TeamLeaderTrain.target();
                progress.setMax(Math.max(1, goal));
                progress.setProgress(Math.min(goal, achieved));
                progressText.setText("Medal wins: " + achieved + " / " + goal + " (" + TeamLeaderTrain.progressPercent()
                        + "%) • " + TeamLeaderTrainPolicy.medalTier(goal));
                status.setText(TeamLeaderTrain.statusLine());
                final String reason = TeamLeaderTrain.lastErrorReason();
                reasonView.setText(reason.isEmpty() ? "" : guardHint(reason));
                if (!reason.equals(lastReason[0])) {
                    lastReason[0] = reason;
                    if (!reason.isEmpty()) {
                        Log.i(TAG, "TeamLeaderTrainDialog guard_reason=" + reason
                                + " local_error=" + TeamLeaderTrain.message()
                                + " caller=" + TeamLeaderTrain.guardCaller()
                                + " key=" + TeamLeaderTrain.guardKey()
                                + " build=" + TeamLeaderTrain.buildLabel()
                                + " unsupported=" + unsupported);
                    }
                }
                handler.postDelayed(this, 250L);
            }
        };
        start.setOnClickListener(v -> {
            applyFields.run();
            if (TeamLeaderTrain.start()) {
                Toast.makeText(activity, "Team Leader auto-battle started", Toast.LENGTH_SHORT).show();
            } else {
                Toast.makeText(activity, TeamLeaderTrain.message(), Toast.LENGTH_SHORT).show();
            }
            refresh.run();
        });
        stop.setOnClickListener(v -> {
            TeamLeaderTrain.stop();
            Toast.makeText(activity, "Team Leader auto-battle stopped", Toast.LENGTH_SHORT).show();
            refresh.run();
        });
        reset.setOnClickListener(v -> {
            properResetFields(targetInput, overrideInput, cooldownInput, jitterInput, thresholdInput,
                    leaderButtons, leaders);
            TeamLeaderTrain.reset();
            refresh.run();
        });
        DialogLifecycle.bind(activity, dialog, () -> handler.removeCallbacks(refresh));
        dialog.setOnShowListener(d -> {
            Theme.style(body);
            Theme.chrome(dialog);
            handler.post(refresh);
        });
        dialog.show();
    }

    private static String guardHint(String reason) {
        if (TeamLeaderTrainPolicy.REASON_NO_SERVICE_INSTANCE.equals(reason)) {
            return "Missing: no_service_instance. Open a Team Leader battle once so the hook captures the RPC service.";
        }
        if (TeamLeaderTrainPolicy.REASON_EMPTY_OPPONENT_ID.equals(reason)) {
            return "Missing: empty_opponent_id. The fallback needs an observed opponentId string.";
        }
        if (TeamLeaderTrainPolicy.REASON_EMPTY_ROSTER.equals(reason)) {
            return "Missing: empty_roster. No Team Leader start request with a roster was observed yet.";
        }
        if (TeamLeaderTrainPolicy.REASON_NULL_METHOD_INFO.equals(reason)) {
            return "Capture pending: null_method_info. Open a Team Leader battle once so the "
                    + "0.441.2 VNext or legacy RPC MethodInfo is captured, then press Start again.";
        }
        if (TeamLeaderTrainPolicy.REASON_PROMISE_NULL.equals(reason)) {
            return "Missing: promise_null. The RPC call returned a null promise.";
        }
        if (reason.startsWith("ui_")) {
            return "Missing UI state: " + reason
                    + ". Open the Battle hub once, keep the game foregrounded, then Start again.";
        }
        return "Missing state: " + reason;
    }

    private static void properResetFields(EditText target, EditText override, EditText cooldown,
                                           EditText jitter, EditText threshold, RadioButton[] leaders,
                                           RadioGroup group) {
        target.setText(String.valueOf(TeamLeaderTrainPolicy.DEFAULT_TARGET));
        override.setText("");
        cooldown.setText(String.valueOf(TeamLeaderTrainPolicy.DEFAULT_COOLDOWN_MS));
        jitter.setText(String.valueOf(TeamLeaderTrainPolicy.DEFAULT_JITTER_MS));
        threshold.setText(String.valueOf(TeamLeaderTrainPolicy.DEFAULT_PAUSE_THRESHOLD));
        if (leaders.length > 0) group.check(leaders[0].getId());
    }

    private static void applyNumber(EditText field, int kind) {
        String raw = field.getText().toString().trim();
        if (raw.isEmpty()) {
            field.setError(kind == 0 ? "Enter a target" : "Enter a number");
            return;
        }
        try {
            int value = Integer.parseInt(raw);
            if (kind == 0) TeamLeaderTrain.setTarget(value);
            else if (kind == 1) TeamLeaderTrain.setCooldownMs(value);
            else if (kind == 2) TeamLeaderTrain.setJitterMs(value);
            else TeamLeaderTrain.setPauseThreshold(value);
            field.setError(null);
        } catch (NumberFormatException bad) {
            field.setError("Enter a number");
        }
    }

    private static TextView label(Context ui, String text) {
        TextView view = new TextView(ui);
        view.setText(text);
        view.setSingleLine(true);
        view.setEllipsize(TextUtils.TruncateAt.END);
        view.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
        return view;
    }

    private static EditText numberInput(Context ui) {
        EditText input = textInput(ui);
        input.setInputType(InputType.TYPE_CLASS_NUMBER);
        return input;
    }

    private static EditText textInput(Context ui) {
        EditText input = new EditText(ui);
        input.setSingleLine(true);
        input.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        input.setEllipsize(TextUtils.TruncateAt.END);
        return input;
    }

    private static LinearLayout fieldRow(Context ui, TextView label, View field) {
        LinearLayout row = new LinearLayout(ui);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setClipChildren(true);
        row.setClipToPadding(true);
        row.addView(label, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        row.addView(field, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        return row;
    }

    private static Button actionButton(Context ui, String text) {
        Button button = new Button(ui);
        button.setText(text);
        button.setAllCaps(false);
        button.setSingleLine(true);
        button.setEllipsize(TextUtils.TruncateAt.END);
        button.setGravity(Gravity.CENTER);
        return button;
    }
}
