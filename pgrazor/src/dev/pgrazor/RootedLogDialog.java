package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;

/**
 * PGRazor Root run log, shown as an in-game dialog on the game's own activity. The patched APK uses
 * {@link LogActivity}, a private activity it declares in its manifest; the untouched game APK has no
 * such entry, so the same run log is surfaced here with {@link Theme} styling instead.
 *
 * <p>Viewing mirrors {@link LogActivity}: it shows the last 64&nbsp;KiB of {@link Control#currentLog()}
 * and offers a Refresh. Export cannot use the Storage Access Framework (there is no activity-result
 * callback for a dialog hosted by the game), so a verified full copy is written to the game's
 * app-visible external files directory through {@link LogExport#copyToExternal}, with the saved path
 * reported back; this needs no new storage permission.
 */
final class RootedLogDialog {
    private static final long MAX_TAIL = 65536;

    private RootedLogDialog() {}

    static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = Theme.wrap(activity);
        int pad = Theme.dp(activity, 16);

        LinearLayout body = new LinearLayout(ui);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(pad, pad, pad, pad);

        TextView hint = new TextView(ui);
        hint.setTextSize(13);
        body.addView(hint);

        ScrollView scroll = new ScrollView(ui);
        TextView text = new TextView(ui);
        text.setTextIsSelectable(true);
        text.setTypeface(Typeface.MONOSPACE);
        text.setTextSize(12);
        text.setPadding(0, pad / 2, 0, pad / 2);
        scroll.addView(text);
        body.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));

        LinearLayout actions = new LinearLayout(ui);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        body.addView(actions);
        Button refresh = new Button(ui);
        refresh.setText(I18n.t("log_refresh_short"));
        actions.addView(refresh, new LinearLayout.LayoutParams(0, -2, 1));
        Button save = new Button(ui);
        save.setText(I18n.t("log_save_txt_short"));
        actions.addView(save, new LinearLayout.LayoutParams(0, -2, 1));
        Button bundle=new Button(ui);
        bundle.setText(I18n.t("log_save_zip"));
        body.addView(bundle);
        TextView details = new TextView(ui);
        details.setText(I18n.t("log_zip_detail"));
        body.addView(details);

        Runnable reload = () -> load(hint, text);
        refresh.setOnClickListener(v -> reload.run());

        AlertDialog dialog = Theme.builder(ui)
                .setTitle(I18n.t("log_title"))
                .setView(body)
                .setPositiveButton(I18n.t("close"), null)
                .create();

        // Export off the main thread; the copy re-reads and digests the whole file.
        Context app = activity.getApplicationContext();
        Handler handler = new Handler(Looper.getMainLooper());
        View.OnClickListener export = v -> {
            File file = Control.currentLog();
            if (file == null) { Toast.makeText(activity, I18n.t("log_no_log_to_save"), Toast.LENGTH_SHORT).show(); return; }
            save.setEnabled(false);
            bundle.setEnabled(false);
            boolean includeSettings=v==bundle;
            new Thread(() -> {
                try {
                    File saved = LogExport.copyToExternal(app, file,includeSettings);
                    handler.post(() -> {
                        if (dialog.isShowing()) {save.setEnabled(true);bundle.setEnabled(true);}
                        Toast.makeText(app, I18n.format("log_saved_to", saved.getAbsolutePath()), Toast.LENGTH_LONG).show();
                    });
                } catch (IOException | SecurityException error) {
                    handler.post(() -> {
                        if (dialog.isShowing()) {save.setEnabled(true);bundle.setEnabled(true);}
                        Toast.makeText(app, I18n.format("log_save_failed", error.getMessage()), Toast.LENGTH_LONG).show();
                    });
                }
            }, "pgrazor-log-export").start();
        };
        save.setOnClickListener(export);
        bundle.setOnClickListener(export);

        dialog.setOnShowListener(d -> {
            Theme.fullScreen(dialog);
            Theme.style(body);
            Theme.chrome(dialog);
            reload.run();
        });
        DialogLifecycle.bind(activity, dialog, null);
        dialog.show();
    }

    private static void load(TextView hint, TextView text) {
        File file = Control.currentLog();
        if (file == null) {
            hint.setText("");
            text.setText(I18n.t("log_no_file_yet"));
            return;
        }
        try (RandomAccessFile input = new RandomAccessFile(file, "r")) {
            long start = Math.max(0, input.length() - MAX_TAIL);
            input.seek(start);
            byte[] bytes = new byte[(int) (input.length() - start)];
            input.readFully(bytes);
            hint.setText((start > 0 ? I18n.t("log_tail_prefix") : "")
                    + I18n.t("log_rooted_hint"));
            text.setText(new String(bytes, StandardCharsets.UTF_8));
        } catch (IOException error) {
            hint.setText("");
            text.setText(I18n.format("log_read_failed", error.getMessage()));
        }
    }
}
