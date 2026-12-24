package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.text.InputType;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.Properties;

/** Account settings are persisted by Control alongside its other properties. */
public final class GymAutomationSettings {
    private GymAutomationSettings() {}
    private static final GymAutomationPreferences preferences=new GymAutomationPreferences();
    private static final Object lock=new Object();
    private static volatile String status="",guardReason="",guardCode="",backendStatus="";
    public static void publish(String detail){try{backendStatus=new org.json.JSONObject(detail).optString("message",I18n.t("gymauto_waiting"));status=backendStatus;}catch(Exception ignored){}}
    public static String status(){return guardReason.isEmpty()?(status.isEmpty()?I18n.t("gymauto_status_off"):status):guardReason;}
    /** Short, stable label for Pad's status pill beneath the icon. */
    public static String overlayStatus(){
        stopForCooldown();
        if(!guardReason.isEmpty())return "cooldown".equals(guardCode)?I18n.t("gymauto_cooldown"):I18n.t("gymauto_choose_action");
        if(!preferences.running())return I18n.t("gymauto_off");
        String raw=status.toLowerCase(java.util.Locale.US);
        if(raw.contains("paused")||raw.contains("failure"))return I18n.t("gymauto_paused");
        if(raw.contains("lockout"))return I18n.t("gymauto_gym_locked");
        if(raw.contains("gym full"))return I18n.t("gymauto_gym_full");
        if(raw.contains("tag not found"))return I18n.t("gymauto_tag_not_found");
        if(raw.contains("feeding remote")||raw.contains("remote berry"))return I18n.t("gymauto_feeding_remote");
        if(raw.contains("no placement")||raw.contains("remote gyms"))return I18n.t("gymauto_waiting_gym");
        if(raw.contains("bag full")||raw.contains("item bag full"))return I18n.t("gymauto_bag_full");
        if(raw.contains("deploying"))return I18n.t("gymauto_deploying");
        if(raw.contains("deployed"))return I18n.t("gymauto_deployed");
        if(raw.contains("feeding"))return I18n.t("gymauto_feeding_berries");
        if(raw.contains("berry accepted"))return I18n.t("gymauto_berry_accepted");
        if(raw.contains("berry declined"))return I18n.t("gymauto_berry_declined");
        if(raw.contains("selecting"))return I18n.t("gymauto_selecting");
        if(raw.contains("reserve"))return I18n.t("gymauto_reserves");
        if(raw.contains("map readiness"))return I18n.t("gymauto_waiting_map");
        if(raw.contains("inventory update"))return I18n.t("gymauto_waiting_inventory");
        if(raw.contains("waiting")||raw.contains("nearby")||raw.contains("nearest")
            ||raw.contains("eligible"))return I18n.t("gymauto_waiting_gym");
        if(raw.contains("deployment declined"))return I18n.t("gymauto_deploy_declined");
        if(raw.contains("rejected")||raw.contains("declined"))return I18n.t("gymauto_action_declined");
        return I18n.t("gymauto_starting");
    }
    public static void init(Context context) {}
    public static void read(Properties p){synchronized(lock){preferences.read(p);guardReason="";guardCode="";backendStatus="";status="";}}
    public static void write(Properties p){preferences.write(p);}
    public static String config(){stopForCooldown();return preferences.config(SmartCatchSettings.gymSpinActive());}
    /** Defender placement for Auto Gym; the caller checks the cooldown. */
    public static String autoGymConfig(boolean deploy,boolean feed){return preferences.autoGymConfig(deploy,feed,SmartCatchSettings.gymSpinActive());}
    public static boolean enabled(){stopForCooldown();return (preferences.running()&&(preferences.deploy()||preferences.feed()))||SmartCatchSettings.gymSpinActive();}
    public static boolean running(){stopForCooldown();return preferences.running();}
    public static boolean feedEnabled(){stopForCooldown();return preferences.effectiveFeed();}
    public static boolean deployEnabled(){stopForCooldown();return preferences.effectiveDeploy();}
    public static boolean overlayEnabled(){return preferences.overlay();}
    /** Stop the whole run on cooldown while retaining its selected actions. */
    public static boolean stopForCooldown(){
        if(!preferences.running()||Cooldown.remaining()<=0)return false;
        boolean changed=false;
        synchronized(lock){
            if(preferences.stopForCooldown(true)){
                guardReason=I18n.t("gymauto_stopped_cooldown");guardCode="cooldown";
                changed=true;
            }
        }
        return changed;
    }
    /** Tap control for both selected actions; no automatic resume after cooldown. */
    public static boolean toggleRunning(){return setRunning(!running());}
    private static boolean setRunning(boolean on){
        if(on&&AutoRaid.running()){guardReason=I18n.format("gymauto_stop_before",I18n.t("task_auto_raid"));guardCode="busy";return false;}
        if(on&&AutoRocket.running()){guardReason=I18n.format("gymauto_stop_before",I18n.t("task_auto_rocket"));guardCode="busy";return false;}
        if(on&&AutoMax.running()){guardReason=I18n.format("gymauto_stop_before",I18n.t("task_auto_max"));guardCode="busy";return false;}
        if(on&&AutoGym.running()){guardReason=I18n.format("gymauto_stop_before",I18n.t("task_auto_gym"));guardCode="busy";return false;}
        if(on&&StampRally.running()){guardReason=I18n.format("gymauto_stop_before",I18n.t("task_pokestop_tour"));guardCode="busy";return false;}
        stopForCooldown();
        boolean cooldownActive=Cooldown.remaining()>0;
        synchronized(lock){
            if(!on){preferences.stop();status=I18n.t("gymauto_stopped");return false;}
            if(cooldownActive){
                guardReason=I18n.t("gymauto_off_cooldown");guardCode="cooldown";
                return false;
            }
            if(!preferences.start()){
                guardReason=I18n.t("gymauto_select_deploy_feed");guardCode="select";
                return false;
            }
            guardReason="";guardCode="";status=backendStatus.startsWith("Paused:")?backendStatus:I18n.t("gymauto_waiting_gym");return true;
        }
    }
    /** Auto Gym shares the defender choice: tagged Pokémon first, lowest CP only when this is on. */
    public static boolean fallback(){synchronized(lock){return preferences.fallback();}}
    public static void setFallback(boolean on){set("Fallback",on);}
    private static void set(String key,Object value){
        synchronized(lock){
            boolean wasRunning=preferences.running();preferences.set(key,String.valueOf(value));
            if(wasRunning&&!preferences.running())status=I18n.t("gymauto_stopped_select");
            if(("Deploy".equals(key)||"Feed".equals(key))
                &&(preferences.deploy()||preferences.feed())
                &&"select".equals(guardCode)){guardReason="";guardCode="";}
        }
        persist();
    }
    private static void persist(){Control.saveSettings();}
    public static void show(Activity activity){
        if(activity==null||activity.isFinishing()||activity.isDestroyed())return;
        Context ui=Theme.wrap(activity);
        LinearLayout body=new LinearLayout(ui);body.setOrientation(LinearLayout.VERTICAL);
        int pad=Theme.dp(ui,16);body.setPadding(pad,pad,pad,pad);
        TextView description=new TextView(ui);
        TextView progress=new TextView(ui);progress.setText(status());body.addView(progress);
        description.setText(I18n.t("gymauto_desc"));body.addView(description);
        CheckBox master=new CheckBox(ui);master.setText(I18n.t("gymauto_run_master"));body.addView(master);
        CheckBox deploy=new CheckBox(ui);deploy.setText(I18n.t("gymauto_deploy_switch"));deploy.setChecked(preferences.deploy());body.addView(deploy);

        CheckBox feed=new CheckBox(ui);feed.setText(I18n.t("gymauto_feed_switch"));feed.setChecked(preferences.feed());body.addView(feed);
        CheckBox remote=new CheckBox(ui);remote.setText(I18n.t("gymauto_remote_switch"));remote.setChecked(preferences.feedRemote());body.addView(remote);
        CheckBox overlay=new CheckBox(ui);overlay.setText(I18n.t("gymauto_overlay_switch"));overlay.setChecked(preferences.overlay());body.addView(overlay);

        TextView tag=tagButton(activity,body);
        CheckBox fallback=new CheckBox(ui);fallback.setText(I18n.t("autodlg_gym_fallback"));fallback.setChecked(preferences.fallback());body.addView(fallback);
        fallback.setOnCheckedChangeListener((v,on)->{set("Fallback",on);});
        LinearLayout reserves=new LinearLayout(ui);reserves.setOrientation(LinearLayout.VERTICAL);body.addView(reserves);
        input(activity,reserves,I18n.t("gymauto_nanab_reserve"),String.valueOf(preferences.nanabReserve()),value->{int n=bounded(value,1000);set("NanabReserve",n);});
        input(activity,reserves,I18n.t("gymauto_razz_reserve"),String.valueOf(preferences.razzReserve()),value->{int n=bounded(value,1000);set("RazzReserve",n);});
        final boolean[] refreshing={false};
        Runnable update=()->{
            refreshing[0]=true;master.setChecked(running());deploy.setChecked(preferences.deploy());
            feed.setChecked(preferences.feed());overlay.setChecked(preferences.overlay());
            remote.setChecked(preferences.feedRemote());SettingsUi.enabled(remote,preferences.feed());
            SettingsUi.enabled(tag,preferences.deploy());
            SettingsUi.enabled(fallback,preferences.deploy());SettingsUi.enabled(reserves,preferences.feed());
            progress.setText(status());refreshing[0]=false;
        };
        master.setOnCheckedChangeListener((v,on)->{if(!refreshing[0]){setRunning(on);update.run();}});
        deploy.setOnCheckedChangeListener((v,on)->{if(!refreshing[0]){set("Deploy",on);update.run();}});
        feed.setOnCheckedChangeListener((v,on)->{if(!refreshing[0]){set("Feed",on);update.run();}});
        remote.setOnCheckedChangeListener((v,on)->{if(!refreshing[0]){set("FeedRemote",on);update.run();}});
        overlay.setOnCheckedChangeListener((v,on)->{if(!refreshing[0]){set("Overlay",on);update.run();}});
        body.removeView(feed);body.addView(feed,body.indexOfChild(fallback)+1);
        body.removeView(remote);body.addView(remote,body.indexOfChild(feed)+1);
        body.removeView(overlay);body.addView(overlay,body.indexOfChild(remote)+1);
        update.run();
        ScrollView scroll=new ScrollView(ui);scroll.addView(body);
        AlertDialog dialog=Theme.builder(ui).setTitle(I18n.t("gymauto_title")).setView(scroll).setPositiveButton(I18n.t("autodlg_done"),null).create();
        android.os.Handler handler=new android.os.Handler(android.os.Looper.getMainLooper());
        Runnable refresh=new Runnable(){public void run(){if(dialog.isShowing()){update.run();handler.postDelayed(this,1000);}}};
        DialogLifecycle.bind(activity,dialog,()->handler.removeCallbacks(refresh));
        dialog.setOnShowListener(d->{Theme.style(body);Theme.chrome(dialog);Theme.card(dialog);handler.post(refresh);});dialog.show();
    }
    /** The row that shows and changes the defender tag; Auto Gym's dialog has it too. */
    static TextView tagButton(Activity activity,LinearLayout body){
        TextView row=button(body,I18n.format("gymauto_defender_tag",preferences.tag()));
        row.setOnClickListener(v->edit(activity,I18n.t("gymauto_defender_tag_title"),"#"+preferences.tag(),
            InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS,value->{
                set("Tag",GymAutomationPreferences.normalizedTag(value));row.setText(I18n.format("gymauto_defender_tag",preferences.tag()));
            }));
        return row;
    }
    private interface Value {void set(String value);}
    private static int bounded(String value,int max){
        try{int n=Integer.parseInt(value.trim());if(n>=0&&n<=max)return n;}catch(NumberFormatException ignored){}
        throw new IllegalArgumentException(I18n.format("gymauto_enter_number",max));
    }
    private static TextView button(LinearLayout body,String text){
        android.widget.Button b=new android.widget.Button(body.getContext());b.setText(text);b.setAllCaps(false);body.addView(b);return b;
    }
    private static void input(Activity a,LinearLayout body,String title,String initial,Value save){
        TextView button=button(body,title+": "+initial);final String[] current={initial};
        button.setOnClickListener(v->edit(a,title,current[0],InputType.TYPE_CLASS_NUMBER,value->{
            save.set(value);current[0]=value.trim();button.setText(title+": "+current[0]);
        }));
    }
    /** Asks for one value; a refused one keeps the dialog open and shows why. */
    private static void edit(Activity a,String title,String initial,int type,Value save){
            Context ui=Theme.wrap(a);EditText edit=new EditText(ui);edit.setSingleLine(true);edit.setText(initial);
            edit.setInputType(type);edit.setSelection(edit.length());
            AlertDialog d=Theme.builder(ui).setTitle(title).setView(edit).setPositiveButton(I18n.t("save"),null).setNegativeButton(I18n.t("cancel"),null).create();
            DialogLifecycle.bind(a,d,null);d.setOnShowListener(x->{Theme.style(edit);Theme.chrome(d);Theme.card(d);d.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(w->{
                try{save.set(edit.getText().toString());d.dismiss();}
                catch(IllegalArgumentException e){edit.setError(e.getMessage());}
            });});d.show();
    }
}
