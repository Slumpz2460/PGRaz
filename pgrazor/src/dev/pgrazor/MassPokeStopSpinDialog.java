package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.graphics.drawable.ColorDrawable;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

/** Radius scanner and paced batch spinner for PokéStops currently loaded on the map. */
final class MassPokeStopSpinDialog {
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private MassPokeStopSpinDialog() {}

    static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = MapTheme.wrap(activity);
        LinearLayout body = new LinearLayout(ui);
        body.setOrientation(LinearLayout.VERTICAL);
        int pad = MapTheme.dp(ui, 16);
        body.setPadding(pad, pad, pad, pad);
        body.setBackgroundColor(SettingsUi.bg());

        TextView help = new TextView(ui);
        help.setText("Scans PokéStops already loaded on the map. Only stops within spin range are eligible; stops on cooldown, out of range, or blocked by a full bag are skipped. It never teleports.");
        body.addView(help);
        EditText radius = field(ui, "Scan radius (25–5000 m)", MassPokeStopSpinSettings.radiusM());
        EditText delay = field(ui, "Delay between stops (250–10000 ms)", MassPokeStopSpinSettings.delayMs());
        EditText cap = field(ui, "Maximum successful spins (0 = no cap)", MassPokeStopSpinSettings.maxSpins());
        body.addView(label(ui, "Radius"));
        body.addView(radius);
        body.addView(label(ui, "Step delay"));
        body.addView(delay);
        body.addView(label(ui, "Spin cap"));
        body.addView(cap);

        TextView status = new TextView(ui);
        status.setPadding(0, pad / 2, 0, pad / 2);
        body.addView(status);
        Button preview = button(ui, "Preview batch");
        Button start = button(ui, "Start batch");
        Button stop = button(ui, "Stop");
        body.addView(preview);
        body.addView(start);
        body.addView(stop);
        ScrollView scroll = new ScrollView(ui);
        scroll.addView(body);
        AlertDialog dialog = new AlertDialog.Builder(ui).setTitle("Mass PokéStop Spin").setView(scroll)
            .setPositiveButton("Done", null).create();

        Runnable update = () -> {
            status.setText(MassPokeStopSpinSettings.status());
            boolean running = MassPokeStopSpinSettings.running();
            SettingsUi.enabled(radius, !running);
            SettingsUi.enabled(delay, !running);
            SettingsUi.enabled(cap, !running);
            preview.setEnabled(!running);
            start.setEnabled(!running && Control.canEnable());
            stop.setEnabled(running);
        };
        preview.setOnClickListener(v -> {
            try {
                saveFields(radius, delay, cap);
                MassPokeStopSpinSettings.preview();
            } catch (IllegalArgumentException invalid) {
                toast(activity, invalid.getMessage());
            }
            update.run();
        });
        start.setOnClickListener(v -> {
            try {
                saveFields(radius, delay, cap);
                if (!MassPokeStopSpinSettings.start()) {
                    toast(activity, "Stop other automations and enable Location spoofing first.");
                }
            } catch (IllegalArgumentException invalid) {
                toast(activity, invalid.getMessage());
            }
            update.run();
        });
        stop.setOnClickListener(v -> {
            MassPokeStopSpinSettings.stop();
            update.run();
        });

        Runnable refresh = new Runnable() {
            @Override public void run() {
                if (!dialog.isShowing()) return;
                update.run();
                MAIN.postDelayed(this, 1000);
            }
        };
        DialogLifecycle.bind(activity, dialog, () -> MAIN.removeCallbacks(refresh));
        dialog.setOnShowListener(d -> {
            MapTheme.style(body);
            MapTheme.styleButtons(dialog);
            dialog.getWindow().setBackgroundDrawable(new ColorDrawable(SettingsUi.bg()));
            MAIN.post(refresh);
        });
        update.run();
        dialog.show();
    }

    private static EditText field(Context context, String hint, int value) {
        EditText input = new EditText(context);
        input.setSingleLine(true);
        input.setHint(hint);
        input.setInputType(InputType.TYPE_CLASS_NUMBER);
        input.setText(Integer.toString(value));
        return input;
    }

    private static TextView label(Context context, String text) {
        TextView label = new TextView(context);
        label.setText(text);
        label.setTextSize(12);
        return label;
    }

    private static Button button(Context context, String text) {
        Button button = new Button(context);
        button.setAllCaps(false);
        button.setText(text);
        return button;
    }

    private static void saveFields(EditText radius, EditText delay, EditText cap) {
        int r = integer(radius), d = integer(delay), c = integer(cap);
        MassPokeStopSpinSettings.configure(r, d, c);
    }

    private static int integer(EditText input) {
        try { return Integer.parseInt(input.getText().toString().trim()); }
        catch (RuntimeException invalid) { throw new IllegalArgumentException("Enter valid whole-number settings."); }
    }

    private static void toast(Activity activity, String message) {
        Toast.makeText(activity, message, Toast.LENGTH_SHORT).show();
    }
}
