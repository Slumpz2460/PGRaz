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
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

/**
 * "Auto Rocket" dialog in Automation. Edits a detached {@link AutoRocketPreferences} draft; every change
 * is saved through {@link AutoRocket#configure}, and Start freezes it for the session. Settings are
 * locked while a session runs.
 */
public final class AutoRocketDialog {
    private AutoRocketDialog() {}

    public static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); body.setPadding(pad, pad, pad, pad);

        final AutoRocketPreferences draft = AutoRocket.preferences();

        TextView description = new TextView(ui);
        description.setText(I18n.t("autodlg_rocket_desc"));
        body.addView(description);

        TextView status = new TextView(ui); body.addView(status);

        final TextView targets = button(body, "");
        final TextView grunts = button(body, "");
        final TextView maxBattles = button(body, "");
        final TextView travel = button(body, "");
        final TextView distance = button(body, "");
        final TextView catches = button(body, "");
        TextView note = new TextView(ui);
        note.setText(I18n.t("autodlg_rocket_note"));
        body.addView(note);

        final MultiAccountUi multi = MultiAccountUi.add(activity, body, MultiAccount.Kind.ROCKET);
        final Button start = new Button(ui); start.setAllCaps(false); start.setText(I18n.t("start")); body.addView(start);
        final Button stop = new Button(ui); stop.setAllCaps(false); stop.setText(I18n.t("stop")); body.addView(stop);

        final View[] config = {targets, grunts, maxBattles, travel, distance, catches};
        final Runnable update = () -> {
            boolean running = AutoRocket.running() || multi.running();
            status.setText(multi.status(AutoRocket.status()));
            multi.refresh(running);
            targets.setText(I18n.format("autodlg_rocket_battle", targetLabel(draft.targets)));
            grunts.setText(I18n.format("autodlg_rocket_grunts", gruntSummary(draft.gruntTypes)));
            maxBattles.setText(I18n.format("autodlg_rocket_max_battles", draft.maxBattles));
            travel.setText(I18n.format("autodlg_travel_stops", I18n.t(draft.walk ? "map_tap_walk" : "map_tap_teleport")));
            distance.setText(I18n.format("autodlg_stay_within", distanceSummary(draft.maxDistanceKm)));
            catches.setText(I18n.format("autodlg_rocket_catches", I18n.t(draft.useTransferRules ? "autodlg_use_transfer_rules" : "autodlg_keep_all")));
            for (View v : config) SettingsUi.enabled(v, !running);
            start.setEnabled(!running);
            stop.setEnabled(running);
        };

        targets.setOnClickListener(v -> choose(activity, I18n.t("autodlg_rocket_battle_title"), new String[]{
            I18n.t("autodlg_rocket_grunts_only_option"),
            I18n.t("autodlg_rocket_grunts_leaders_option")
        }, i -> { draft.targets = i; apply(activity, draft, update); }));
        grunts.setOnClickListener(v -> chooseGrunts(activity, draft, update));
        maxBattles.setOnClickListener(v -> intInput(activity, draft, update, I18n.format("autodlg_rocket_max_battles_title",
            AutoRocketPreferences.MAX_BATTLES_MIN, AutoRocketPreferences.MAX_BATTLES_MAX),
            AutoRocketPreferences.MAX_BATTLES_MIN, AutoRocketPreferences.MAX_BATTLES_MAX, draft.maxBattles));
        travel.setOnClickListener(v -> choose(activity, I18n.t("autodlg_rocket_travel_title"), new String[]{
            I18n.t("autodlg_travel_walk_option"),
            I18n.t("autodlg_rocket_teleport_option")
        }, i -> { draft.walk = i == 0; apply(activity, draft, update); }));
        distance.setOnClickListener(v -> {
            final int[] choices = AutoRocketPreferences.DISTANCE_CHOICES_KM;
            String[] labels = new String[choices.length];
            for (int i = 0; i < choices.length; i++)
                labels[i] = choices[i] == 0 ? I18n.t("autodlg_rocket_distance_no_limit")
                    : I18n.format("autodlg_rocket_distance_within", choices[i], choices[i]);
            choose(activity, I18n.t("autodlg_stay_within_title"), labels, i -> { draft.maxDistanceKm = choices[i]; apply(activity, draft, update); });
        });
        catches.setOnClickListener(v -> choose(activity, I18n.t("autodlg_caught_pokemon_title"), new String[]{
            I18n.t("autodlg_rocket_keep_all_option"),
            I18n.t("autodlg_rocket_transfer_option")
        }, i -> { draft.useTransferRules = i == 1; apply(activity, draft, update); }));

        start.setOnClickListener(v -> {
            try { java.util.Properties settings = new java.util.Properties(); draft.write(settings); multi.start(settings, () -> AutoRocket.start(draft)); }
            catch (IllegalArgumentException | IllegalStateException refused) { toast(activity, refused.getMessage()); }
            update.run();
        });
        stop.setOnClickListener(v -> { multi.stop(AutoRocket::stop); update.run(); });

        update.run();
        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog dialog = Theme.builder(ui).setTitle(I18n.t("task_auto_rocket")).setView(scroll)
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
    }

    /** Saves the draft through the controller, reverting it and reporting any rejection. */
    private static void apply(Activity activity, AutoRocketPreferences draft, Runnable update) {
        try { AutoRocket.configure(draft); }
        catch (IllegalArgumentException | IllegalStateException refused) {
            java.util.Properties saved = new java.util.Properties();
            AutoRocket.preferences().write(saved); draft.read(saved);
            toast(activity, refused.getMessage());
        }
        update.run();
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

    /** Ticks for each grunt type; at least one must stay ticked. */
    private static void chooseGrunts(Activity a, AutoRocketPreferences draft, Runnable update) {
        Context ui = Theme.wrap(a);
        LinearLayout list = new LinearLayout(ui); list.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); list.setPadding(pad, Theme.dp(ui, 4), pad, 0);
        // Typed grunts only; none picked (or all picked) battles every grunt, untyped ones included.
        final boolean all = (draft.gruntTypes & AutoRocketPreferences.GRUNTS_ALL) == AutoRocketPreferences.GRUNTS_ALL;
        final boolean[] ticks = new boolean[19];
        final LinearLayout[] tiles = new LinearLayout[19];
        TextView note = new TextView(ui); note.setTextSize(13); note.setTextColor(Theme.muted());
        note.setPadding(0, 0, 0, Theme.dp(ui, 8));
        final Runnable refresh = () -> {
            int picked = 0;
            for (int t = 1; t <= 18; t++) { styleTile(ui, tiles[t], ticks[t]); if (ticks[t]) picked++; }
            note.setText(picked == 0 ? I18n.t("autodlg_rocket_none_picked") : I18n.format("autodlg_rocket_picked", picked));
        };
        list.addView(note);
        LinearLayout row = null;
        for (int t = 1; t <= 18; t++) {
            if ((t - 1) % 3 == 0) {
                row = new LinearLayout(ui); row.setOrientation(LinearLayout.HORIZONTAL);
                list.addView(row, new LinearLayout.LayoutParams(-1, -2));
            }
            final int type = t;
            ticks[t] = !all && (draft.gruntTypes >> t & 1) != 0;
            LinearLayout tile = typeTile(ui, t);
            tile.setOnClickListener(v -> { ticks[type] = !ticks[type]; refresh.run(); });
            tiles[t] = tile;
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, -2, 1);
            int gap = Theme.dp(ui, 4); lp.setMargins(gap, gap, gap, gap);
            row.addView(tile, lp);
        }
        refresh.run();
        ScrollView scroll = new ScrollView(ui); scroll.addView(list);
        AlertDialog d = Theme.builder(ui).setTitle(I18n.t("autodlg_grunts_title")).setView(scroll)
            .setPositiveButton(I18n.t("save"), null).setNeutralButton(I18n.t("autodlg_clear"), null).setNegativeButton(I18n.t("cancel"), null).create();
        DialogLifecycle.bind(a, d, null);
        d.setOnShowListener(x -> { Theme.chrome(d);
            Theme.card(d);
            d.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(w -> { java.util.Arrays.fill(ticks, false); refresh.run(); });
            d.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(w -> {
                draft.gruntTypes = AutoRocketPreferences.gruntMask(ticks); apply(a, draft, update); d.dismiss();
            });
        });
        d.show();
    }

    /** A grunt-type tile: the game's type icon above its name. */
    private static LinearLayout typeTile(Context ui, int type) {
        LinearLayout tile = new LinearLayout(ui); tile.setOrientation(LinearLayout.VERTICAL);
        tile.setGravity(android.view.Gravity.CENTER_HORIZONTAL);
        int p = Theme.dp(ui, 8); tile.setPadding(p, p, p, p);
        tile.setClickable(true); tile.setFocusable(true);
        tile.setContentDescription(I18n.format("autodlg_type_grunts", PokemonTypes.name(type)));
        android.widget.ImageView icon = new android.widget.ImageView(ui);
        try (java.io.InputStream in = PgAssets.open(ui, "pgrazor/map-icons/type-" + type + ".png")) {
            icon.setImageBitmap(android.graphics.BitmapFactory.decodeStream(in));
        } catch (Exception missing) {
            android.graphics.drawable.GradientDrawable dot = new android.graphics.drawable.GradientDrawable();
            dot.setShape(android.graphics.drawable.GradientDrawable.OVAL); dot.setColor(PokemonTypes.color(type));
            icon.setImageDrawable(dot);
        }
        int size = Theme.dp(ui, 40);
        tile.addView(icon, new LinearLayout.LayoutParams(size, size));
        TextView name = new TextView(ui); name.setText(PokemonTypes.name(type)); name.setTextSize(13);
        name.setGravity(android.view.Gravity.CENTER); name.setSingleLine(true);
        name.setPadding(0, Theme.dp(ui, 4), 0, 0);
        tile.addView(name, new LinearLayout.LayoutParams(-1, -2));
        return tile;
    }

    /** Picked: accent outline, tinted fill, full colour. Not picked: faint outline, dimmed. */
    private static void styleTile(Context ui, LinearLayout tile, boolean picked) {
        android.graphics.drawable.GradientDrawable bg = new android.graphics.drawable.GradientDrawable();
        bg.setCornerRadius(Theme.dp(ui, 12));
        int accent = Theme.accent();
        if (picked) { bg.setColor((accent & 0x00ffffff) | 0x26000000); bg.setStroke(Theme.dp(ui, 2), accent); }
        else { bg.setColor(0x00000000); bg.setStroke(Theme.dp(ui, 1), (Theme.muted() & 0x00ffffff) | 0x40000000); }
        tile.setBackground(bg);
        tile.getChildAt(0).setAlpha(picked ? 1f : 0.45f);
        TextView name = (TextView) tile.getChildAt(1);
        name.setTextColor(picked ? Theme.ink() : Theme.muted());
        name.setTypeface(null, picked ? android.graphics.Typeface.BOLD : android.graphics.Typeface.NORMAL);
        tile.setSelected(picked);
    }

    private static void intInput(Activity a, AutoRocketPreferences draft, Runnable update, String title, int min, int max, int current) {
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
                    draft.maxBattles = n; apply(a, draft, update); d.dismiss();
                } catch (NumberFormatException e) { edit.setError(I18n.format("autodlg_number_range_error", min, max)); }
            });
        });
        d.show();
    }

    private static String targetLabel(int targets) {
        return I18n.t(targets == AutoRocketPreferences.TARGETS_GRUNTS ? "autodlg_rocket_target_grunts" : "autodlg_rocket_target_leaders");
    }

    /** "All", the localized type names, or "N types". */
    private static String gruntSummary(int mask) {
        if ((mask & AutoRocketPreferences.GRUNTS_ALL) == AutoRocketPreferences.GRUNTS_ALL) return I18n.t("autodlg_all");
        java.util.List<String> names = new java.util.ArrayList<>();
        for (int t = 1; t <= 18; t++) if ((mask >> t & 1) != 0) names.add(PokemonTypes.name(t));
        if (names.isEmpty()) return I18n.t("autodlg_all");
        return names.size() <= 2 ? String.join(", ", names) : I18n.format("autodlg_types_count", names.size());
    }

    private static String distanceSummary(int km) {
        return km <= 0 ? I18n.t("autodlg_no_limit") : I18n.format("autodlg_km", km);
    }

    private static TextView button(LinearLayout body, String text) {
        Button b = new Button(body.getContext()); b.setText(text); b.setAllCaps(false); body.addView(b); return b;
    }

    private static void toast(Activity activity, String message) {
        Toast.makeText(activity, message == null || message.isEmpty() ? I18n.t("autodlg_rocket_update_failed") : message,
            Toast.LENGTH_SHORT).show();
    }
}
