package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.graphics.drawable.ColorDrawable;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

/**
 * "Auto-Raid" settings dialog in the Automation section. Edits a detached {@link AutoRaidPreferences}
 * draft seeded from the coordinator-owned {@code AutoRaid} controller: every change is validated and
 * persisted through {@link AutoRaid#configure}, and Start hands the draft to {@link AutoRaid#start},
 * which freezes it for the session. Chrome follows {@link Theme}; polling and the dialog stay scoped
 * through {@link DialogLifecycle}, refreshing the visible status once a second. While a session runs the
 * configuration controls are disabled so the running settings cannot change underneath it.
 */
public final class AutoRaidDialog {
    private AutoRaidDialog() {}

    public static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); body.setPadding(pad, pad, pad, pad);

        // The draft is this dialog's own working copy; the controller keeps the authoritative one.
        final AutoRaidPreferences draft = AutoRaid.preferences();
        final org.json.JSONObject[] names = {null};

        TextView description = new TextView(ui);
        description.setText(I18n.t("autodlg_raid_desc"));
        body.addView(description);

        TextView status = new TextView(ui); body.addView(status);

        final TextView tiers = button(body, "");
        final TextView bosses = button(body, "");
        final TextView bossLimits = button(body, "");
        final TextView maxRaids = button(body, "");
        final TextView minPlayers = button(body, "");
        final TextView waitSeconds = button(body, "");
        final TextView travel = button(body, "");
        final TextView distance = button(body, "");

        final CheckBox stopShiny = new CheckBox(ui);
        stopShiny.setText(I18n.t("autodlg_raid_stop_shiny")); body.addView(stopShiny);
        final CheckBox freePass = new CheckBox(ui);
        freePass.setText(I18n.t("autodlg_raid_free_pass")); body.addView(freePass);
        final CheckBox premiumPass = new CheckBox(ui);
        premiumPass.setText(I18n.t("autodlg_raid_premium_pass")); body.addView(premiumPass);
        TextView passNote = new TextView(ui);
        passNote.setText(I18n.t("autodlg_raid_pass_note"));
        body.addView(passNote);

        final CheckBox razzBerry = new CheckBox(ui);
        razzBerry.setText(I18n.t("autodlg_raid_razz")); body.addView(razzBerry);
        final CheckBox goldenRazzBerry = new CheckBox(ui);
        goldenRazzBerry.setText(I18n.t("autodlg_raid_golden_razz")); body.addView(goldenRazzBerry);
        TextView berryNote = new TextView(ui);
        berryNote.setText(I18n.t("autodlg_raid_berry_note"));
        body.addView(berryNote);

        final MultiAccountUi multi = MultiAccountUi.add(activity, body, MultiAccount.Kind.RAID);
        final Button start = new Button(ui); start.setAllCaps(false); start.setText(I18n.t("start")); body.addView(start);
        final Button proceed = new Button(ui); proceed.setAllCaps(false);
        proceed.setText(I18n.t("autodlg_continue_run")); body.addView(proceed);
        final Button stop = new Button(ui); stop.setAllCaps(false); stop.setText(I18n.t("stop")); body.addView(stop);

        final boolean[] refreshing = {false};
        final View[] config = {tiers, bosses, bossLimits, maxRaids, minPlayers, waitSeconds, travel, distance, stopShiny, freePass, premiumPass, razzBerry, goldenRazzBerry};
        final Runnable update = () -> {
            refreshing[0] = true;
            boolean running = AutoRaid.running() || multi.running();
            status.setText(multi.status(AutoRaid.status()));
            multi.refresh(running);
            tiers.setText(I18n.format("autodlg_raid_tiers", tierSummary(draft.tierMask)));
            bosses.setText(I18n.format("autodlg_raid_bosses", bossSummary(draft.bosses, names[0])));
            int limited = AutoRaidPreferences.bossLimitMap(draft.bossLimits).size();
            bossLimits.setText(I18n.format("autodlg_boss_limits", limited == 0 ? I18n.t("autodlg_none") : I18n.format("autodlg_boss_limits_set", limited)));
            bossLimits.setVisibility(draft.bosses.isEmpty() ? View.GONE : View.VISIBLE);
            maxRaids.setText(I18n.format("autodlg_max_raids", draft.maxRaids));
            minPlayers.setText(I18n.format("autodlg_min_players", draft.minPlayers));
            waitSeconds.setText(I18n.format("autodlg_lobby_wait", draft.waitSeconds));
            travel.setText(I18n.format("autodlg_travel_raids", I18n.t(draft.walk ? "map_tap_walk" : "map_tap_teleport")));
            distance.setText(I18n.format("autodlg_stay_within", distanceSummary(draft.maxDistanceKm)));
            stopShiny.setChecked(draft.stopOnShiny);
            freePass.setChecked(draft.freePass);
            premiumPass.setChecked(draft.premiumPass);
            razzBerry.setChecked(draft.razzBerry);
            goldenRazzBerry.setChecked(draft.goldenRazzBerry);
            for (View v : config) SettingsUi.enabled(v, !running);
            start.setEnabled(!running);
            proceed.setVisibility(MultiAccount.raidPaused() ? View.VISIBLE : View.GONE);
            stop.setEnabled(running);
            refreshing[0] = false;
        };

        tiers.setOnClickListener(v -> tierPicker(activity, draft, update));
        bosses.setOnClickListener(v -> bossInput(activity, draft, update));
        bossLimits.setOnClickListener(v -> bossLimitsInput(activity, draft, update, names[0]));
        maxRaids.setOnClickListener(v -> intInput(activity, draft, update, I18n.format("autodlg_max_raids_title",
            AutoRaidPreferences.MAX_RAIDS_MIN, AutoRaidPreferences.MAX_RAIDS_MAX),
            AutoRaidPreferences.MAX_RAIDS_MIN, AutoRaidPreferences.MAX_RAIDS_MAX, draft.maxRaids, n -> draft.maxRaids = n));
        minPlayers.setOnClickListener(v -> intInput(activity, draft, update, I18n.format("autodlg_min_players_title",
            AutoRaidPreferences.MIN_PLAYERS_MIN, AutoRaidPreferences.MIN_PLAYERS_MAX),
            AutoRaidPreferences.MIN_PLAYERS_MIN, AutoRaidPreferences.MIN_PLAYERS_MAX, draft.minPlayers, n -> draft.minPlayers = n));
        waitSeconds.setOnClickListener(v -> intInput(activity, draft, update, I18n.format("autodlg_lobby_wait_title",
            AutoRaidPreferences.WAIT_MIN, AutoRaidPreferences.WAIT_MAX),
            AutoRaidPreferences.WAIT_MIN, AutoRaidPreferences.WAIT_MAX, draft.waitSeconds, n -> draft.waitSeconds = n));
        travel.setOnClickListener(v -> travelPicker(activity, draft, update));
        distance.setOnClickListener(v -> distancePicker(activity, draft, update));
        stopShiny.setOnCheckedChangeListener((v, on) -> { if (!refreshing[0]) { draft.stopOnShiny = on; apply(activity, draft, update); } });
        freePass.setOnCheckedChangeListener((v, on) -> { if (!refreshing[0]) { draft.freePass = on; apply(activity, draft, update); } });
        premiumPass.setOnCheckedChangeListener((v, on) -> { if (!refreshing[0]) { draft.premiumPass = on; apply(activity, draft, update); } });
        razzBerry.setOnCheckedChangeListener((v, on) -> { if (!refreshing[0]) { draft.razzBerry = on; apply(activity, draft, update); } });
        goldenRazzBerry.setOnCheckedChangeListener((v, on) -> { if (!refreshing[0]) { draft.goldenRazzBerry = on; apply(activity, draft, update); } });

        start.setOnClickListener(v -> {
            try { java.util.Properties settings = new java.util.Properties(); draft.write(settings); multi.start(settings, () -> AutoRaid.start(draft)); }
            catch (IllegalArgumentException | IllegalStateException refused) { toast(activity, refused.getMessage()); }
            update.run();
        });
        proceed.setOnClickListener(v -> {
            try { MultiAccount.continueAfterRaid(); }
            catch (IllegalStateException refused) { toast(activity, refused.getMessage()); }
            update.run();
        });
        stop.setOnClickListener(v -> { multi.stop(AutoRaid::stop); update.run(); });

        update.run();
        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog dialog = Theme.builder(ui).setTitle(I18n.t("task_auto_raid")).setView(scroll)
            .setPositiveButton(I18n.t("autodlg_done"), null).create();
        Handler handler = new Handler(Looper.getMainLooper());
        Runnable refresh = new Runnable() {
            public void run() { if (dialog.isShowing()) { update.run(); handler.postDelayed(this, 1000); } }
        };
        DialogLifecycle.bind(activity, dialog, () -> handler.removeCallbacks(refresh));
        dialog.setOnShowListener(d -> {
            Theme.style(body); Theme.chrome(dialog);
            Theme.card(dialog);
            handler.post(refresh);
        });
        dialog.show();
        new Thread(() -> {
            org.json.JSONObject loaded = PokemonSpeciesDialog.readNames(activity);
            activity.runOnUiThread(() -> {
                if (!dialog.isShowing() || activity.isFinishing() || activity.isDestroyed()) return;
                names[0] = loaded;
                update.run();
            });
        }, "pgrazor-raid-names").start();
    }

    /** Persists the current draft through the controller, reporting any rejection without changing it. */
    private static void apply(Activity activity, AutoRaidPreferences draft, Runnable update) {
        try { AutoRaid.configure(draft); }
        catch (IllegalArgumentException | IllegalStateException refused) {
            java.util.Properties saved = new java.util.Properties();
            AutoRaid.preferences().write(saved); draft.read(saved);
            toast(activity, refused.getMessage());
        }
        update.run();
    }

    private interface IntSetter { void set(int value); }

    private static void intInput(Activity a, AutoRaidPreferences draft, Runnable update,
                                 String title, int min, int max, int current, IntSetter save) {
        Context ui = Theme.wrap(a);
        EditText edit = new EditText(ui); edit.setSingleLine(true); edit.setText(String.valueOf(current));
        edit.setInputType(InputType.TYPE_CLASS_NUMBER);
        AlertDialog d = Theme.builder(ui).setTitle(title).setView(edit)
            .setPositiveButton(I18n.t("save"), null).setNegativeButton(I18n.t("cancel"), null).create();
        DialogLifecycle.bind(a, d, null);
        d.setOnShowListener(x -> { Theme.style(edit); Theme.chrome(d);
            d.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(w -> {
                try {
                    int n = Integer.parseInt(edit.getText().toString().trim());
                    if (n < min || n > max) throw new NumberFormatException();
                    save.set(n); apply(a, draft, update); d.dismiss();
                } catch (NumberFormatException e) { edit.setError(I18n.format("autodlg_number_range_error", min, max)); }
            });
        });
        d.show();
    }

    private static void bossInput(Activity a, AutoRaidPreferences draft, Runnable update) {
        // Auto-Raid's picker: category browsing + bulk select, saving only the canonical boss Dex IDs.
        PokemonSpeciesDialog.showRaidLineup(a, I18n.t("autodlg_raid_bosses_title"), "bosses", AutoRaidPreferences.MAX_BOSSES, draft.tierMask,
            () -> draft.bosses, value -> {
                draft.bosses = AutoRaidPreferences.normalizeBosses(value);
                draft.bossLimits = AutoRaidPreferences.normalizeBossLimits(draft.bossLimits, draft.bosses);
                apply(a, draft, update);
            }, null, I18n.t("autodlg_any_boss"));
    }

    /** One number per chosen boss; blank means that boss is only bound by the overall maximum. */
    private static void bossLimitsInput(Activity a, AutoRaidPreferences draft, Runnable update, org.json.JSONObject names) {
        if (draft.bosses.isEmpty()) return;
        Context ui = Theme.wrap(a);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); body.setPadding(pad, Theme.dp(ui, 8), pad, 0);
        TextView help = new TextView(ui);
        help.setText(I18n.t("autodlg_raid_limits_help"));
        body.addView(help);
        java.util.TreeMap<Integer, Integer> limits = AutoRaidPreferences.bossLimitMap(draft.bossLimits);
        java.util.List<Integer> ids = new java.util.ArrayList<>();
        java.util.List<EditText> edits = new java.util.ArrayList<>();
        for (String token : draft.bosses.split(",")) {
            int id = Integer.parseInt(token);
            LinearLayout row = new LinearLayout(ui); row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(android.view.Gravity.CENTER_VERTICAL);
            TextView label = new TextView(ui);
            String name = names == null ? "" : names.optString(token, "");
            label.setText(name.isEmpty() ? "#" + id : name);
            EditText edit = new EditText(ui); edit.setSingleLine(true); edit.setHint(I18n.t("autodlg_no_limit"));
            edit.setInputType(InputType.TYPE_CLASS_NUMBER);
            Integer n = limits.get(id); if (n != null) edit.setText(String.valueOf(n));
            row.addView(label, new LinearLayout.LayoutParams(0, -2, 1f));
            row.addView(edit, new LinearLayout.LayoutParams(Theme.dp(ui, 110), -2));
            body.addView(row);
            ids.add(id); edits.add(edit);
        }
        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog d = Theme.builder(ui).setTitle(I18n.t("autodlg_per_boss_limits")).setView(scroll)
            .setPositiveButton(I18n.t("save"), null).setNeutralButton(I18n.t("autodlg_clear"), null).setNegativeButton(I18n.t("cancel"), null).create();
        DialogLifecycle.bind(a, d, null);
        d.setOnShowListener(x -> { Theme.style(body); Theme.chrome(d);
            Theme.card(d);
            d.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(w -> { for (EditText e : edits) e.setText(""); });
            d.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(w -> {
                StringBuilder out = new StringBuilder();
                for (int i = 0; i < ids.size(); i++) {
                    String text = edits.get(i).getText().toString().trim();
                    if (text.isEmpty()) continue;
                    int n;
                    try { n = Integer.parseInt(text); } catch (NumberFormatException e) { n = 0; }
                    if (n < AutoRaidPreferences.MAX_RAIDS_MIN || n > AutoRaidPreferences.MAX_RAIDS_MAX) {
                        edits.get(i).setError(AutoRaidPreferences.MAX_RAIDS_MIN + "-" + AutoRaidPreferences.MAX_RAIDS_MAX);
                        return;
                    }
                    if (out.length() > 0) out.append(',');
                    out.append(ids.get(i)).append(':').append(n);
                }
                draft.bossLimits = out.toString(); apply(a, draft, update); d.dismiss();
            });
        });
        d.show();
    }

    private static String bossSummary(String bosses, org.json.JSONObject names) {
        if (bosses == null || bosses.isEmpty()) return I18n.t("autodlg_any");
        String[] ids = bosses.split(",");
        StringBuilder out = new StringBuilder();
        for (int i = 0; i < Math.min(3, ids.length); i++) {
            if (i > 0) out.append(", ");
            String name = names == null ? "" : names.optString(ids[i], "");
            out.append(name.isEmpty() ? "#" + ids[i] : name);
        }
        if (ids.length > 3) out.append(I18n.format("autodlg_plus_more", ids.length - 3));
        return out.toString();
    }

    private static void tierPicker(Activity a, AutoRaidPreferences draft, Runnable update) {
        Context ui = Theme.wrap(a);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        TextView help = new TextView(ui);
        help.setText(I18n.t("autodlg_tier_picker_help")); body.addView(help);
        final int[] mask = {draft.tierMask};
        for (int i = 0; i < AutoRaidPreferences.TIER_LABELS.length; i++) {
            final int bit = 1 << i;
            CheckBox row = new CheckBox(ui); row.setText(tierLabel(i));
            row.setChecked((mask[0] & bit) != 0);
            row.setOnCheckedChangeListener((v, on) -> { if (on) mask[0] |= bit; else mask[0] &= ~bit; });
            body.addView(row);
        }
        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog d = Theme.builder(ui).setTitle(I18n.t("autodlg_raid_tiers_title")).setView(scroll)
            .setPositiveButton(I18n.t("save"), null).setNegativeButton(I18n.t("cancel"), null).create();
        DialogLifecycle.bind(a, d, null);
        d.setOnShowListener(x -> { Theme.style(body); Theme.chrome(d);
            d.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
                draft.tierMask = mask[0]; apply(a, draft, update); d.dismiss();
            });
        });
        d.show();
    }

    private static void travelPicker(Activity a, AutoRaidPreferences draft, Runnable update) {
        Context ui = Theme.wrap(a);
        AlertDialog d = Theme.builder(ui).setTitle(I18n.t("autodlg_travel_raids_title"))
            .setNegativeButton(I18n.t("cancel"), null).create();
        ChoiceList.attach(d, new String[]{
            I18n.t("autodlg_travel_teleport_option"),
            I18n.t("autodlg_travel_walk_option")
        }, index -> { draft.walk = index == 1; apply(a, draft, update); });
        DialogLifecycle.bind(a, d, null);
        d.setOnShowListener(x -> { Theme.chrome(d);
            Theme.card(d);
        });
        d.show();
    }

    private static void distancePicker(Activity a, AutoRaidPreferences draft, Runnable update) {
        Context ui = Theme.wrap(a);
        AlertDialog d = Theme.builder(ui).setTitle(I18n.t("autodlg_stay_within_title"))
            .setNegativeButton(I18n.t("cancel"), null).create();
        final int[] choices = AutoRaidPreferences.DISTANCE_CHOICES_KM;
        String[] labels = new String[choices.length];
        for (int i = 0; i < choices.length; i++)
            labels[i] = choices[i] == 0 ? I18n.t("autodlg_distance_no_limit")
                : I18n.format("autodlg_distance_within", choices[i], choices[i]);
        ChoiceList.attach(d, labels, index -> { draft.maxDistanceKm = choices[index]; apply(a, draft, update); });
        DialogLifecycle.bind(a, d, null);
        d.setOnShowListener(x -> { Theme.chrome(d);
            Theme.card(d);
        });
        d.show();
    }

    private static final String[] TIER_KEYS = {"autodlg_tier_1", "autodlg_tier_3", "autodlg_tier_5", "autodlg_tier_mega", "autodlg_tier_shadow", "autodlg_tier_primal", "autodlg_tier_ultra_beast"};

    private static String tierLabel(int index) {
        return I18n.t(TIER_KEYS[Math.max(0, Math.min(TIER_KEYS.length - 1, index))]);
    }

    private static String tierSummary(int mask) {
        if (mask == 0) return I18n.t("autodlg_any");
        StringBuilder out = new StringBuilder();
        for (int i = 0; i < AutoRaidPreferences.TIER_LABELS.length; i++)
            if ((mask & (1 << i)) != 0) { if (out.length() > 0) out.append(", "); out.append(tierLabel(i)); }
        return out.toString();
    }

    private static String distanceSummary(int km) {
        return km <= 0 ? I18n.t("autodlg_no_limit") : I18n.format("autodlg_km", km);
    }

    private static TextView button(LinearLayout body, String text) {
        Button b = new Button(body.getContext()); b.setText(text); b.setAllCaps(false); body.addView(b); return b;
    }

    private static void toast(Activity activity, String message) {
        Toast.makeText(activity, message == null || message.isEmpty() ? I18n.t("autodlg_raid_update_failed") : message,
            Toast.LENGTH_SHORT).show();
    }
}
