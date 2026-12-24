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
 * "Auto Gym" dialog in Automation. Edits a detached {@link AutoGymPreferences} draft; every change is
 * saved through {@link AutoGym#configure}, and Start freezes it for the session. Settings are locked
 * while a session runs.
 */
public final class AutoGymDialog {
    private AutoGymDialog() {}

    public static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); body.setPadding(pad, pad, pad, pad);

        final AutoGymPreferences draft = AutoGym.preferences();

        TextView description = new TextView(ui);
        description.setText(I18n.t("autodlg_gym_desc"));
        body.addView(description);
        TextView status = new TextView(ui); body.addView(status);

        button(body,I18n.t("autodlg_gym_list")).setOnClickListener(v -> GymItineraryDialog.show(activity));
        final TextView area = button(body, "");
        final TextView travel = button(body, "");
        final TextView maxGyms = button(body, "");
        final CheckBox deploy = new CheckBox(ui);
        deploy.setText(I18n.t("autodlg_gym_deploy")); body.addView(deploy);
        final TextView tag = GymAutomationSettings.tagButton(activity, body);
        final CheckBox fallback = new CheckBox(ui);
        fallback.setText(I18n.t("autodlg_gym_fallback")); body.addView(fallback);
        final CheckBox feed = new CheckBox(ui);
        feed.setText(I18n.t("autodlg_gym_feed")); body.addView(feed);

        final MultiAccountUi multi = MultiAccountUi.add(activity, body, MultiAccount.Kind.GYM);
        final Button start = new Button(ui); start.setAllCaps(false); start.setText(I18n.t("start")); body.addView(start);
        final Button stop = new Button(ui); stop.setAllCaps(false); stop.setText(I18n.t("stop")); body.addView(stop);

        final boolean[] refreshing = {false};
        final View[] config = {area, travel, maxGyms, deploy, tag, fallback, feed};
        final Runnable update = () -> {
            refreshing[0] = true;
            boolean running = AutoGym.running() || multi.running();
            status.setText(multi.status(AutoGym.status()));
            multi.refresh(running);
            area.setText(I18n.format("autodlg_gym_area", radiusLabel(draft.radiusM)));
            travel.setText(I18n.format("autodlg_gym_travel", I18n.t(draft.walk ? "map_tap_walk" : "map_tap_teleport")));
            maxGyms.setText(I18n.format("autodlg_gym_max", draft.maxGyms == 0 ? I18n.t("autodlg_no_limit") : String.valueOf(draft.maxGyms)));
            deploy.setChecked(draft.deploy);
            fallback.setChecked(GymAutomationSettings.fallback());
            feed.setChecked(draft.feed);
            for (View v : config) SettingsUi.enabled(v, !running);
            if (!draft.deploy) { SettingsUi.enabled(tag, false); SettingsUi.enabled(fallback, false); }
            start.setEnabled(!running);
            stop.setEnabled(running);
            refreshing[0] = false;
        };

        area.setOnClickListener(v -> {
            final int[] choices = AutoGymPreferences.RADIUS_CHOICES_M;
            String[] labels = new String[choices.length];
            for (int i = 0; i < choices.length; i++)
                labels[i] = I18n.format("autodlg_gym_area_option", radiusLabel(choices[i]));
            choose(activity, I18n.t("autodlg_gym_area_title"), labels, i -> { draft.radiusM = choices[i]; apply(activity, draft, update); });
        });
        travel.setOnClickListener(v -> choose(activity, I18n.t("autodlg_gym_travel_title"), new String[]{
            I18n.t("autodlg_travel_walk_option"),
            I18n.t("autodlg_gym_teleport_option")
        }, i -> { draft.walk = i == 0; apply(activity, draft, update); }));
        maxGyms.setOnClickListener(v -> intInput(activity, draft, update, I18n.t("autodlg_gym_max_title"),
            AutoGymPreferences.MAX_GYMS_MIN, AutoGymPreferences.MAX_GYMS_MAX, draft.maxGyms, n -> draft.maxGyms = n));
        deploy.setOnCheckedChangeListener((v, on) -> { if (!refreshing[0]) { draft.deploy = on; apply(activity, draft, update); } });
        feed.setOnCheckedChangeListener((v, on) -> { if (!refreshing[0]) { draft.feed = on; apply(activity, draft, update); } });
        fallback.setOnCheckedChangeListener((v, on) -> { if (!refreshing[0]) { GymAutomationSettings.setFallback(on); update.run(); } });

        start.setOnClickListener(v -> {
            try { java.util.Properties settings = new java.util.Properties(); draft.write(settings); multi.start(settings, () -> AutoGym.start(draft)); }
            catch (IllegalArgumentException | IllegalStateException refused) { toast(activity, refused.getMessage()); }
            update.run();
        });
        stop.setOnClickListener(v -> { multi.stop(AutoGym::stop); update.run(); });

        update.run();
        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog dialog = Theme.builder(ui).setTitle(I18n.t("task_auto_gym")).setView(scroll)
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
    private static void apply(Activity activity, AutoGymPreferences draft, Runnable update) {
        try { AutoGym.configure(draft); }
        catch (IllegalArgumentException | IllegalStateException refused) {
            java.util.Properties saved = new java.util.Properties();
            AutoGym.preferences().write(saved); draft.read(saved);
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

    private interface IntSetter { void set(int value); }

    private static void intInput(Activity a, AutoGymPreferences draft, Runnable update, String title, int min, int max,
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

    private static String radiusLabel(int meters) {
        return meters >= 1000 ? I18n.format("autodlg_km", meters / 1000) : I18n.format("autodlg_m", meters);
    }

    private static TextView button(LinearLayout body, String text) {
        Button b = new Button(body.getContext()); b.setText(text); b.setAllCaps(false); body.addView(b); return b;
    }

    private static void toast(Activity activity, String message) {
        Toast.makeText(activity, message == null || message.isEmpty() ? I18n.t("autodlg_gym_update_failed") : message,
            Toast.LENGTH_SHORT).show();
    }
}
