package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.graphics.drawable.ColorDrawable;
import android.os.Handler;
import android.os.Looper;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

/**
 * One-shot "Send &amp; Open Gifts" dialog. Drives the coordinator-owned {@link GiftBatchSettings}
 * runtime: a single pass sends available gifts and then opens received gifts, with the native
 * coordinator handling each eligible friend once. Chrome follows {@link Theme}; polling and the
 * dialog stay scoped through {@link DialogLifecycle}, refreshing only the visible dialog once a second.
 */
public final class GiftBatchDialog {
    private GiftBatchDialog() {}

    public static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); body.setPadding(pad, pad, pad, pad);

        TextView description = new TextView(ui);
        description.setText(I18n.t("giftb_desc"));
        body.addView(description);

        CheckBox stickers = new CheckBox(ui);
        stickers.setText(I18n.t("giftb_stickers"));
        stickers.setChecked(Control.giftStickers());
        body.addView(stickers);
        TextView stickerCaption = new TextView(ui);
        stickerCaption.setText(I18n.t("giftb_sticker_caption"));
        body.addView(stickerCaption);

        CheckBox fullBag = new CheckBox(ui);
        fullBag.setText(I18n.t("giftb_full_bag"));
        fullBag.setChecked(GiftBatchSettings.fullBagDefault());
        body.addView(fullBag);
        TextView fullBagCaption = new TextView(ui);
        fullBagCaption.setText(I18n.t("giftb_full_bag_caption"));
        body.addView(fullBagCaption);

        CheckBox pin = new CheckBox(ui);
        pin.setText(I18n.t("giftb_pin"));
        pin.setChecked(GiftBatchSettings.pinPostcardsDefault());
        body.addView(pin);
        TextView pinCaption = new TextView(ui);
        pinCaption.setText(I18n.t("giftb_pin_caption"));
        body.addView(pinCaption);

        TextView status = new TextView(ui); status.setText(GiftBatchSettings.status()); body.addView(status);
        Button start = new Button(ui); start.setAllCaps(false); start.setText(I18n.t("start")); body.addView(start);
        Button stop = new Button(ui); stop.setAllCaps(false); stop.setText(I18n.t("stop")); body.addView(stop);

        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog dialog = Theme.builder(ui).setTitle(I18n.t("task_send_open_gifts")).setView(scroll)
            .setNegativeButton(I18n.t("close"), null).create();
        Handler handler = new Handler(Looper.getMainLooper());
        Runnable update = () -> {
            boolean busy = GiftBatchSettings.running();
            stickers.setChecked(Control.giftStickers());
            SettingsUi.enabled(stickers, !busy);
            SettingsUi.enabled(fullBag, !busy);
            SettingsUi.enabled(pin, !busy);
            start.setEnabled(!busy);
            stop.setEnabled(busy && !GiftBatchSettings.stopPending());
            status.setText(GiftBatchSettings.status());
        };
        stickers.setOnClickListener(v -> Control.setGiftStickers(stickers.isChecked()));
        fullBag.setOnCheckedChangeListener((b, checked) -> GiftBatchSettings.setChoices(checked, pin.isChecked()));
        pin.setOnCheckedChangeListener((b, checked) -> GiftBatchSettings.setChoices(fullBag.isChecked(), checked));
        Runnable refresh = new Runnable() {
            public void run() { if (dialog.isShowing()) { update.run(); handler.postDelayed(this, 1000); } }
        };
        start.setOnClickListener(v -> {
            try { GiftBatchSettings.start(fullBag.isChecked(), pin.isChecked()); }
            catch (IllegalArgumentException | IllegalStateException refused) { toast(activity, refused.getMessage()); }
            update.run();
        });
        stop.setOnClickListener(v -> { GiftBatchSettings.stop(); update.run(); });
        DialogLifecycle.bind(activity, dialog, () -> handler.removeCallbacks(refresh));
        dialog.setOnShowListener(d -> {
            // The quick menu's panel look (Feeds, Autowalk): centred title with a short rule, rounded card, pill buttons.
            Theme.applyPanelMinimumWidth(dialog);
            Theme.style(body); Theme.buttons(body); Theme.chrome(dialog);
            handler.post(refresh);
        });
        dialog.show();
    }

    private static void toast(Activity activity, String message) {
        Toast.makeText(activity, message == null || message.isEmpty() ? I18n.t("ezd_could_not_start") : message,
            Toast.LENGTH_SHORT).show();
    }
}
