package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.SystemClock;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import java.text.DateFormat;
import java.util.Date;
import java.util.Locale;

final class GymItineraryDialog {
    private static final String SCOPE="gym-itinerary-v1";
    private static final long REMINDER_POLL_MS=30_000L;
    private static long nextPoll;

    private static SharedPreferences prefs(Activity a){return AccountProfiles.preferences(a,SCOPE);}
    private static GymItinerary load(SharedPreferences p){
        try{return GymItinerary.saved(p.getString("entries",""));}
        catch(IllegalArgumentException bad){return new GymItinerary();}
    }

    static void show(Activity a){
        Context ui=Theme.wrap(a);
        LinearLayout body=new LinearLayout(ui);body.setOrientation(LinearLayout.VERTICAL);
        int pad=Theme.dp(ui,16);body.setPadding(pad,pad,pad,pad);
        SharedPreferences p=prefs(a);
        TextView info=new TextView(ui);
        int radius=AutoGym.preferences().radiusM;
        info.setText(I18n.t("gymit_hint_line"));body.addView(info);
        CheckBox limit=new CheckBox(ui);limit.setText(I18n.format("gymit_within_radius",radius>=1000?I18n.format("autodlg_km",radius/1000):I18n.format("autodlg_m",radius)));
        limit.setChecked(true);body.addView(limit);
        EditText paste=new EditText(ui);paste.setHint("lat,lon,name");paste.setMinLines(2);paste.setMaxLines(6);
        body.addView(paste);
        Button importButton=button(body,I18n.t("gymit_review_paste"));
        TextView report=new TextView(ui);body.addView(report);
        LinearLayout rows=new LinearLayout(ui);rows.setOrientation(LinearLayout.VERTICAL);body.addView(rows);
        Runnable render=()->{
            rows.removeAllViews();
            GymItinerary list=load(p);
            long due=p.getLong("due",0);
            if(due>0){
                int next=p.getInt("next",-1);
                if(next>=0&&next<list.entries.size()){
                    Button reminder=button(rows,I18n.format("gymit_next",list.entries.get(next).label())+(due>System.currentTimeMillis()?" · "+DateFormat.getDateTimeInstance().format(new Date(due)):I18n.t("gymit_due")));
                    reminder.setOnClickListener(v->review(a,list,next));
                }
            }
            for(int i=0;i<list.entries.size();i++){
                final int index=i;
                GymItinerary.Entry entry=list.entries.get(i);
                Button gym=button(rows,entry.label());gym.setOnClickListener(v->review(a,list,index));
            }
            Theme.style(rows);
        };
        importButton.setOnClickListener(v->{
            if(limit.isChecked()&&!Control.locationKnown()){report.setText(I18n.t("gymit_waiting_location"));return;}
            if(paste.length()>GymItinerary.MAX_CHARS){report.setText(I18n.format("gymit_list_exceeds",GymItinerary.MAX_CHARS));return;}
            double lat=Control.currentLatitude(),lon=Control.currentLongitude();
            try{
                GymItinerary parsed=GymItinerary.parse(paste.getText().toString(),lat,lon,limit.isChecked()?radius:0);
                String summary=I18n.format("gymit_accepted_rejected",parsed.entries.size(),parsed.rejected.size());
                if(!parsed.rejected.isEmpty())summary+="\n"+String.join("\n",parsed.rejected);
                report.setText(summary);
                if(parsed.entries.isEmpty())return;
                AlertDialog confirm=Theme.builder(ui).setTitle(I18n.t("gymit_use_list_title"))
                    .setMessage(I18n.format("gymit_replace_note",summary))
                    .setNegativeButton(I18n.t("cancel"),null).setPositiveButton(I18n.t("gymit_save_list"),(d,w)->{
                        p.edit().clear().putString("entries",parsed.encode()).apply();
                        paste.setText("");render.run();
                    }).create();
                display(a,confirm);
            }catch(IllegalArgumentException e){report.setText(e.getMessage());}
        });
        button(body,I18n.t("gymit_clear_list")).setOnClickListener(v->display(a,Theme.builder(ui)
            .setTitle(I18n.t("gymit_clear_title")).setNegativeButton(I18n.t("cancel"),null)
            .setPositiveButton(I18n.t("autodlg_clear"),(dialog,w)->{p.edit().clear().apply();render.run();}).create()));
        render.run();
        ScrollView scroll=new ScrollView(ui);scroll.addView(body);Theme.style(body);
        AlertDialog dialog=Theme.builder(ui).setTitle(I18n.t("autodlg_gym_list")).setView(scroll).setPositiveButton(I18n.t("autodlg_done"),null).create();
        SharedPreferences.OnSharedPreferenceChangeListener changes=(prefs,key)->{
            if("due".equals(key)||"entries".equals(key))render.run();
        };
        p.registerOnSharedPreferenceChangeListener(changes);
        DialogLifecycle.bind(a,dialog,()->p.unregisterOnSharedPreferenceChangeListener(changes));
        dialog.setOnShowListener(d->{Theme.chrome(dialog);Theme.card(dialog);});dialog.show();
    }

    private static void review(Activity a,GymItinerary list,int index){
        if(!Control.locationKnown()){toast(a,I18n.t("gymit_waiting_location"));return;}
        GymItinerary.Entry e=list.entries.get(index);
        double distance=e.metersFrom(Control.currentLatitude(),Control.currentLongitude());
        long seconds=(Cooldown.remainingAt(e.lat,e.lon)+999)/1000;
        String description=I18n.format("gymit_review_desc",
            e.coordinates(),distance,seconds/3600,seconds/60%60,seconds%60);
        if(list.next(index)!=null)description+=I18n.t("gymit_next_reminder_8h");
        AlertDialog dialog=Theme.builder(Theme.wrap(a)).setTitle(e.label()).setMessage(description)
            .setNeutralButton(I18n.t("cancel"),null).setNegativeButton(I18n.t("map_tap_walk"),(d,w)->travel(a,list,index,true))
            .setPositiveButton(I18n.t("map_tap_teleport"),(d,w)->travel(a,list,index,false)).create();
        display(a,dialog);
    }

    private static void travel(Activity a,GymItinerary list,int index,boolean walk){
        if(!Control.locationKnown()||!Control.travelReady()){toast(a,I18n.t("gymit_wait_readiness"));return;}
        if(Control.engine.walking||Control.gameRoutesRunning()||Control.automationPlanning()||AutoGym.running()
            ||AutoRaid.running()||AutoRocket.running()||AutoMax.running()||StampRally.running()||EzDailies.running()
            ||OneShotAutomation.enabled()||ShundoSniper.active()||Trade.running()){
            toast(a,I18n.t("gymit_finish_first"));return;
        }
        SharedPreferences p=prefs(a);
        if(!list.encode().equals(GymItinerary.stored(p.getString("entries","")))){toast(a,I18n.t("gymit_list_changed"));return;}
        GymItinerary.Entry e=list.entries.get(index);
        try{
            if(walk)Control.walkTo(e.lat,e.lon);else Control.teleport(e.lat,e.lon);
            SharedPreferences.Editor edit=p.edit().remove("shown");
            if(list.next(index)==null)edit.remove("due").remove("next");
            else edit.putLong("due",System.currentTimeMillis()+GymItinerary.FOLLOW_UP_MS).putInt("next",index+1);
            edit.apply();
            toast(a,I18n.format(walk?"gymit_walking_to":"gymit_teleported_to",e.label()));
        }catch(IllegalArgumentException ex){toast(a,ex.getMessage());}
    }

    /** Pad's foreground heartbeat also delivers overdue reminders after a process restart. */
    static void checkReminder(Activity a){
        long elapsed=SystemClock.elapsedRealtime();
        if(elapsed<nextPoll||!a.hasWindowFocus()||a.isFinishing()||a.isDestroyed())return;
        nextPoll=elapsed+REMINDER_POLL_MS;
        SharedPreferences p=prefs(a);
        long due=p.getLong("due",0);
        if(p.getBoolean("shown",false)||due<=0||System.currentTimeMillis()<due)return;
        GymItinerary list=load(p);int next=p.getInt("next",-1);
        if(next<0||next>=list.entries.size())return;
        p.edit().putBoolean("shown",true).apply();
        toast(a,I18n.format("gymit_next_toast",list.entries.get(next).label()));
    }

    private static Button button(LinearLayout parent,String label){
        Button b=new Button(parent.getContext());b.setAllCaps(false);b.setText(label);parent.addView(b);return b;
    }
    private static void display(Activity a,AlertDialog dialog){
        DialogLifecycle.bind(a,dialog,null);dialog.setOnShowListener(d->{Theme.chrome(dialog);Theme.card(dialog);});dialog.show();
    }
    private static void toast(Activity a,String message){Toast.makeText(a,message,Toast.LENGTH_LONG).show();}
}
