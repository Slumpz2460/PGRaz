package dev.pgrazor;

import android.app.*;
import android.widget.*;
import android.view.Gravity;
import java.util.Locale;

/** Account chooser; authentication remains in the game's Google/PTC sign-in flow. */
final class AccountsDialog {
    static void show(Activity activity) {
        android.content.Context ui=Theme.wrap(activity);
        LinearLayout body=new LinearLayout(ui);body.setOrientation(1);int pad=Theme.dp(activity,16);body.setPadding(pad,pad,pad,pad);
        TextView status=new TextView(ui);status.setText(AccountProfiles.status());status.setTextSize(16);body.addView(status);
        TextView explanation=new TextView(ui);
        explanation.setText(I18n.t("accounts_explanation"));
        explanation.setPadding(0,pad/2,0,pad/2);body.addView(explanation);
        // Global settings: every account uses the main account's settings; each keeps its own for later.
        LinearLayout globalRow=new LinearLayout(ui);globalRow.setOrientation(0);globalRow.setGravity(Gravity.CENTER_VERTICAL);
        TextView globalLabel=new TextView(ui);globalLabel.setText(I18n.t("accounts_global"));globalLabel.setTextSize(16);globalRow.addView(globalLabel,new LinearLayout.LayoutParams(0,-2,1));
        Switch global=new Switch(ui);global.setContentDescription(I18n.t("accounts_global"));global.setChecked(AccountProfiles.globalSettings());globalRow.addView(global);body.addView(globalRow);
        TextView globalNote=new TextView(ui);globalNote.setText(I18n.t("accounts_global_note"));body.addView(globalNote);
        CheckBox syncLocation=new CheckBox(ui);syncLocation.setText(I18n.t("accounts_sync_location"));
        syncLocation.setContentDescription(I18n.t("accounts_sync_location"));syncLocation.setChecked(AccountProfiles.globalLocation());
        body.addView(syncLocation);
        TextView syncLocationNote=new TextView(ui);syncLocationNote.setText(I18n.t("accounts_sync_location_note"));
        syncLocationNote.setPadding(0,0,0,pad/2);body.addView(syncLocationNote);
        TextView orderNote=new TextView(ui);orderNote.setText(I18n.t("accounts_drag_note"));body.addView(orderNote);
        ScrollView scroll=new ScrollView(ui);LinearLayout rows=new LinearLayout(ui);rows.setOrientation(1);scroll.addView(rows);body.addView(scroll,new LinearLayout.LayoutParams(-1,0,1));
        AccountProfileStore store=AccountProfiles.store();
        java.util.ArrayList<Button> switches=new java.util.ArrayList<>();
        java.util.LinkedHashMap<String,TextView> labels=new java.util.LinkedHashMap<>();
        java.util.LinkedHashMap<String,TextView> detailsMap=new java.util.LinkedHashMap<>();
        java.util.LinkedHashMap<String,TextView> coordsMap=new java.util.LinkedHashMap<>();
        java.util.LinkedHashMap<String,String> names=new java.util.LinkedHashMap<>();
        java.util.IdentityHashMap<android.view.View,String> rowIds=new java.util.IdentityHashMap<>();
        Runnable marks=()->{for(java.util.Map.Entry<String,TextView> e:labels.entrySet())e.getValue().setText(title(e.getKey(),names.get(e.getKey())));
            for(java.util.Map.Entry<String,TextView> e:coordsMap.entrySet())bindCoords(store,e.getKey(),e.getValue());};
        DragReorder drag=new DragReorder(rows,()->{
            java.util.ArrayList<String> order=new java.util.ArrayList<>();
            for(int i=0;i<rows.getChildCount();i++){String id=rowIds.get(rows.getChildAt(i));if(id!=null)order.add(id);}
            AccountProfiles.reorder(order);});
        if(store!=null)for(AccountProfileStore.Profile profile:store.list()){
            LinearLayout row=new LinearLayout(ui);row.setOrientation(0);row.setGravity(Gravity.CENTER_VERTICAL);row.setPadding(0,pad/4,0,pad/4);
            rowIds.put(row,profile.id);
            DragReorder.Grip grip=new DragReorder.Grip(ui,profile.label);row.addView(grip,new LinearLayout.LayoutParams(Theme.dp(activity,36),Theme.dp(activity,48)));
            LinearLayout info=new LinearLayout(ui);info.setOrientation(1);row.addView(info,new LinearLayout.LayoutParams(0,-2,1));
            TextView label=new TextView(ui);label.setText(title(profile.id,profile.label));label.setTextSize(17);info.addView(label);
            labels.put(profile.id,label);names.put(profile.id,profile.label);
            TextView detail=new TextView(ui);bindDetail(profile,detail);info.addView(detail);detailsMap.put(profile.id,detail);
            TextView coords=new TextView(ui);bindCoords(store,profile.id,coords);info.addView(coords);coordsMap.put(profile.id,coords);
            Button change=new Button(ui);change.setText(I18n.t("switch"));row.addView(change);
            boolean current=profile.id.equals(AccountProfiles.currentId());
            change.setVisibility(current?android.view.View.INVISIBLE:android.view.View.VISIBLE);
            change.setEnabled(AccountProfiles.canSwitch()&&!current);
            if(!current)switches.add(change);
            change.setOnClickListener(v->confirm(activity,profile));
            Button more=new Button(ui);more.setText("⋯");more.setMinWidth(0);more.setMinimumWidth(0);more.setContentDescription(I18n.format("accounts_more",profile.label));
            row.addView(more,new LinearLayout.LayoutParams(Theme.dp(activity,52),-2));
            more.setOnClickListener(v->{
                java.util.ArrayList<String> options=new java.util.ArrayList<>();java.util.ArrayList<Runnable> actions=new java.util.ArrayList<>();
                options.add(I18n.t("accounts_rename"));actions.add(()->{EditText name=new EditText(ui);name.setSingleLine(true);name.setText(names.get(profile.id));Theme.show(Theme.builder(ui).setTitle(I18n.t("accounts_account_name")).setView(name).setNegativeButton(I18n.t("cancel"),null).setPositiveButton(I18n.t("save"),(d,w)->{String value=name.getText().toString();AccountProfiles.rename(profile.id,value,()->{names.put(profile.id,value);label.setText(title(profile.id,value));});}));});
                if(!profile.id.equals(AccountProfiles.mainId())&&AccountProfiles.canSwitch()){
                    options.add(I18n.t("accounts_make_main"));
                    actions.add(()->apply(activity,AccountProfiles.globalSettings(),AccountProfiles.globalLocation(),profile.id,names.get(profile.id),marks,null));
                }
                if(AccountProfiles.canDelete(profile.id)){
                    options.add(I18n.t("accounts_delete_option"));
                    actions.add(()->Theme.show(Theme.builder(ui).setTitle(I18n.format("accounts_delete_title",names.get(profile.id)))
                        .setMessage(I18n.t("accounts_delete_message")
                            +deleteSharedNote(profile.id,names.get(AccountProfiles.currentId())))
                        .setNegativeButton(I18n.t("cancel"),null).setPositiveButton(I18n.t("delete"),(d,w)->AccountProfiles.delete(activity,profile.id,()->{switches.remove(change);rows.removeView(row);rowIds.remove(row);labels.remove(profile.id);detailsMap.remove(profile.id);coordsMap.remove(profile.id);marks.run();}))));
                }
                choose(activity,names.get(profile.id),options.toArray(new String[0]),i->actions.get(i).run());
            });
            rows.addView(row);drag.grip(row,grip);
        }
        global.setOnCheckedChangeListener((v,checked)->{if(checked==AccountProfiles.globalSettings())return;
            String main=AccountProfiles.mainId();apply(activity,checked,AccountProfiles.globalLocation(),main,names.get(main),marks,()->global.setChecked(!checked));});
        syncLocation.setOnCheckedChangeListener((v,checked)->{if(checked==AccountProfiles.globalLocation())return;
            String main=AccountProfiles.mainId();apply(activity,AccountProfiles.globalSettings(),checked,main,names.get(main),marks,()->syncLocation.setChecked(!checked));});
        Button add=new Button(ui);add.setText(I18n.t("accounts_add"));add.setEnabled(AccountProfiles.canSwitch());body.addView(add);
        Button importCsv=new Button(ui);importCsv.setText(NewFeatures.label(I18n.t("accounts_import_csv")));importCsv.setEnabled(AccountProfiles.canSwitch());body.addView(importCsv);
        importCsv.setOnClickListener(v->{
            if(PtcImport.running()){PtcImport.stop();return;}
            CheckBox setup=new CheckBox(ui);setup.setText(NewFeatures.label(I18n.t("accounts_import_setup")));
            TextView note=new TextView(ui);note.setText(I18n.t("accounts_import_note"));
            LinearLayout options=new LinearLayout(ui);options.setOrientation(LinearLayout.VERTICAL);int optionPad=Theme.dp(ui,20);options.setPadding(optionPad,0,optionPad,0);options.addView(setup);options.addView(note);
            new AlertDialog.Builder(ui).setTitle(I18n.t("accounts_import_ptc")).setMessage(I18n.t("accounts_import_message"))
                .setView(options).setNegativeButton(I18n.t("cancel"),null).setPositiveButton(I18n.t("accounts_pick_file"),(d,w)->PtcImport.pick(activity,setup.isChecked())).show();
        });
        Button reset=new Button(ui);reset.setText(I18n.t("accounts_reset_signin"));body.addView(reset);
        reset.setOnClickListener(v->Theme.show(Theme.builder(ui).setTitle(I18n.t("accounts_reset_title"))
            .setMessage(I18n.t("accounts_reset_message"))
            .setNegativeButton(I18n.t("cancel"),null).setPositiveButton(I18n.t("reset"),(d,w)->AccountProfiles.resetSignIn())));
        add.setOnClickListener(v->{EditText label=new EditText(ui);label.setSingleLine(true);label.setHint(I18n.t("accounts_account_name"));Theme.show(Theme.builder(ui).setTitle(I18n.t("accounts_add")).setMessage(I18n.t("accounts_add_message")).setView(label).setNegativeButton(I18n.t("cancel"),null).setPositiveButton(I18n.t("continue"),(d,w)->{try{String name=label.getText().toString().trim();AccountProfiles.add(activity,name.isEmpty()?"New account":name);}catch(Exception error){Toast.makeText(activity,I18n.t("accounts_could_not_add"),Toast.LENGTH_SHORT).show();}}));});
        AlertDialog dialog=Theme.builder(ui).setTitle(I18n.t("accounts_title")).setView(body).setPositiveButton(I18n.t("close"),null).create();
        android.os.Handler handler=new android.os.Handler(android.os.Looper.getMainLooper());
        Runnable refresh=new Runnable(){public void run(){
            if(!dialog.isShowing())return;
            status.setText(PtcImport.running()?PtcImport.status():AccountProfiles.status());
            NewFeatures.setLabel(importCsv,PtcImport.running()?I18n.t("accounts_import_stop"):I18n.t("accounts_import_csv"));importCsv.setEnabled(PtcImport.running()||AccountProfiles.canSwitch());
            boolean enabled=AccountProfiles.canSwitch();add.setEnabled(enabled);global.setEnabled(enabled);syncLocation.setEnabled(enabled);
            reset.setEnabled(AccountProfiles.canResetSignIn());reset.setVisibility(enabled?android.view.View.GONE:android.view.View.VISIBLE);
            for(Button button:switches)button.setEnabled(enabled);
            if(store!=null)for(java.util.Map.Entry<String,TextView> entry:detailsMap.entrySet()){AccountProfileStore.Profile p=store.get(entry.getKey());if(p!=null)bindDetail(p,entry.getValue());}
            handler.postDelayed(this,500);
        }};
        dialog.setOnShowListener(d->{Theme.fullScreen(dialog);Theme.style(body);Theme.chrome(dialog);handler.post(refresh);});
        DialogLifecycle.bind(activity,dialog,()->handler.removeCallbacksAndMessages(null));dialog.show();
    }
    private static String title(String id,String label){
        return label+(id.equals(AccountProfiles.currentId())?I18n.t("accounts_current"):"")+(id.equals(AccountProfiles.mainId())?I18n.t("accounts_main"):"");
    }
    /** The in-game trainer name and level, once seen. */
    private static void bindDetail(AccountProfileStore.Profile profile,TextView detail){
        StringBuilder text=new StringBuilder();
        if(!profile.trainer.isEmpty())text.append(profile.trainer);
        if(profile.level>0)text.append(text.length()>0?" · ":"").append(I18n.format("accounts_level",profile.level));
        if(text.length()==0&&!profile.bound())text.append(I18n.t("accounts_not_signed_in"));
        String value=text.toString();
        if(!value.contentEquals(detail.getText()))detail.setText(value);
        detail.setVisibility(value.isEmpty()?android.view.View.GONE:android.view.View.VISIBLE);
    }
    private static void choose(Activity activity,String title,String[] options,java.util.function.IntConsumer pick){
        AlertDialog d=Theme.builder(Theme.wrap(activity)).setTitle(title).setNegativeButton(I18n.t("cancel"),null).create();
        ChoiceList.attach(d,options,pick);DialogLifecycle.bind(activity,d,null);
        d.setOnShowListener(x->{Theme.chrome(d);Theme.card(d);});
        d.show();
    }
    private static void bindCoords(AccountProfileStore store,String profileId,TextView coords){
        if(store==null){coords.setVisibility(android.view.View.GONE);return;}
        try{
            String owner=store.locationOwner(profileId);
            android.util.AtomicFile f=new android.util.AtomicFile(store.dataFile(owner,AccountProfiles.LOCATION_FILE));
            LocationState location=LocationState.decode(new String(f.readFully(),java.nio.charset.StandardCharsets.UTF_8));
            String suffix=AccountProfiles.globalLocation()&&!owner.equals(profileId)?I18n.t("accounts_synced"):"";
            coords.setText(String.format(Locale.US,"%.5f, %.5f%s",location.latitude,location.longitude,suffix));
            coords.setVisibility(android.view.View.VISIBLE);
        }catch(Exception ignored){coords.setVisibility(android.view.View.GONE);}
    }
    private static String deleteSharedNote(String profileId,String currentName){
        boolean settings=AccountProfiles.deleteTakesSettings(profileId),location=AccountProfiles.deleteTakesLocation(profileId);
        if(!settings&&!location)return "";
        String what=settings&&location?I18n.t("accounts_shared_both"):settings?I18n.t("accounts_shared_settings"):I18n.t("accounts_shared_location");
        String own=settings&&location?I18n.t("accounts_own_both"):settings?I18n.t("accounts_own_settings"):I18n.t("accounts_own_location");
        return "\n\n"+I18n.format("accounts_shared_becomes_current",currentName,what,own);
    }
    /** Saves the global-settings/location choice, asking first when it means restarting with other files. */
    private static void apply(Activity activity,boolean on,boolean syncLocation,String main,String mainName,Runnable saved,Runnable cancelled){
        boolean settingsChange=AccountProfiles.settingsOwnerChanges(on,main);
        boolean locationChange=AccountProfiles.locationOwnerChanges(syncLocation,main);
        if(!settingsChange&&!locationChange){AccountProfiles.setGlobalSettings(on,syncLocation,main,saved);return;}
        String title,message;
        if(settingsChange&&locationChange){
            title=I18n.t("accounts_restart_apply");
            boolean usingMain=on&&syncLocation;
            message=usingMain
                ?"The game restarts and this account uses "+mainName+"'s settings and spoofed location. This account's own settings and location are kept for when global options are off."
                :"The game restarts to load this account's updated settings and spoofed location.";
        }else if(settingsChange){
            title=I18n.t("accounts_restart_settings");
            message=on
                ?"The game restarts and this account uses "+mainName+"'s settings and GPX routes. Its own settings are kept for when global settings are off; its GPX routes join the shared list."
                :"The game restarts with this account's own settings.";
        }else{
            title=I18n.t("accounts_restart_location");
            message=syncLocation
                ?"The game restarts and this account uses "+mainName+"'s spoofed location. This account's own saved location is kept for when sync location is off."
                :"The game restarts with this account's own saved location.";
        }
        Theme.show(Theme.builder(Theme.wrap(activity)).setTitle(title).setMessage(message)
            .setNegativeButton(I18n.t("cancel"),(d,w)->{if(cancelled!=null)cancelled.run();})
            .setOnCancelListener(d->{if(cancelled!=null)cancelled.run();})
            .setPositiveButton(I18n.t("accounts_restart_button"),(d,w)->AccountProfiles.setGlobalSettings(on,syncLocation,main,saved)));
    }
    private static void confirm(Activity activity,AccountProfileStore.Profile profile){
        String detail=AccountProfiles.globalLocation()?I18n.t("accounts_switch_synced_message"):I18n.t("accounts_switch_message");
        Theme.show(Theme.builder(Theme.wrap(activity)).setTitle(I18n.format("accounts_switch_title",profile.label))
            .setMessage(detail)
            .setNegativeButton(I18n.t("cancel"),null).setPositiveButton(I18n.t("switch"),(d,w)->AccountProfiles.switchTo(activity,profile.id)));
    }
}
