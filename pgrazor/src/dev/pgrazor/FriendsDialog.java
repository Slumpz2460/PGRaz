package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.graphics.drawable.ColorDrawable;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.Gravity;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import java.util.ArrayList;
import java.util.List;

/**
 * Friends: share your friend code with the PGRazor pool, add friends from the pool or from pasted friend codes,
 * accept incoming requests, and prune inactive friends after a review. Drives {@link Friends}; refreshes once a
 * second while visible.
 */
public final class FriendsDialog {
    private FriendsDialog() {}

    public static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); body.setPadding(pad, pad, pad, pad);

        heading(ui, body, I18n.t("friends_your_code"));
        TextView discord = text(ui, body, "");
        Button signIn = button(ui, body, I18n.t("friends_sign_in_discord"));
        CheckBox share = new CheckBox(ui); share.setText(I18n.t("friends_share_code")); body.addView(share);
        TextView shareStatus = text(ui, body, "");

        heading(ui, body, I18n.t("friends_pool_heading"));
        Button pool = button(ui, body, I18n.t("friends_add_from_pool"));

        heading(ui, body, I18n.t("friends_add_by_code"));
        EditText codes = new EditText(ui);
        codes.setHint(I18n.t("friends_paste_codes"));
        codes.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        codes.setMinLines(3); codes.setMaxLines(6); codes.setGravity(Gravity.TOP | Gravity.START);
        body.addView(codes);
        Button add = button(ui, body, I18n.t("friends_add"));

        heading(ui, body, I18n.t("friends_requests"));
        CheckBox accept = new CheckBox(ui); accept.setText(I18n.t("friends_auto_accept")); body.addView(accept);

        heading(ui, body, I18n.t("friends_prune"));
        Button inactive = button(ui, body, "");
        Button level = button(ui, body, "");
        text(ui, body, I18n.t("friends_keeps_lucky"));
        Button scan = button(ui, body, I18n.t("friends_scan_friends"));
        Button review = button(ui, body, "");

        TextView status = text(ui, body, "");
        Button stop = button(ui, body, I18n.t("stop"));

        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog dialog = Theme.builder(ui).setTitle(I18n.t("friends_title")).setView(scroll).setPositiveButton(I18n.t("close"), null).create();
        Handler handler = new Handler(Looper.getMainLooper());
        boolean[] updating = {false};
        Runnable update = () -> {
            updating[0] = true;
            boolean signedIn = SniperAccess.signedIn(activity), busy = Friends.running();
            discord.setText(signedIn ? I18n.t("friends_discord_signed_in") : SniperAccess.linking() ? I18n.t("friends_discord_waiting") : I18n.t("friends_discord_not_signed"));
            signIn.setVisibility(signedIn ? android.view.View.GONE : android.view.View.VISIBLE);
            signIn.setEnabled(!SniperAccess.linking());
            share.setChecked(Friends.shareEnabled());
            SettingsUi.enabled(share, signedIn || Friends.shareEnabled());
            shareStatus.setText(Friends.shareStatus());
            pool.setEnabled(signedIn && Friends.codeShared() && !busy);
            add.setEnabled(!busy);
            inactive.setText(I18n.format("friends_inactive_label", inactiveLabel(Friends.pruneInactive())));
            level.setText(I18n.format("friends_level_label", levelLabel(Friends.pruneBelow())));
            inactive.setEnabled(!busy); level.setEnabled(!busy); scan.setEnabled(!busy);
            int n = Friends.scanned() ? Friends.candidates().size() : -1;
            review.setVisibility(n < 0 ? android.view.View.GONE : android.view.View.VISIBLE);
            review.setText(I18n.format("friends_review", Math.max(0, n)));
            review.setEnabled(!busy && n > 0);
            accept.setChecked(Friends.autoAcceptEnabled());
            stop.setEnabled(busy && !Friends.stopPending());
            status.setText(Friends.status());
            updating[0] = false;
        };
        signIn.setOnClickListener(v -> { SniperAccess.signIn(activity); update.run(); });
        share.setOnCheckedChangeListener((b, on) -> {
            if (updating[0]) return;
            try { Friends.setShare(on); } catch (IllegalStateException refused) { toast(activity, refused.getMessage()); }
            update.run();
        });
        accept.setOnCheckedChangeListener((b, on) -> { if (!updating[0]) { Friends.setAutoAccept(on); update.run(); } });
        pool.setOnClickListener(v -> {
            try { Friends.startPool(); } catch (IllegalArgumentException | IllegalStateException refused) { toast(activity, refused.getMessage()); }
            update.run();
        });
        add.setOnClickListener(v -> {
            try { int n = Friends.startCodes(codes.getText().toString()); codes.setText(""); toast(activity, n == 1 ? I18n.format("friends_adding_one", n) : I18n.format("friends_adding_many", n)); }
            catch (IllegalArgumentException | IllegalStateException refused) { toast(activity, refused.getMessage()); }
            update.run();
        });
        stop.setOnClickListener(v -> { Friends.stop(); update.run(); });
        inactive.setOnClickListener(v -> pick(activity, I18n.t("friends_inactive_title"), Friends.INACTIVE_CHOICES, FriendsDialog::inactiveLabel,
            d -> { Friends.setPrune(d, Friends.pruneBelow()); update.run(); }));
        level.setOnClickListener(v -> pick(activity, I18n.t("friends_level_title"), Friends.BELOW_CHOICES, FriendsDialog::levelLabel,
            b -> { Friends.setPrune(Friends.pruneInactive(), b); update.run(); }));
        scan.setOnClickListener(v -> {
            try { Friends.startScan(); } catch (IllegalStateException refused) { toast(activity, refused.getMessage()); }
            update.run();
        });
        review.setOnClickListener(v -> review(activity, update));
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

    static String inactiveLabel(int days) { return days == 0 ? I18n.t("friends_any") : I18n.format("friends_days_plus", days); }
    static String levelLabel(int below) { return below == 0 ? I18n.t("friends_any") : I18n.format("friends_below", Friends.levelName(below)); }

    private static void pick(Activity activity, String title, int[] choices, java.util.function.IntFunction<String> label,
                             java.util.function.IntConsumer chosen) {
        Context ui = Theme.wrap(activity);
        AlertDialog d = Theme.builder(ui).setTitle(title).setNegativeButton(I18n.t("cancel"), null).create();
        String[] labels = new String[choices.length];
        for (int i = 0; i < choices.length; i++) labels[i] = label.apply(choices[i]);
        ChoiceList.attach(d, labels, i -> chosen.accept(choices[i]));
        DialogLifecycle.bind(activity, d, null);
        d.setOnShowListener(x -> { Theme.chrome(d); Theme.card(d); });
        d.show();
    }

    /** The friends the rules match, all ticked; Remove removes only the ticked ones. */
    private static void review(Activity activity, Runnable update) {
        List<Friends.Row> rows = Friends.candidates();
        if (rows.isEmpty()) return;
        Context ui = Theme.wrap(activity);
        LinearLayout list = new LinearLayout(ui); list.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); list.setPadding(pad, pad / 2, pad, pad / 2);
        List<CheckBox> boxes = new ArrayList<>();
        for (Friends.Row r : rows) {
            CheckBox box = new CheckBox(ui); box.setText(r.label()); box.setChecked(true);
            list.addView(box); boxes.add(box);
        }
        ScrollView scroll = new ScrollView(ui); scroll.addView(list);
        AlertDialog d = Theme.builder(ui).setTitle(I18n.t("friends_remove_title")).setView(scroll)
            .setNegativeButton(I18n.t("cancel"), null).setPositiveButton(I18n.t("friends_remove_button"), (x, w) -> {
                List<Friends.Row> chosen = new ArrayList<>();
                for (int i = 0; i < rows.size(); i++) if (boxes.get(i).isChecked()) chosen.add(rows.get(i));
                try { Friends.startRemove(chosen); } catch (IllegalArgumentException | IllegalStateException refused) { toast(activity, refused.getMessage()); }
                update.run();
            }).create();
        DialogLifecycle.bind(activity, d, null);
        d.setOnShowListener(x -> {
            Theme.style(list); Theme.chrome(d);
            Theme.card(d);
        });
        d.show();
    }

    private static void heading(Context ui, LinearLayout body, String label) {
        TextView t = new TextView(ui); t.setText(label); t.setTypeface(t.getTypeface(), android.graphics.Typeface.BOLD);
        t.setPadding(0, Theme.dp(ui, 12), 0, Theme.dp(ui, 4)); body.addView(t);
    }

    private static TextView text(Context ui, LinearLayout body, String value) {
        TextView t = new TextView(ui); t.setText(value); body.addView(t); return t;
    }

    private static Button button(Context ui, LinearLayout body, String label) {
        Button b = new Button(ui); b.setAllCaps(false); b.setText(label); body.addView(b); return b;
    }

    private static void toast(Activity activity, String message) {
        Toast.makeText(activity, message == null || message.isEmpty() ? I18n.t("friends_could_not_start") : message, Toast.LENGTH_SHORT).show();
    }
}
