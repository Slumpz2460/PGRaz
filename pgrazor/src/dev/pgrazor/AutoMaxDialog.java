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
 * "Auto Max" dialog in Automation. Edits a detached {@link AutoMaxPreferences} draft; every change is
 * saved through {@link AutoMax#configure}, and Start freezes it for the session. Settings are locked
 * while a session runs.
 */
public final class AutoMaxDialog {
    private AutoMaxDialog() {}

    public static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); body.setPadding(pad, pad, pad, pad);

        final AutoMaxPreferences draft = AutoMax.preferences();
        final org.json.JSONObject[] names = {null};

        TextView status = new TextView(ui); body.addView(status);

        final TextView tiers = button(body, "");
        final TextView bosses = button(body, "");
        final TextView maxBattles = button(body, "");
        final TextView minPlayers = button(body, "");
        final TextView travel = button(body, "");
        final TextView distance = button(body, "");
        final CheckBox station = new CheckBox(ui);
        station.setText(I18n.t("autodlg_max_station")); body.addView(station);
        final CheckBox collect = new CheckBox(ui);
        collect.setText(I18n.t("autodlg_max_collect")); body.addView(collect);

        final MultiAccountUi multi = MultiAccountUi.add(activity, body, MultiAccount.Kind.MAX);
        final Button start = new Button(ui); start.setAllCaps(false); start.setText(I18n.t("start")); body.addView(start);
        final Button stop = new Button(ui); stop.setAllCaps(false); stop.setText(I18n.t("stop")); body.addView(stop);

        final boolean[] refreshing = {false};
        final View[] config = {tiers, bosses, maxBattles, minPlayers, travel, distance, station, collect};
        final Runnable update = () -> {
            refreshing[0] = true;
            boolean running = AutoMax.running() || multi.running();
            status.setText(multi.status(AutoMax.status()));
            multi.refresh(running);
            tiers.setText(I18n.format("autodlg_max_battles_label", tierSummary(draft.tierMask)));
            bosses.setText(I18n.format("autodlg_max_bosses", bossSummary(draft.bosses, names[0])));
            maxBattles.setText(I18n.format("autodlg_max_battles", draft.maxBattles));
            minPlayers.setText(I18n.format("autodlg_max_min_trainers", draft.minPlayers));
            travel.setText(I18n.format("autodlg_max_travel", I18n.t(draft.walk ? "map_tap_walk" : "map_tap_teleport")));
            distance.setText(I18n.format("autodlg_stay_within", distanceSummary(draft.maxDistanceKm)));
            station.setChecked(draft.station);
            collect.setChecked(draft.collect);
            for (View v : config) SettingsUi.enabled(v, !running);
            start.setEnabled(!running);
            stop.setEnabled(running);
            refreshing[0] = false;
        };

        tiers.setOnClickListener(v -> tierPicker(activity, draft, update));
        bosses.setOnClickListener(v -> PokemonSpeciesDialog.showRaid(activity, I18n.t("autodlg_max_bosses_title"), "bosses",
            AutoRaidPreferences.MAX_BOSSES, () -> draft.bosses, value -> {
                draft.bosses = AutoRaidPreferences.normalizeBosses(value);
                apply(activity, draft, update);
            }, null, I18n.t("autodlg_any_boss")));
        maxBattles.setOnClickListener(v -> intInput(activity, draft, update, I18n.format("autodlg_rocket_max_battles_title",
            AutoMaxPreferences.MAX_BATTLES_MIN, AutoMaxPreferences.MAX_BATTLES_MAX),
            AutoMaxPreferences.MAX_BATTLES_MIN, AutoMaxPreferences.MAX_BATTLES_MAX, draft.maxBattles, n -> draft.maxBattles = n));
        minPlayers.setOnClickListener(v -> intInput(activity, draft, update, I18n.format("autodlg_max_min_trainers_title",
            AutoMaxPreferences.MIN_PLAYERS_MIN, AutoMaxPreferences.MIN_PLAYERS_MAX),
            AutoMaxPreferences.MIN_PLAYERS_MIN, AutoMaxPreferences.MIN_PLAYERS_MAX, draft.minPlayers, n -> draft.minPlayers = n));
        travel.setOnClickListener(v -> choose(activity, I18n.t("autodlg_max_travel_title"), new String[]{
            I18n.t("autodlg_travel_walk_option"),
            I18n.t("autodlg_max_teleport_option")
        }, i -> { draft.walk = i == 0; apply(activity, draft, update); }));
        distance.setOnClickListener(v -> {
            final int[] choices = AutoMaxPreferences.DISTANCE_CHOICES_KM;
            String[] labels = new String[choices.length];
            for (int i = 0; i < choices.length; i++)
                labels[i] = choices[i] == 0 ? I18n.t("autodlg_max_distance_no_limit")
                    : I18n.format("autodlg_max_distance_within", choices[i], choices[i]);
            choose(activity, I18n.t("autodlg_stay_within_title"), labels, i -> { draft.maxDistanceKm = choices[i]; apply(activity, draft, update); });
        });
        station.setOnCheckedChangeListener((v, on) -> { if (!refreshing[0]) { draft.station = on; apply(activity, draft, update); } });
        collect.setOnCheckedChangeListener((v, on) -> { if (!refreshing[0]) { draft.collect = on; apply(activity, draft, update); } });

        start.setOnClickListener(v -> {
            try { java.util.Properties settings = new java.util.Properties(); draft.write(settings); multi.start(settings, () -> AutoMax.start(draft)); }
            catch (IllegalArgumentException | IllegalStateException refused) { toast(activity, refused.getMessage()); }
            update.run();
        });
        stop.setOnClickListener(v -> { multi.stop(AutoMax::stop); update.run(); });

        update.run();
        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog dialog = Theme.builder(ui).setTitle(I18n.t("task_auto_max")).setView(scroll)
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
        }, "pgrazor-max-names").start();
    }

    /** Saves the draft through the controller, reverting it and reporting any rejection. */
    private static void apply(Activity activity, AutoMaxPreferences draft, Runnable update) {
        try { AutoMax.configure(draft); }
        catch (IllegalArgumentException | IllegalStateException refused) {
            java.util.Properties saved = new java.util.Properties();
            AutoMax.preferences().write(saved); draft.read(saved);
            toast(activity, refused.getMessage());
        }
        update.run();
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

    private static void tierPicker(Activity a, AutoMaxPreferences draft, Runnable update) {
        Context ui = Theme.wrap(a);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        final int[] mask = {draft.tierMask};
        for (int i = 0; i < AutoMaxPreferences.TIER_LABELS.length; i++) {
            final int bit = 1 << i;
            CheckBox row = new CheckBox(ui); row.setText(tierLabel(i));
            row.setChecked((mask[0] & bit) != 0);
            row.setOnCheckedChangeListener((v, on) -> { if (on) mask[0] |= bit; else mask[0] &= ~bit; });
            body.addView(row);
        }
        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog d = Theme.builder(ui).setTitle(I18n.t("autodlg_max_tiers_title")).setView(scroll)
            .setPositiveButton(I18n.t("save"), null).setNegativeButton(I18n.t("cancel"), null).create();
        DialogLifecycle.bind(a, d, null);
        d.setOnShowListener(x -> { Theme.style(body); Theme.chrome(d);
            Theme.card(d);
            d.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
                if (mask[0] == 0) { toast(a, I18n.t("autodlg_max_choose_tier")); return; }
                draft.tierMask = mask[0]; apply(a, draft, update); d.dismiss();
            });
        });
        d.show();
    }

    private interface Chosen { void pick(int index); }

    private static void choose(Activity a, String title, String[] labels, Chosen chosen) {
        Context ui = Theme.wrap(a);
        AlertDialog d = Theme.builder(ui).setTitle(title).setNegativeButton(I18n.t("cancel"), null).create();
        ChoiceList.attach(d, labels, chosen::pick);
        DialogLifecycle.bind(a, d, null);
        d.setOnShowListener(x -> { Theme.chrome(d);
            Theme.card(d);
        });
        d.show();
    }

    private interface IntSetter { void set(int value); }

    private static void intInput(Activity a, AutoMaxPreferences draft, Runnable update, String title, int min, int max,
                                 int current, IntSetter save) {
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

    private static final String[] TIER_KEYS = {"autodlg_maxtier_1", "autodlg_maxtier_2", "autodlg_maxtier_3", "autodlg_maxtier_4", "autodlg_maxtier_5", "autodlg_maxtier_gmax", "autodlg_maxtier_special"};

    private static String tierLabel(int index) {
        return I18n.t(TIER_KEYS[Math.max(0, Math.min(TIER_KEYS.length - 1, index))]);
    }

    private static String tierSummary(int mask) {
        if (mask == 0) return I18n.t("autodlg_any");
        StringBuilder out = new StringBuilder();
        for (int i = 0; i < AutoMaxPreferences.TIER_LABELS.length; i++)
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
        Toast.makeText(activity, message == null || message.isEmpty() ? I18n.t("autodlg_max_update_failed") : message,
            Toast.LENGTH_SHORT).show();
    }
}
