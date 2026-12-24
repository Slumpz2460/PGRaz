package dev.pgrazor;
import android.app.Activity;
import android.app.AlertDialog;
import android.os.Handler;
import android.os.Looper;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;
import java.util.Locale;

/**
 * Shared confirmation for every user teleport; no action runs before explicit confirmation, unless the
 * user turned on Skip teleport confirmation (in Settings, or with this dialog's "Don't show this again").
 * Then the teleport runs at once and a toast shows the cooldown it starts.
 */
public final class TeleportDialog {
    private TeleportDialog() {}
    public interface Action { boolean apply(double latitude,double longitude); }
    private static AlertDialog active;
    static String duration(long millis) {
        long seconds=(Math.max(0,millis)+999)/1000;
        return String.format(Locale.US,"%dh %02dm %02ds",seconds/3600,(seconds/60)%60,seconds%60);
    }
    private static String warning(double lat,double lon) {
        return I18n.format("teleport_warning",lat,lon,duration(Cooldown.remainingAt(lat,lon)));
    }
    /** Returns the confirmation dialog, or null when none is shown (skipped, or the activity is closing). */
    public static AlertDialog confirm(Activity activity,double lat,double lon,Action teleport) {
        if(activity.isFinishing()||activity.isDestroyed())return null;
        if(!CooldownState.valid(lat,lon))throw new IllegalArgumentException(I18n.t("teleport_err_invalid_coords"));
        if(active!=null&&active.isShowing())return active;
        if(Control.skipTeleportConfirm()){
            final long cooldown=Cooldown.remainingAt(lat,lon);
            if(teleport.apply(lat,lon))cooldownToast(activity,cooldown);
            return null;
        }
        Handler main=new Handler(Looper.getMainLooper());
        android.content.Context ui=Theme.wrap(activity);
        LinearLayout body=new LinearLayout(ui);body.setOrientation(LinearLayout.VERTICAL);
        int pad=Theme.dp(ui,24);body.setPadding(pad,Theme.dp(ui,8),pad,0);
        TextView message=new TextView(ui);message.setText(warning(lat,lon));message.setTextSize(15);body.addView(message);
        CheckBox dontShow=new CheckBox(ui);dontShow.setText(I18n.t("teleport_dont_show"));body.addView(dontShow);
        AlertDialog dialog=Theme.builder(ui).setTitle(I18n.t("teleport_cooldown_title"))
            .setView(body).setNegativeButton(I18n.t("cancel"),null).setPositiveButton(I18n.t("worldmap_teleport"),null).create();
        Runnable refresh=new Runnable(){public void run(){if(dialog.isShowing()){message.setText(warning(lat,lon));main.postDelayed(this,1000);}}};
        active=dialog;
        DialogLifecycle.bind(activity,dialog,()->{main.removeCallbacksAndMessages(null);if(active==dialog)active=null;});
        dialog.setOnShowListener(d->{Theme.style(body);Theme.chrome(dialog);main.post(refresh);
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v->{
                if(!teleport.apply(lat,lon))return;
                // Only a teleport that went ahead turns the confirmation off; Cancel leaves it as it was.
                if(dontShow.isChecked()){
                    Control.setSkipTeleportConfirm(true);
                    Toast.makeText(activity,I18n.t("teleport_confirm_off"),Toast.LENGTH_LONG).show();
                }
                dialog.dismiss();
            });
        });dialog.show();return dialog;
    }
    private static void cooldownToast(Activity activity,long cooldown){
        if(cooldown<=0||activity.isFinishing()||activity.isDestroyed())return;
        Toast.makeText(activity,I18n.format("teleport_cooldown_toast",duration(cooldown)),Toast.LENGTH_SHORT).show();
    }
}
