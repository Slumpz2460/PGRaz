package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.PorterDuff;
import android.graphics.drawable.ColorDrawable;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

/**
 * Automation hub (Shiny Sniper and one-shot tasks), opened from the quick menu and mirrored in the settings panel's
 * "Automation" section. Shiny Sniper runs until stopped; every other task runs once when the user starts it, with no recurring
 * toggles. The Daily Incense Session and Remote Gym Feeding dialogs drive the coordinator-owned
 * {@link OneShotAutomation} runtime; Mass Evolve reuses the existing {@link BatchEvolutionSettings}.
 * Chrome follows {@link Theme}; polling and dialogs stay scoped through {@link DialogLifecycle}.
 */
public final class AutomationPanel {
    private AutomationPanel() {}

    /**
     * The Automation list: tasks grouped by category, the way the settings home groups its pages. Each row
     * carries the game's own icon for the task (bundled PokeMiners art, see assets/map-icons/NOTICE.txt),
     * a line on what it does, and "Running" while it runs.
     */
    public static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); body.setPadding(pad, Theme.dp(ui, 4), pad, pad);
        final AlertDialog[] holder = new AlertDialog[1];
        final java.util.List<Runnable> recolor = new java.util.ArrayList<>();
        final java.util.List<View> group = new java.util.ArrayList<>();
        category(ui, body, group, I18n.t("autopanel_cat_daily"), recolor);
        task(ui, group, holder, recolor, "auto-dailies.png", false, "EZ Button Dailies", I18n.t("autopanel_about_ez_dailies"),
            EzDailies.running(), () -> EzDailiesDialog.show(activity));
        category(ui, body, group, I18n.t("autopanel_cat_catching"), recolor);
        task(ui, group, holder, recolor, "auto-shundo.png", true, "Shiny Sniper*", I18n.t("autopanel_about_shiny_sniper"),
            ShundoSniper.active(), () -> ShundoSniper.show(activity));
        task(ui, group, holder, recolor, "auto-shiny-scan.png", true, "Shiny Scanner", I18n.t("autopanel_about_shiny_scanner"),
            ShinyScanner.enabled(), () -> ShinyScanner.show(activity));
        category(ui, body, group, I18n.t("autopanel_cat_battles"), recolor);
        task(ui, group, holder, recolor, "auto-raid.png", false, "Auto-Raid*", I18n.t("autopanel_about_auto_raid"),
            AutoRaid.running(), () -> AutoRaidDialog.show(activity));
        task(ui, group, holder, recolor, "auto-rocket.png", false, "Auto Rocket*", I18n.t("autopanel_about_auto_rocket"),
            AutoRocket.running(), () -> AutoRocketDialog.show(activity));
        task(ui, group, holder, recolor, "auto-max.png", false, "Auto Max*", I18n.t("autopanel_about_auto_max"),
            AutoMax.running(), () -> AutoMaxDialog.show(activity));
        task(ui, group, holder, recolor, "gym.png", false, "Auto Gym*", I18n.t("autopanel_about_auto_gym"),
            AutoGym.running(), () -> AutoGymDialog.show(activity));
        category(ui, body, group, I18n.t("autopanel_cat_exploring"), recolor);
        task(ui, group, holder, recolor, "auto-tour.png", false, "PokéStop Tour*", I18n.t("autopanel_about_pokestop_tour"),
            StampRally.running(), () -> StampRallyDialog.show(activity));
        category(ui, body, group, I18n.t("autopanel_cat_gyms_friends"), recolor);
        task(ui, group, holder, recolor, "auto-gym-feed.png", false, "Remote Gym Feeding", I18n.t("autopanel_about_remote_feed"),
            OneShotAutomation.remoteFeedRunning(), () -> showRemoteFeed(activity));
        task(ui, group, holder, recolor, "auto-gifts.png", false, "Send & Open Gifts", I18n.t("autopanel_about_gifts"),
            GiftBatchSettings.running(), () -> GiftBatchDialog.show(activity));
        task(ui, group, holder, recolor, "auto-friends.png", false, "Friends", I18n.t("autopanel_about_friends"),
            Friends.running(), () -> FriendsDialog.show(activity));
        task(ui, group, holder, recolor, "auto-trade.png", false, "Trade", I18n.t("autopanel_about_trade"),
            Trade.running(), () -> TradeDialog.show(activity));
        task(ui, group, holder, recolor, "auto-evolve.png", false, "Mass Evolve", I18n.t("autopanel_about_mass_evolve"),
            BatchEvolutionSettings.enabled(), () -> BatchEvolutionSettings.show(activity));
        task(ui, group, holder, recolor, "ic_tab_purify.png", false, "Mass Purify", I18n.t("autopanel_about_mass_purify"),
            BatchPurifySettings.enabled(), () -> BatchPurifySettings.show(activity));
        flush(ui, body, group);
        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog dialog = Theme.builder(ui).setTitle(I18n.t("page_automation")).setView(scroll)
            .setPositiveButton(I18n.t("close"), null).create();
        holder[0] = dialog;
        DialogLifecycle.bind(activity, dialog, null);
        dialog.setOnShowListener(d -> {
            Theme.style(body);
            for (Runnable r : recolor) r.run();  // after style(), which inks every label alike
            // Size the window before applying Acrylic. At creation Android can report MATCH_PARENT;
            // styling that first and narrowing it afterwards skips the floating-window blur setup.
            fitWidth(dialog, body);
            Theme.chrome(dialog);
            Theme.card(dialog);
        });
        dialog.show();
    }

    /** Narrows the window to two tiles as wide as the longest task name needs (never wider than the screen). */
    private static void fitWidth(AlertDialog dialog, LinearLayout body) {
        android.view.Window w = dialog.getWindow();
        if (w == null) return;
        Context c = dialog.getContext();
        float longest = 0;
        java.util.ArrayDeque<View> todo = new java.util.ArrayDeque<>(); todo.add(body);
        while (!todo.isEmpty()) {
            View v = todo.poll();
            if (v.getTag() instanceof TextView) {
                TextView t = (TextView) v.getTag();
                longest = Math.max(longest, android.text.Layout.getDesiredWidth(t.getText(), t.getPaint()));
            }
            if (v instanceof android.view.ViewGroup) for (int i = 0; i < ((android.view.ViewGroup) v).getChildCount(); i++) todo.add(((android.view.ViewGroup) v).getChildAt(i));
        }
        if (longest <= 0) return;
        // Tile: padding 8 + icon 36 + gap 8 + name + padding 6, plus a little slack; then the 6dp gap between
        // tiles, the body padding (16 a side) and the card's content inset (16 a side).
        int tile = Math.round(longest) + Theme.dp(c, 8 + 36 + 8 + 6 + 12);
        int want = 2 * tile + Theme.dp(c, 6 + 32 + 32);
        int screen = c.getResources().getDisplayMetrics().widthPixels - Theme.dp(c, 24);
        w.setLayout(Math.min(want, screen), w.getAttributes().height);
    }

    private static void category(Context ui, LinearLayout body, java.util.List<View> group, String label, java.util.List<Runnable> recolor) {
        flush(ui, body, group);
        TextView t = new TextView(ui); t.setText(label); t.setTextSize(13); t.setTypeface(Theme.medium());
        t.setPadding(Theme.dp(ui, 4), Theme.dp(ui, body.getChildCount() == 0 ? 4 : 16), 0, Theme.dp(ui, 6));
        body.addView(t); recolor.add(() -> t.setTextColor(Theme.accent()));
    }

    /** Lays out a category's tiles two to a row; an odd last tile keeps its half width. */
    private static void flush(Context ui, LinearLayout body, java.util.List<View> group) {
        int gap = Theme.dp(ui, 3);
        for (int i = 0; i < group.size(); i += 2) {
            LinearLayout row = new LinearLayout(ui); row.setOrientation(LinearLayout.HORIZONTAL);
            for (int j = i; j < i + 2; j++) {
                View cell = j < group.size() ? group.get(j) : new View(ui);
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1f);
                lp.leftMargin = j == i ? 0 : gap; lp.rightMargin = j == i ? gap : 0;
                row.addView(cell, lp);
            }
            LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            params.bottomMargin = Theme.dp(ui, 6); body.addView(row, params);
        }
        group.clear();
    }

    /** One task tile: icon, name, and a status line while it runs or is blocked; tapping opens its dialog. */
    private static void task(Context ui, java.util.List<View> group, AlertDialog[] holder, java.util.List<Runnable> recolor, String icon, boolean tint,
                             String label, String about, boolean running, Runnable open) {
        // A trailing * marks a task that walks or teleports: it is shown switched off while Location spoofing is off.
        final boolean travel = label.endsWith("*"); final String name = travel ? label.substring(0, label.length() - 1) : label;
        final boolean off = travel && !running && !Control.desiredEnabled();
        LinearLayout row = new LinearLayout(ui); row.setOrientation(LinearLayout.HORIZONTAL); row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(Theme.dp(ui, 60)); row.setPadding(Theme.dp(ui, 8), Theme.dp(ui, 8), Theme.dp(ui, 6), Theme.dp(ui, 8));
        row.setClickable(true); row.setFocusable(true);
        LinearLayout tile = new LinearLayout(ui); tile.setGravity(Gravity.CENTER);
        ImageView image = new ImageView(ui); image.setScaleType(ImageView.ScaleType.FIT_CENTER);
        Bitmap bitmap = null;
        try (java.io.InputStream in = PgAssets.open(ui, "pgrazor/map-icons/" + icon)) { bitmap = BitmapFactory.decodeStream(in); }
        catch (Exception missing) { }
        if (bitmap != null) {
            image.setImageBitmap(bitmap); tile.addView(image, new LinearLayout.LayoutParams(Theme.dp(ui, 28), Theme.dp(ui, 28)));
            if (tint) recolor.add(() -> image.setColorFilter(Theme.accent(), PorterDuff.Mode.SRC_IN));  // white art: theme accent
        } else {
            MenuIcon glyph = new MenuIcon(ui, MenuIcon.AUTOMATION); glyph.accent = true;
            tile.addView(glyph, new LinearLayout.LayoutParams(Theme.dp(ui, 20), Theme.dp(ui, 20)));
        }
        row.addView(tile, new LinearLayout.LayoutParams(Theme.dp(ui, 36), Theme.dp(ui, 36)));
        LinearLayout texts = new LinearLayout(ui); texts.setOrientation(LinearLayout.VERTICAL); texts.setPadding(Theme.dp(ui, 8), 0, 0, 0);
        String display = taskTitle(name);
        CharSequence heading = NewFeatures.matches(name) ? NewFeatures.withChip(display) : display;
        TextView title = new TextView(ui); title.setText(heading); title.setTextSize(14); title.setTypeface(Theme.medium()); title.setMaxLines(2); texts.addView(title);
        TextView line = new TextView(ui); line.setText(I18n.t(running ? "autopanel_running" : "autopanel_needs_spoofing")); line.setTextSize(11); line.setMaxLines(1);
        line.setEllipsize(android.text.TextUtils.TruncateAt.END); line.setVisibility(running || off ? View.VISIBLE : View.GONE); texts.addView(line);
        row.setContentDescription(display + ". " + about);
        row.addView(texts, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        row.setTag(title);  // fitWidth() sizes the window to the longest name
        group.add(row);
        recolor.add(() -> {
            row.setBackground(SettingsUi.ripple(SettingsUi.cardBackground(ui)));
            tile.setBackground(SettingsUi.rounded(ui, Theme.accentSoft(), 10));
            line.setTextColor(running ? Theme.accent() : Theme.muted());
        });
        if (off) { row.setAlpha(0.45f); row.setOnClickListener(v -> Toast.makeText(ui, I18n.t("qm_needs_spoofing"), Toast.LENGTH_SHORT).show()); return; }
        row.setOnClickListener(v -> { if (holder[0] != null) holder[0].dismiss(); open.run(); });
    }

    /** The task's display name for its stable English identifier. */
    private static String taskTitle(String label) {
        switch (label) {
            case "EZ Button Dailies": return I18n.t("task_ez_dailies");
            case "Shiny Sniper": return I18n.t("task_shiny_sniper");
            case "Shiny Scanner": return I18n.t("autopanel_task_shiny_scanner");
            case "Auto-Raid": return I18n.t("task_auto_raid");
            case "Auto Rocket": return I18n.t("task_auto_rocket");
            case "Auto Max": return I18n.t("task_auto_max");
            case "Auto Gym": return I18n.t("task_auto_gym");
            case "PokéStop Tour": return I18n.t("task_pokestop_tour");
            case "Remote Gym Feeding": return I18n.t("remote_gym_feeding");
            case "Send & Open Gifts": return I18n.t("task_send_open_gifts");
            case "Friends": return I18n.t("task_friends");
            case "Trade": return I18n.t("task_trade");
            case "Mass Evolve": return I18n.t("mass_evolve");
            case "Mass Purify": return I18n.t("mass_purify");
            default: return label;
        }
    }

    /** The status overlay's tap: the dialog of the automation it is showing, else this panel. */
    public static void showRunning(Activity activity) {
        MultiAccount.Kind multi = MultiAccount.overlayVisible() ? MultiAccount.kind() : null;
        if (multi == MultiAccount.Kind.RAID) AutoRaidDialog.show(activity);
        else if (multi == MultiAccount.Kind.GYM) AutoGymDialog.show(activity);
        else if (multi == MultiAccount.Kind.ROCKET) AutoRocketDialog.show(activity);
        else if (multi == MultiAccount.Kind.MAX) AutoMaxDialog.show(activity);
        else if (multi == MultiAccount.Kind.DAILIES) EzDailiesDialog.show(activity);
        else if (Trade.overlayVisible()) TradeDialog.show(activity);
        else if (EzDailies.running()) EzDailiesDialog.show(activity);
        else if (AutoRaid.running()) AutoRaidDialog.show(activity);
        else if (AutoRocket.running()) AutoRocketDialog.show(activity);
        else if (AutoMax.running()) AutoMaxDialog.show(activity);
        else if (AutoGym.running()) AutoGymDialog.show(activity);
        else if (StampRally.running()) StampRallyDialog.show(activity);
        else if (BatchPurifySettings.enabled()) BatchPurifySettings.show(activity);
        else if (OneShotAutomation.remoteFeedRunning()) showRemoteFeed(activity);
        else if (OneShotAutomation.overlayVisible()) showIncense(activity);  // a session, or the hold after one
        else show(activity);
    }

    // While the incense is being started the walk isn't running yet: show the step's own progress.
    private static String incenseStatus() {
        return EzDailies.running() && !OneShotAutomation.incenseRunning() ? EzDailies.status() : OneShotAutomation.incenseStatus();
    }

    public static void showIncense(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); body.setPadding(pad, pad, pad, pad);
        TextView description = new TextView(ui);
        description.setText(I18n.t("autopanel_incense_description"));
        body.addView(description);
        CheckBox birdAuto = new CheckBox(ui); birdAuto.setText(I18n.t("autopanel_incense_bird_auto")); birdAuto.setChecked(Control.incenseBirdAuto());
        birdAuto.setOnCheckedChangeListener((button, on) -> Control.setIncenseBirdAuto(on)); body.addView(birdAuto);
        TextView birdHelp = new TextView(ui); birdHelp.setText(I18n.t("autopanel_incense_bird_help")); body.addView(birdHelp);
        TextView headingLabel = new TextView(ui); headingLabel.setText(I18n.t("autopanel_heading_label")); body.addView(headingLabel);
        EditText headingInput = new EditText(ui); headingInput.setSingleLine(true);
        headingInput.setInputType(InputType.TYPE_CLASS_NUMBER); headingInput.setText(defaultHeading());
        body.addView(headingInput);
        TextView status = new TextView(ui); status.setText(incenseStatus()); body.addView(status);
        Button start = new Button(ui); start.setAllCaps(false); start.setText(I18n.t("autopanel_start_session")); body.addView(start);
        Button stop = new Button(ui); stop.setAllCaps(false); stop.setText(I18n.t("autopanel_stop_session")); body.addView(stop);
        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog dialog = Theme.builder(ui).setTitle(I18n.t("autopanel_incense_title")).setView(scroll)
            .setPositiveButton(I18n.t("close"), null).create();
        Handler handler = new Handler(Looper.getMainLooper());
        Runnable update = () -> {
            boolean running = OneShotAutomation.incenseRunning() || EzDailies.running();
            SettingsUi.enabled(headingInput, !running);
            SettingsUi.enabled(birdAuto, !running);
            start.setEnabled(!running); stop.setEnabled(running||OneShotAutomation.idleBlocked());
            status.setText(incenseStatus());
        };
        Runnable refresh = new Runnable() { public void run() { if (dialog.isShowing()) { update.run(); handler.postDelayed(this, 1000); } } };
        start.setOnClickListener(v -> {
            int heading;
            try { heading = parseHeading(headingInput.getText().toString()); }
            catch (IllegalArgumentException invalid) { headingInput.setError(invalid.getMessage()); return; }
            // Starts the incense, or picks up the one running, and walks for the time it has left (EZ Dailies' step).
            try { EzDailies.startIncense(heading); }
            catch (IllegalArgumentException | IllegalStateException refused) { toast(activity, refused.getMessage()); }
            update.run();
        });
        stop.setOnClickListener(v -> { EzDailies.stop(); OneShotAutomation.stopIncense(); update.run(); });
        DialogLifecycle.bind(activity, dialog, () -> handler.removeCallbacks(refresh));
        dialog.setOnShowListener(d -> {
            Theme.style(body); Theme.chrome(dialog);
            Theme.card(dialog);
            handler.post(refresh);
        });
        dialog.show();
    }

    /** Remote Gym Feeding: one batch across currently defended gyms, using surplus berries. */
    public static void showRemoteFeed(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); body.setPadding(pad, pad, pad, pad);
        TextView description = new TextView(ui);
        description.setText(I18n.t("autopanel_remotefeed_description"));
        body.addView(description);
        EditText nanab = numberField(ui, "0");
        TextView nanabLabel = new TextView(ui); nanabLabel.setText(I18n.t("autopanel_nanab_reserve")); body.addView(nanabLabel); body.addView(nanab);
        EditText razz = numberField(ui, "20");
        TextView razzLabel = new TextView(ui); razzLabel.setText(I18n.t("autopanel_razz_reserve")); body.addView(razzLabel); body.addView(razz);
        CheckBox pinap = new CheckBox(ui); pinap.setText(I18n.t("autopanel_pinap_feed")); pinap.setChecked(false); body.addView(pinap);
        EditText pinapReserve = numberField(ui, "50");
        TextView pinapLabel = new TextView(ui); pinapLabel.setText(I18n.t("autopanel_pinap_reserve")); body.addView(pinapLabel); body.addView(pinapReserve);
        TextView status = new TextView(ui); status.setText(OneShotAutomation.remoteFeedStatus()); body.addView(status);
        Button start = new Button(ui); start.setAllCaps(false); start.setText(I18n.t("autopanel_start_feed")); body.addView(start);
        Button stop = new Button(ui); stop.setAllCaps(false); stop.setText(I18n.t("autopanel_stop_feed")); body.addView(stop);
        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog dialog = Theme.builder(ui).setTitle(I18n.t("remote_gym_feeding")).setView(scroll)
            .setPositiveButton(I18n.t("close"), null).create();
        Handler handler = new Handler(Looper.getMainLooper());
        Runnable update = () -> {
            boolean running = OneShotAutomation.remoteFeedRunning();
            SettingsUi.enabled(nanab, !running); SettingsUi.enabled(razz, !running); pinap.setEnabled(!running);
            SettingsUi.enabled(pinapReserve, !running && pinap.isChecked());
            start.setEnabled(!running); stop.setEnabled(running);
            status.setText(OneShotAutomation.remoteFeedStatus());
        };
        Runnable refresh = new Runnable() { public void run() { if (dialog.isShowing()) { update.run(); handler.postDelayed(this, 1000); } } };
        pinap.setOnCheckedChangeListener((v, on) -> update.run());
        start.setOnClickListener(v -> {
            int nanabReserve, razzReserve;
            try { nanabReserve = parseReserve(nanab.getText().toString()); }
            catch (IllegalArgumentException invalid) { nanab.setError(invalid.getMessage()); return; }
            try { razzReserve = parseReserve(razz.getText().toString()); }
            catch (IllegalArgumentException invalid) { razz.setError(invalid.getMessage()); return; }
            boolean feedPinap = pinap.isChecked();
            int pinapReserveValue;
            if (feedPinap) {
                try { pinapReserveValue = parseReserve(pinapReserve.getText().toString()); }
                catch (IllegalArgumentException invalid) { pinapReserve.setError(invalid.getMessage()); return; }
            } else {
                pinapReserveValue = reserveOr(pinapReserve.getText().toString(), 50);
            }
            try { OneShotAutomation.startRemoteFeed(nanabReserve, razzReserve, feedPinap, pinapReserveValue); }
            catch (IllegalArgumentException | IllegalStateException refused) { toast(activity, refused.getMessage()); }
            update.run();
        });
        stop.setOnClickListener(v -> { OneShotAutomation.stopRemoteFeed(); update.run(); });
        DialogLifecycle.bind(activity, dialog, () -> handler.removeCallbacks(refresh));
        dialog.setOnShowListener(d -> {
            Theme.style(body); Theme.chrome(dialog);
            Theme.card(dialog);
            handler.post(refresh);
        });
        dialog.show();
    }

    private static EditText numberField(Context ui, String initial) {
        EditText field = new EditText(ui); field.setSingleLine(true);
        field.setInputType(InputType.TYPE_CLASS_NUMBER); field.setText(initial); return field;
    }

    /** The current engine bearing is the sensible default, falling back to due north if non-finite. */
    private static String defaultHeading() {
        double bearing = Control.engine.bearing;
        if (!Double.isFinite(bearing)) return "0";
        int heading = (((int) Math.round(bearing)) % 360 + 360) % 360;
        return String.valueOf(heading);
    }

    private static int parseHeading(String value) {
        try { int n = Integer.parseInt(value.trim()); if (n >= 0 && n <= 359) return n; }
        catch (NumberFormatException ignored) {}
        throw new IllegalArgumentException(I18n.t("autopanel_heading_error"));
    }

    private static int parseReserve(String value) {
        try { int n = Integer.parseInt(value.trim()); if (n >= 0 && n <= 1000) return n; }
        catch (NumberFormatException ignored) {}
        throw new IllegalArgumentException(I18n.t("autopanel_reserve_error"));
    }

    private static int reserveOr(String value, int fallback) {
        try { int n = Integer.parseInt(value.trim()); if (n >= 0 && n <= 1000) return n; }
        catch (NumberFormatException ignored) {}
        return fallback;
    }

    private static void toast(Activity activity, String message) {
        Toast.makeText(activity, message == null || message.isEmpty() ? I18n.t("autopanel_could_not_start") : message, Toast.LENGTH_SHORT).show();
    }
}
