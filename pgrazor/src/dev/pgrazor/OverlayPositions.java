package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;

/** Position recovery changes only the saved drag coordinates for this profile. */
final class OverlayPositions {
    private OverlayPositions(){}

    private static String title(String key){
        switch(key){
            case "automation":return I18n.t("ovlpos_title_automation");
            case "buddy-emotion":return I18n.t("ovlpos_title_buddy");
            case "catch-chance":return I18n.t("ovlpos_title_catch_chance");
            case "cooldown":return I18n.t("ovlpos_title_cooldown");
            case "encounters":return I18n.t("group_encounter_counter");
            case "game-routes":return I18n.t("ovlpos_title_routes");
            case "gym-feed":return I18n.t("ovlpos_title_gym_feed");
            case "local-time":return I18n.t("summary_local_time");
            case "nearby":return I18n.t("ovlpos_title_nearby");
            case "shiny":return I18n.t("ovlpos_title_shiny");
            case "shundo":return I18n.t("task_shiny_sniper");
            case "transfer":return I18n.t("ovlpos_title_transfer");
            case "vgp":return I18n.t("ovlpos_title_vgp");
            default:return key;
        }
    }

    static void show(Activity activity,OverlayDrag[] handles){
        if(activity.isFinishing()||activity.isDestroyed()||handles==null)return;
        Context ui=Theme.wrap(activity);
        int pad=Theme.dp(ui,16);
        LinearLayout panel=new LinearLayout(ui);panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(pad,pad,pad,pad);
        panel.addView(SettingsUi.title(ui,I18n.t("overlay_positions")));
        TextView about=SettingsUi.caption(ui,I18n.t("ovlpos_about"));
        about.setPadding(0,pad/2,0,pad);panel.addView(about);
        LinearLayout list=new LinearLayout(ui);list.setOrientation(LinearLayout.VERTICAL);
        ScrollView scroll=new ScrollView(ui);scroll.addView(list);
        panel.addView(scroll,new LinearLayout.LayoutParams(-1,0,1));
        LinearLayout actions=new LinearLayout(ui);panel.addView(actions);
        Button all=SettingsUi.button(ui,I18n.t("ovlpos_reset_all")),undo=SettingsUi.button(ui,I18n.t("worldmap_undo")),done=SettingsUi.button(ui,I18n.t("ovlpos_done"));
        for(Button button:new Button[]{all,undo,done}){
            button.setGravity(Gravity.CENTER);
            LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(0,-2,1);
            if(button!=done)lp.setMarginEnd(pad/3);
            actions.addView(button,lp);
        }
        ArrayDeque<Runnable> history=new ArrayDeque<>();
        class Rows {
            void update(){
                list.removeAllViews();
                for(OverlayDrag handle:handles){
                    if(!handle.hasSaved())continue;
                    String name=title(handle.key());
                    LinearLayout row=new LinearLayout(ui);row.setGravity(Gravity.CENTER_VERTICAL);
                    row.setPadding(0,pad/4,0,pad/4);
                    row.addView(SettingsUi.text(ui,name,15,Theme.ink()),new LinearLayout.LayoutParams(0,-2,1));
                    Button reset=SettingsUi.button(ui,I18n.t("reset"));
                    reset.setContentDescription(I18n.format("ovlpos_reset_desc",name));
                    reset.setOnClickListener(v->reset(handle));
                    row.addView(reset);list.addView(row);
                }
                boolean empty=list.getChildCount()==0;
                all.setEnabled(!empty);undo.setEnabled(!history.isEmpty());
                if(empty)list.addView(SettingsUi.caption(ui,I18n.t("ovlpos_empty")));
            }
            void reset(OverlayDrag... targets){
                List<Runnable> previous=new ArrayList<>();
                for(OverlayDrag target:targets){
                    Runnable restore=target.reset();
                    if(restore!=null)previous.add(restore);
                }
                if(!previous.isEmpty())history.addLast(()->{for(Runnable restore:previous)restore.run();});
                update();
            }
        }
        Rows rows=new Rows();
        AlertDialog dialog=new AlertDialog.Builder(ui).setView(panel).create();
        done.setOnClickListener(v->dialog.dismiss());
        all.setOnClickListener(v->rows.reset(handles));
        undo.setOnClickListener(v->{if(!history.isEmpty())history.removeLast().run();rows.update();});
        DialogLifecycle.bind(activity,dialog,history::clear);
        dialog.setOnShowListener(d->{Theme.fullScreen(dialog);Theme.style(panel);rows.update();});
        dialog.show();
    }
}
