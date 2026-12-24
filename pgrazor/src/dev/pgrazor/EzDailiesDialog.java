package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.graphics.drawable.ColorDrawable;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

/**
 * "EZ Button Dailies": the daily tasks with a check box each and the last result under it, and one
 * Start button that runs the checked ones in turn ({@link EzDailies}). The choice is saved. Chrome
 * follows {@link Theme}; the visible dialog refreshes once a second through {@link DialogLifecycle}.
 */
public final class EzDailiesDialog {
    private EzDailiesDialog() {}

    private static final String[] ABOUT_KEYS = {
        "ezd_about_box", "ezd_about_gifts", "ezd_about_buddy", "ezd_about_mega", "ezd_about_raid",
        "ezd_about_stamp", "ezd_about_route", "ezd_about_leader", "ezd_about_incense",
    };
    private static String about(int ordinal) { return I18n.t(ABOUT_KEYS[Math.max(0, Math.min(ABOUT_KEYS.length - 1, ordinal))]); }

    public static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); body.setPadding(pad, pad, pad, pad);

        TextView description = new TextView(ui);
        description.setText(I18n.t("ezd_desc_run"));
        body.addView(description);

        EzDailies.Step[] steps = EzDailies.Step.values();
        CheckBox[] boxes = new CheckBox[steps.length];
        TextView[] lines = new TextView[steps.length];
        int saved = EzDailies.steps();
        CheckBox cycle = new CheckBox(ui), bird = new CheckBox(ui); Button tag = new Button(ui);
        for (EzDailies.Step step : EzDailies.ORDER) {
            CheckBox box = new CheckBox(ui); box.setText(step.title()); box.setChecked((saved & (1 << step.ordinal())) != 0);
            body.addView(box); boxes[step.ordinal()] = box;
            TextView line = new TextView(ui); line.setTextSize(12); line.setPadding(Theme.dp(ui, 32), 0, 0, Theme.dp(ui, 4));
            body.addView(line); lines[step.ordinal()] = line;
            if (step == EzDailies.Step.BUDDY) {
                // Buddy hearts for each tagged Pokémon in turn, swapped in without the swap screen.
                LinearLayout.LayoutParams indent = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
                indent.leftMargin = Theme.dp(ui, 32);
                cycle.setText(I18n.t("ezd_cycle_buddies")); cycle.setChecked(EzDailies.buddyCycle());
                cycle.setOnCheckedChangeListener((b, on) -> EzDailies.setBuddyCycle(on));
                body.addView(cycle, indent);
                tag.setAllCaps(false); tag.setText(I18n.format("ezd_buddy_tag", EzDailies.buddyTag()));
                tag.setOnClickListener(v -> editTag(activity, tag));
                body.addView(tag, new LinearLayout.LayoutParams(indent));
            }
            if (step == EzDailies.Step.INCENSE) {
                // Off: pause for a manual catch, then resume the remaining walk.
                LinearLayout.LayoutParams indent = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
                indent.leftMargin = Theme.dp(ui, 32);
                bird.setText(I18n.t("ezd_bird_auto")); bird.setChecked(Control.incenseBirdAuto());
                bird.setOnCheckedChangeListener((b, on) -> Control.setIncenseBirdAuto(on));
                body.addView(bird, indent);
            }
        }

        TextView status = new TextView(ui); status.setPadding(0, Theme.dp(ui, 8), 0, 0); body.addView(status);
        final MultiAccountUi multi = MultiAccountUi.add(activity, body, MultiAccount.Kind.DAILIES);
        Button start = new Button(ui); start.setAllCaps(false); start.setText(I18n.t("start")); body.addView(start);
        Button stop = new Button(ui); stop.setAllCaps(false); stop.setText(I18n.t("stop")); body.addView(stop);
        // Clears only PGRazor's local record of today's dailies; distinct from Stop, and never the game.
        Button reset = new Button(ui); reset.setAllCaps(false); reset.setText(I18n.t("ezd_reset_record")); body.addView(reset);

        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog dialog = Theme.builder(ui).setTitle(I18n.t("task_ez_dailies")).setView(scroll)
            .setPositiveButton(I18n.t("close"), null).create();
        Handler handler = new Handler(Looper.getMainLooper());
        Runnable update = () -> {
            boolean busy = EzDailies.running() || multi.running();
            multi.refresh(busy);
            for (EzDailies.Step step : steps) {
                SettingsUi.enabled(boxes[step.ordinal()], !busy);
                String result = EzDailies.result(step);
                lines[step.ordinal()].setText(result.isEmpty() ? about(step.ordinal()) : result);
            }
            SettingsUi.enabled(cycle, !busy); SettingsUi.enabled(tag, !busy && EzDailies.buddyCycle());
            SettingsUi.enabled(bird, !busy);
            start.setEnabled(!busy); stop.setEnabled(busy);
            reset.setEnabled(!busy && EzDailies.canResetProgress());
            status.setText(multi.status(EzDailies.status()));
        };
        Runnable refresh = new Runnable() {
            public void run() { if (dialog.isShowing()) { update.run(); handler.postDelayed(this, 1000); } }
        };
        start.setOnClickListener(v -> {
            int mask = 0;
            for (EzDailies.Step step : steps) if (boxes[step.ordinal()].isChecked()) mask |= 1 << step.ordinal();
            final int steps0 = mask;
            try {
                if ((mask & EzDailies.ALL) == 0) throw new IllegalArgumentException(I18n.t("ezd_choose_one"));
                multi.start(MultiAccount.dailies(mask), () -> EzDailies.start(steps0));
            }
            catch (IllegalArgumentException | IllegalStateException refused) { toast(activity, refused.getMessage()); }
            update.run();
        });
        stop.setOnClickListener(v -> { multi.stop(EzDailies::stop); update.run(); });
        reset.setOnClickListener(v -> confirmReset(activity, update));
        DialogLifecycle.bind(activity, dialog, () -> handler.removeCallbacks(refresh));
        dialog.setOnShowListener(d -> {
            Theme.style(body); Theme.chrome(dialog);
            Theme.card(dialog);
            handler.post(refresh);
        });
        dialog.show();
    }

    /** Confirms a local-only reset, making clear it does not touch the game's own daily state. */
    private static void confirmReset(Activity activity, Runnable update) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = Theme.wrap(activity);
        AlertDialog d = new AlertDialog.Builder(ui).setTitle(I18n.t("ezd_reset_record"))
            .setMessage(I18n.t("ezd_reset_message"))
            .setPositiveButton(I18n.t("reset"), (x, w) -> { EzDailies.resetProgress(); update.run(); })
            .setNegativeButton(I18n.t("cancel"), null).create();
        DialogLifecycle.bind(activity, d, null);
        d.setOnShowListener(x -> { Theme.chrome(d); Theme.card(d); });
        d.show();
    }

    /** Asks for the buddy tag; a refused one keeps the dialog open and says why. */
    private static void editTag(Activity activity, Button row) {
        Context ui = Theme.wrap(activity);
        EditText edit = new EditText(ui); edit.setSingleLine(true); edit.setText("#" + EzDailies.buddyTag());
        edit.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS); edit.setSelection(edit.length());
        AlertDialog d = Theme.builder(ui).setTitle(I18n.t("ezd_buddy_tag_title")).setView(edit)
            .setPositiveButton(I18n.t("save"), null).setNegativeButton(I18n.t("cancel"), null).create();
        DialogLifecycle.bind(activity, d, null);
        d.setOnShowListener(x -> {
            Theme.style(edit); Theme.chrome(d);
            Theme.card(d);
            d.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(w -> {
                try { EzDailies.setBuddyTag(edit.getText().toString()); row.setText(I18n.format("ezd_buddy_tag", EzDailies.buddyTag())); d.dismiss(); }
                catch (IllegalArgumentException refused) { edit.setError(refused.getMessage()); }
            });
        });
        d.show();
    }

    private static void toast(Activity activity, String message) {
        Toast.makeText(activity, message == null || message.isEmpty() ? I18n.t("ezd_could_not_start") : message, Toast.LENGTH_SHORT).show();
    }
}
