package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.view.Gravity;
import android.widget.TextView;
import android.widget.Toast;
import java.util.ArrayList;
import java.util.List;
import java.util.Properties;

/** The "Multi-account" switch and the "Accounts" and "On cooldown" rows (grayed while the switch is off) for {@link MultiAccount} runs. */
final class MultiAccountUi {
    private final Activity activity;
    private final MultiAccount.Kind kind;
    private final Button accounts, cooldown, team;
    private final Switch toggle;
    private final LinearLayout choices;
    private boolean locked;

    private MultiAccountUi(Activity activity, LinearLayout body, MultiAccount.Kind kind) {
        this.activity = activity; this.kind = kind;
        Context c = body.getContext();
        int pad = Theme.dp(c, 12);
        // One panel: title and switch, a hint, then the choices (faded while the switch is off).
        LinearLayout panel = new LinearLayout(c); panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackground(Theme.shape(c, Theme.raised(), Theme.border(), Theme.RADIUS_CARD));
        panel.setPadding(pad, Theme.dp(c, 8), pad, Theme.dp(c, 8));
        LinearLayout.LayoutParams panelLp = new LinearLayout.LayoutParams(-1, -2);
        panelLp.topMargin = panelLp.bottomMargin = Theme.dp(c, 6);
        body.addView(panel, panelLp);

        LinearLayout head = new LinearLayout(c); head.setOrientation(LinearLayout.HORIZONTAL); head.setGravity(Gravity.CENTER_VERTICAL);
        String titleText = I18n.t("multiacc_title");
        TextView title = new TextView(c); title.setText(NewFeatures.label(titleText)); title.setTextSize(16); title.setTypeface(Theme.medium());
        head.addView(title, new LinearLayout.LayoutParams(0, -2, 1));
        toggle = new Switch(c); toggle.setContentDescription(titleText); toggle.setChecked(MultiAccount.switchedOn(kind));
        head.addView(toggle);
        panel.addView(head);
        TextView hint = new TextView(c);
        hint.setText(I18n.t("multiacc_hint")
            + (TrainerTeam.required(kind) ? I18n.t("multiacc_team_hint_suffix") : ""));
        hint.setTextSize(13);
        hint.setPadding(0, Theme.dp(c, 2), 0, Theme.dp(c, 6));
        panel.addView(hint);

        choices = new LinearLayout(c); choices.setOrientation(LinearLayout.HORIZONTAL);
        accounts = new Button(c); accounts.setAllCaps(false);
        cooldown = new Button(c); cooldown.setAllCaps(false);
        choices.addView(accounts, new LinearLayout.LayoutParams(0, -2, 1));
        if (kind != MultiAccount.Kind.DAILIES) choices.addView(cooldown, new LinearLayout.LayoutParams(0, -2, 1));
        panel.addView(choices);
        team = TrainerTeam.required(kind) ? new Button(c) : null;
        if (team != null) {
            team.setAllCaps(false);
            team.setOnClickListener(v -> TrainerTeamUi.settings(activity, kind, () -> refresh(locked)));
            panel.addView(team);
        }

        toggle.setOnCheckedChangeListener((v, on) -> { MultiAccount.setSwitchedOn(kind, on); refresh(locked); });
        accounts.setOnClickListener(v -> pick());
        cooldown.setOnClickListener(v -> {
            MultiAccount.setCooldownMode(kind, MultiAccount.cooldownMode(kind) == MultiAccount.COOLDOWN_WAIT ? MultiAccount.COOLDOWN_SKIP : MultiAccount.COOLDOWN_WAIT);
            refresh(locked);
        });
    }

    static MultiAccountUi add(Activity activity, LinearLayout body, MultiAccount.Kind kind) { return new MultiAccountUi(activity, body, kind); }

    /** Shows the choices; {@code locked} while a run is going. */
    void refresh(boolean locked) {
        this.locked = locked;
        boolean on = MultiAccount.switchedOn(kind);
        if (toggle.isChecked() != on) toggle.setChecked(on);
        List<String> chosen = MultiAccount.selected(kind);
        accounts.setText(chosen.isEmpty() ? I18n.t("multiacc_pick_accounts") : I18n.format("multiacc_accounts_count", chosen.size()));
        cooldown.setText(MultiAccount.cooldownMode(kind) == MultiAccount.COOLDOWN_SKIP ? I18n.t("multiacc_cooldown_skip") : I18n.t("multiacc_cooldown_wait"));
        SettingsUi.enabled(toggle, !locked);
        SettingsUi.enabled(choices, on && !locked);
        if (team != null) {
            NewFeatures.setLabel(team, I18n.format("multiacc_unassigned_team", MultiAccount.teamMode(kind).localized()));
            SettingsUi.enabled(team, on && !locked);
        }
    }

    /** Status text: the multi-account run's while it is going or just ended, else the automation's own. */
    String status(String own) {
        TrainerTeam check = TrainerTeam.pending();
        if (check != null && check.single != null && check.kind == kind) return check.message;
        return MultiAccount.running(kind) || MultiAccount.kind() == kind && MultiAccount.overlayVisible() ? MultiAccount.status() : own;
    }

    boolean running() {
        TrainerTeam check = TrainerTeam.pending();
        return MultiAccount.running(kind) || (check != null && check.kind == kind);
    }

    /** Start: a multi-account run while the switch is on (it asks for another account if none is ticked), else {@code single}. */
    void start(Properties settings, Runnable single) {
        if (MultiAccount.switchedOn(kind)) MultiAccount.start(kind, settings);
        else if (TrainerTeam.required(kind)) {
            if (MultiAccount.running()) throw new IllegalStateException(I18n.t("multiacc_stop_run_first"));
            MultiAccount.validateTeamStart(kind, settings);
            TrainerTeam.begin(kind, TrainerTeam.Mode.ASK, single);
        }
        else single.run();
    }

    /** Stop: ends the multi-account run (and the automation), else {@code single}. */
    void stop(Runnable single) {
        TrainerTeam check = TrainerTeam.pending();
        if (check != null && check.kind == kind && check.single != null) check.release();
        else if (!MultiAccount.stop(kind)) single.run();
    }

    private void pick() {
        Context ui = Theme.wrap(activity);
        if (!AccountProfiles.globalLocation()) { Toast.makeText(activity, I18n.t("multiacc_sync_location_first"), Toast.LENGTH_SHORT).show(); return; }
        List<AccountProfileStore.Profile> list = MultiAccount.accounts();
        if (list.size() < 2) { Toast.makeText(activity, I18n.t("multiacc_add_account_first"), Toast.LENGTH_SHORT).show(); return; }
        List<String> chosen = MultiAccount.selected(kind);
        String cur = AccountSwitcher.current();
        LinearLayout box = new LinearLayout(ui); box.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); box.setPadding(pad, Theme.dp(ui, 4), pad, 0);
        TextView note = new TextView(ui); note.setText(I18n.t("multiacc_pick_note")); note.setTextColor(Theme.muted());
        box.addView(note);
        List<CheckBox> checks = new ArrayList<>();
        for (AccountProfileStore.Profile p : list) {
            CheckBox c = new CheckBox(ui);
            String name = p.trainer.isEmpty() ? I18n.t("multiacc_account_default") : p.trainer;
            c.setText(p.id.equals(cur) ? I18n.format("multiacc_account_this", name) : name);
            c.setChecked(chosen.isEmpty() ? p.id.equals(cur) : chosen.contains(p.id));
            c.setTag(p.id); checks.add(c); box.addView(c);
        }
        ScrollView scroll = new ScrollView(ui); scroll.addView(box);
        AlertDialog d = new AlertDialog.Builder(ui).setTitle(I18n.t("accounts_title")).setView(scroll)
            .setPositiveButton(I18n.t("save"), (x, w) -> {
                List<String> out = new ArrayList<>();
                for (CheckBox c : checks) if (c.isChecked()) out.add((String) c.getTag());
                MultiAccount.setSelected(kind, out); refresh(false);
            }).setNegativeButton(I18n.t("cancel"), null).create();
        DialogLifecycle.bind(activity, d, null);
        d.setOnShowListener(x -> { Theme.style(box); Theme.chrome(d); Theme.card(d); });
        d.show();
    }
}
