package dev.pgrazor;

import android.app.Activity;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Compact floating GBL control box: session wins/losses plus live toggles for auto-battle,
 * shield policy, tanking, pause/resume and hide. The hide button and the Automation -> GBL
 * settings switch share the same persisted preference through {@link GblActionBridge}.
 */
final class GblOverlay extends LinearLayout {
    private final Activity activity;
    private final TextView title, close, score, leagues, autoValue, shieldValue, tankValue, pauseValue;
    private final LinearLayout autoRow, shieldRow, tankRow, pauseRow;
    private final List<TextView> bodyLabels = new ArrayList<>();

    GblOverlay(Activity activity) {
        super(activity);
        this.activity = activity;
        setOrientation(VERTICAL);
        int pad = SettingsUi.dp(activity, 9);
        setPadding(pad, pad - SettingsUi.dp(activity, 2), pad - SettingsUi.dp(activity, 2), pad);
        setElevation(SettingsUi.dp(activity, 8));

        LinearLayout header = new LinearLayout(activity);
        header.setGravity(Gravity.CENTER_VERTICAL);
        title = SettingsUi.text(activity, "GBL W/L", (int) Theme.TYPE_MICRO, Theme.accent());
        title.setTypeface(Theme.medium());
        title.setLetterSpacing(0.06f);
        header.addView(title, new LayoutParams(0, -2, 1f));
        close = SettingsUi.text(activity, "×", (int) Theme.TYPE_SECTION, Theme.muted());
        close.setGravity(Gravity.CENTER);
        close.setContentDescription("Hide GBL overlay");
        close.setBackground(SettingsUi.pressable(activity));
        close.setClickable(true);
        close.setFocusable(true);
        close.setOnClickListener(v -> {
            GblActionBridge.setOverlayEnabled(false);
            setVisibility(View.GONE);
        });
        header.addView(close, new LayoutParams(SettingsUi.dp(activity, 32), SettingsUi.dp(activity, 32)));
        addView(header);

        score = SettingsUi.text(activity, "W 0  ·  L 0", (int) Theme.TYPE_BODY, Theme.ink());
        score.setTypeface(Theme.mono());
        score.setPadding(0, SettingsUi.dp(activity, 2), 0, SettingsUi.dp(activity, 4));
        addView(score);

        leagues = SettingsUi.text(activity, "", (int) Theme.TYPE_MICRO, Theme.muted());
        leagues.setMaxLines(2);
        leagues.setPadding(0, 0, 0, SettingsUi.dp(activity, 4));
        addView(leagues);

        autoRow = toggleRow("Auto-battle", () -> {
            GblActionBridge.setAutoBattle(!GblActionBridge.running());
            refreshState();
        });
        autoValue = (TextView) autoRow.getChildAt(1);
        shieldRow = toggleRow("Shield policy", () -> {
            GblActionBridge.setShieldPolicy(!GblActionBridge.shieldPolicy());
            refreshState();
        });
        shieldValue = (TextView) shieldRow.getChildAt(1);
        tankRow = toggleRow("Tanking", () -> {
            GblActionBridge.setTanking(!GblActionBridge.tanking());
            refreshState();
        });
        tankValue = (TextView) tankRow.getChildAt(1);
        pauseRow = toggleRow("Pause", () -> {
            GblActionBridge.setPaused(!GblActionBridge.paused());
            refreshState();
        });
        pauseValue = (TextView) pauseRow.getChildAt(1);

        applyTheme();
    }

    private LinearLayout toggleRow(String label, Runnable action) {
        LinearLayout row = new LinearLayout(activity);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(SettingsUi.dp(activity, 36));
        TextView name = SettingsUi.text(activity, label, (int) Theme.TYPE_META, Theme.ink());
        name.setMaxLines(1);
        bodyLabels.add(name);
        row.addView(name, new LayoutParams(0, -2, 1f));
        TextView value = SettingsUi.text(activity, "OFF", (int) Theme.TYPE_MICRO, Theme.muted());
        value.setTypeface(Theme.medium());
        value.setGravity(Gravity.CENTER);
        value.setPadding(SettingsUi.dp(activity, 6), SettingsUi.dp(activity, 3),
            SettingsUi.dp(activity, 6), SettingsUi.dp(activity, 3));
        row.addView(value, new LayoutParams(-2, -2));
        row.setBackground(SettingsUi.ripple(SettingsUi.rounded(activity, Theme.raised(), 8)));
        row.setClickable(true);
        row.setFocusable(true);
        row.setOnClickListener(v -> action.run());
        addView(row);
        return row;
    }

    private void refreshState() {
        int[] winsLosses = GblActionBridge.winsLosses();
        String scoreText = String.format(Locale.US, "W %d  ·  L %d", winsLosses[0], winsLosses[1]);
        if (!scoreText.contentEquals(score.getText())) score.setText(scoreText);
        String leagueText = GblActionBridge.leagueSummary();
        String tabText = GblActionBridge.leagueTabLabel();
        if (!tabText.isEmpty()) {
            leagueText = "Tab: " + tabText + (leagueText.isEmpty() ? "" : " · " + leagueText);
        }
        if (!leagueText.contentEquals(leagues.getText())) leagues.setText(leagueText);

        boolean running = GblActionBridge.running();
        boolean paused = GblActionBridge.paused();
        boolean shield = GblActionBridge.shieldPolicy();
        boolean tank = GblActionBridge.tanking();
        setPill(autoValue, running && !paused ? "ON" : "OFF", running && !paused);
        setPill(shieldValue, shield ? "ON" : "OFF", shield);
        setPill(tankValue, tank ? "ON" : "OFF", tank);
        setPill(pauseValue, paused ? "PAUSED" : "RUNNING", paused);
        title.setContentDescription("GBL overlay. Session wins " + winsLosses[0]
            + ", losses " + winsLosses[1] + ".");
    }

    private void setPill(TextView value, String text, boolean active) {
        if (!text.contentEquals(value.getText())) value.setText(text);
        value.setTextColor(active ? Theme.accent() : Theme.muted());
        value.setBackground(SettingsUi.shape(activity, active ? Theme.accentSoft() : Theme.surface(),
            8, active ? Theme.accent() : Theme.border()));
    }

    /** Shows the box only when enabled and a GBL session/battle context is active. */
    void refresh(boolean gate) {
        boolean show = gate && GblActionBridge.overlayEnabled() && GblActionBridge.running();
        int wanted = show ? View.VISIBLE : View.GONE;
        if (getVisibility() != wanted) setVisibility(wanted);
        if (show) refreshState();
    }

    void applyTheme() {
        setBackground(SettingsUi.shape(activity, Theme.surface(), 12, Theme.border()));
        title.setTextColor(Theme.accent());
        close.setTextColor(Theme.muted());
        close.setBackground(SettingsUi.pressable(activity));
        score.setTextColor(Theme.ink());
        leagues.setTextColor(Theme.muted());
        for (TextView label : bodyLabels) label.setTextColor(Theme.ink());
        for (LinearLayout row : new LinearLayout[]{autoRow, shieldRow, tankRow, pauseRow}) {
            row.setBackground(SettingsUi.ripple(SettingsUi.rounded(activity, Theme.raised(), 8)));
        }
        refreshState();
    }
}
