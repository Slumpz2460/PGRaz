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
public final class SmartCatchSettings {
    private SmartCatchSettings() {}
    private static final SmartCatchPreferences preferences=new SmartCatchPreferences();
    private static final VgpTriggerPreferences triggers=new VgpTriggerPreferences();
    /** Auto on/off state: re-checked at most every CHECK_MS, and only while VGP is on with VGP+ and the trigger. */
    private static final Object TRIGGER_LOCK=new Object();
    private static final long CHECK_MS=2000, FRESH_MS=120_000;
    private static final VgpTriggerPreferences.HoldTracker holdTracker=new VgpTriggerPreferences.HoldTracker();
    private static long checkedAt,checkedStatsVersion=-1;
    private static String checkedKey="";
    // Listed slowest first; SPEED_VALUES holds the saved value of each name (3 and 4 were added after 0-2, 5 after that).
    private static String[] speedNames(){return new String[]{I18n.t("smart_speed_slowest"),I18n.t("smart_speed_slow"),I18n.t("smart_speed_normal"),I18n.t("smart_speed_fast"),I18n.t("smart_speed_fastest"),I18n.t("smart_speed_ludicrous")};}
    private static final int[] SPEED_VALUES={4,3,0,1,2,5};
    private static int speedIndex(int speed){for(int i=0;i<SPEED_VALUES.length;i++)if(SPEED_VALUES[i]==speed)return i;return 2;}
    private static final BerryPriorityPicker.Source BERRIES=new BerryPriorityPicker.Source("smart_standard_berry",
        new int[]{0,701,703,705,706,708},new String[]{"Off","Razz Berry","Nanab Berry","Pinap Berry","Golden Razz Berry","Silver Pinap Berry"},
        preferences::berries,BerryPriority::validVgpId,id->set("Berry",BerryPriority.select(preferences.berries(),id,BerryPriority::validVgpId)));
    public static void init(Context context) {}
    public static void read(Properties p){preferences.read(p);triggers.read(p);}
    public static void write(Properties p){preferences.write(p);triggers.write(p);}
    public static String config(){return preferences.config();}
    /** Gym-disc spinning follows VGP's actual run/cooldown gate, not catch availability. */
    public static boolean gymSpinActive(){return preferences.enabled()&&preferences.spinGyms()&&Control.vgpEnabled()&&(vgpHeldLanes()&VgpTriggerPreferences.LANE_SPIN)==0;}
    public static String normalizeSpecies(String value){return SmartCatchPreferences.normalizeSpecies(value);}
    static int speed(){return preferences.speed();}
    static boolean shinyOnly(){return preferences.shinyOnly();}
    static void setShinyOnly(boolean on){if(on!=preferences.shinyOnly())set("ShinyOnly",on);}
    static boolean backgroundOnly(){return preferences.backgroundOnly();}
    static boolean premiumIv(){return preferences.premiumIv();}
    static boolean premiumRare(){return preferences.premiumRare();}
    static int maxBall(){return preferences.maxBall();}
    static String candySpecies(){return preferences.candySpecies();}
    static void setCandySpecies(String value){set("CandySpecies",value);}
    static String catchSpecies(){return preferences.catchSpecies();}
    static void setCatchSpecies(String value){set("CatchSpecies",value);}
    /**
     * Whether any auto off trigger holds VGP off now. Until a recent Session stats reading exists (the
     * game reports its counters about every 10 s) VGP is held off too, so it never runs on a stale count.
     */
    static boolean vgpHeld(){
        if(!preferences.enabled()||!triggers.active()){
            synchronized(TRIGGER_LOCK){holdTracker.reset();checkedKey="";checkedAt=0;checkedStatsVersion=-1;}
            return false;
        }
        long now=android.os.SystemClock.elapsedRealtime();String key=triggers.key();long statsVersion=SessionStats.version();
        synchronized(TRIGGER_LOCK){
            if(key.equals(checkedKey)&&statsVersion==checkedStatsVersion&&checkedAt>0&&now-checkedAt>=0&&now-checkedAt<CHECK_MS)return holdTracker.isHeld();
        }
        long wall=System.currentTimeMillis();
        long[][] counts=new long[VgpTriggerPreferences.METRICS][VgpTriggerPreferences.WINDOWS];
        boolean[] fresh=new boolean[VgpTriggerPreferences.WINDOWS];
        for(int w=0;w<VgpTriggerPreferences.WINDOWS;w++){
            boolean anyInWindow=false;
            for(int m=0;m<VgpTriggerPreferences.METRICS;m++)if(triggers.metricEnabled(m,w)){anyInWindow=true;break;}
            if(!anyInWindow)continue;
            SessionStatsHistory.Change change=SessionStats.change(triggers.windowMs(w));
            fresh[w]=change!=null&&wall-change.updatedAt>=-FRESH_MS&&wall-change.updatedAt<=FRESH_MS;
            if(!fresh[w])continue;
            for(int m=0;m<VgpTriggerPreferences.METRICS;m++){
                if(triggers.metricEnabled(m,w))counts[m][w]=Math.round(change.get(triggers.counter(m)));
            }
        }
        String logged=null;boolean result;
        synchronized(TRIGGER_LOCK){
            int previous=holdTracker.lanes();
            result=holdTracker.evaluate(triggers,true,counts,fresh);
            if(holdTracker.lanes()!=previous){
                int hitM=holdTracker.triggeredMetric(),hitW=holdTracker.triggeredWindow();
                if(hitM>=0)logged="OFF: "+triggers.describe(hitM,hitW,holdTracker.triggeredCount())+" (off at "+triggers.off(hitM,hitW)+", on below "+triggers.on(hitM,hitW)+")";
                else if(!result&&!holdTracker.isStale())logged="ON: all enabled counts below threshold";
            }
            checkedKey=key;checkedAt=now;checkedStatsVersion=statsVersion;
        }
        if(logged!=null)Control.event("vgp-trigger",logged);
        return result;
    }
    /** The VGP+ lanes (vgpOptions bits 1 and 2) an auto off trigger holds now; 0 when none. */
    static int vgpHeldLanes(){if(!vgpHeld())return 0;synchronized(TRIGGER_LOCK){return holdTracker.lanes();}}
    /** The VGP status while the trigger holds it off, otherwise empty. */
    static String vgpHeldStatus(){synchronized(TRIGGER_LOCK){return holdTracker.status();}}
    /** As above, for the lanes the user has on (vgpOptions bits): "Spinning only: …" while the other lane runs. */
    static String vgpHeldStatus(int wanted){
        String status,reason;int lanes;
        synchronized(TRIGGER_LOCK){status=holdTracker.status();reason=holdTracker.reason();lanes=holdTracker.lanes();}
        int running=wanted&3&~lanes;
        if(status.isEmpty()||running==0)return status;
        return I18n.format(running==VgpTriggerPreferences.LANE_SPIN?"smart_spinning_only":"smart_catching_only",reason);
    }
    private static String formatCovered(long coveredMs){
        if(coveredMs>=SessionStatsHistory.DAY_MS)return I18n.format("smart_format_days",coveredMs/SessionStatsHistory.DAY_MS);
        if(coveredMs>=SessionStatsHistory.HOUR_MS)return I18n.format("smart_format_hours",coveredMs/SessionStatsHistory.HOUR_MS);
        return I18n.format("smart_format_minutes",Math.max(1,coveredMs/60_000L));
    }
    private static String triggerNow(){
        if(!triggers.anyMetricEnabled())return I18n.t("smart_now_none");
        StringBuilder sb=new StringBuilder(I18n.t("smart_now"));
        for(int m=0;m<VgpTriggerPreferences.METRICS;m++){
            for(int w=0;w<VgpTriggerPreferences.WINDOWS;w++){
                if(!triggers.metricEnabled(m,w))continue;
                SessionStatsHistory.Change change=SessionStats.change(triggers.windowMs(w));
                if(change==null){sb.append(I18n.format("smart_now_no_reading",VgpTriggerPreferences.metricLabel(m),VgpTriggerPreferences.windowLabel(w)));continue;}
                sb.append(" ").append(triggers.describe(m,w,Math.round(change.get(triggers.counter(m))))).append(".");
                if(change.coveredMs+120_000<triggers.windowMs(w)){
                    sb.append(I18n.format("smart_now_coverage",formatCovered(change.coveredMs)));
                }
            }
        }
        return sb.toString();
    }
    private static void setTrigger(String key,Object value){triggers.set(key,String.valueOf(value));synchronized(TRIGGER_LOCK){checkedAt=0;}persist();}
    private static void setTrigger(int metric,int window,String field,Object value){triggers.set(metric,window,field,String.valueOf(value));synchronized(TRIGGER_LOCK){checkedAt=0;}persist();}
    private static String count(String ids,String none){return ids.isEmpty()?none:I18n.format("smart_selected",ids.split(",").length);}
    private static void set(String key,Object value){preferences.set(key,String.valueOf(value));persist();}
    private static void persist(){Control.saveSettings();}
    public static Runnable populate(Activity activity,LinearLayout body){
        Context ui=body.getContext();
        LinearLayout options=new LinearLayout(ui);options.setOrientation(LinearLayout.VERTICAL);body.addView(options);
        TextView description=new TextView(ui);description.setText(I18n.t("smart_vgp_label"));options.addView(description);
        TextView standard=row(activity,options,I18n.t("smart_standard_ball"),new String[]{"Poké Ball","Great Ball","Ultra Ball"},preferences.ball()-1,index->{set("Ball",index+1);});
        // Issue: running out of the standard ball moved on to Ultra Balls. This caps it; Ultra rules below still apply.
        row(activity,options,I18n.t("smart_highest_ball"),new String[]{"Poké Ball","Great Ball","Ultra Ball"},preferences.maxBall()-1,index->{set("MaxBall",index+1);});
        TextView maxHelp=new TextView(ui);maxHelp.setText(I18n.t("smart_max_help"));options.addView(maxHelp);
        CheckBox auto=new CheckBox(ui);auto.setText(I18n.t("smart_ball_by_chance"));auto.setChecked(preferences.autoBall());options.addView(auto);
        TextView autoTarget=button(options,I18n.format("smart_chance_target",preferences.autoBallTarget()));
        TextView autoHelp=new TextView(ui);autoHelp.setText(I18n.t("smart_chance_help"));options.addView(autoHelp);
        autoTarget.setOnClickListener(v->{
            int[] targets=Control.AUTO_BALL_TARGETS;int next=targets[0];
            for(int i=0;i<targets.length;i++)if(targets[i]==preferences.autoBallTarget()){next=targets[(i+1)%targets.length];break;}
            set("AutoBallTarget",next);autoTarget.setText(I18n.format("smart_chance_target",next));});
        TextView berries=button(options,I18n.t("smart_standard_berry")+": "+BERRIES.summary());
        BerryPriorityPicker berryPicker=new BerryPriorityPicker(activity,()->berries.setText(I18n.t("smart_standard_berry")+": "+BERRIES.summary()),BERRIES);
        berries.setOnClickListener(v->berryPicker.show());
        TextView berriesHelp=new TextView(ui);berriesHelp.setText(I18n.t("smart_berry_help"));options.addView(berriesHelp);
        CheckBox special=new CheckBox(ui);special.setText(I18n.t("smart_shiny_rule"));special.setChecked(preferences.premium());options.addView(special);
        special.setOnCheckedChangeListener((v,on)->{set("Premium",on);});
        CheckBox highIv=new CheckBox(ui);highIv.setText(I18n.t("smart_high_iv_rule"));highIv.setChecked(preferences.premiumIv());options.addView(highIv);
        highIv.setOnCheckedChangeListener((v,on)->{set("PremiumIv",on);});
        CheckBox rare=new CheckBox(ui);rare.setText(I18n.t("smart_rare_rule"));rare.setChecked(preferences.premiumRare());options.addView(rare);
        rare.setOnCheckedChangeListener((v,on)->{set("PremiumRare",on);});
        input(activity,options,I18n.t("smart_high_cp"),String.valueOf(preferences.highCp()),value->{int n=bounded(value,10000);set("HighCp",n);},true);
        input(activity,options,I18n.t("smart_high_level"),String.valueOf(preferences.highLevel()),value->{int n=bounded(value,50);set("HighLevel",n);},true);
        String[] ratingNames={I18n.t("default_value"),I18n.t("throw_rating_nice"),I18n.t("throw_rating_great"),I18n.t("throw_rating_excellent")};
        TextView rating=row(activity,options,I18n.t("smart_throw_rating"),ratingNames,preferences.grade(),index->{set("Grade",index);});
        Runnable[] afterVariety={null};
        String[] varietyNames={I18n.t("off"),I18n.t("throw_variety_excellent_great"),I18n.t("throw_variety_excellent_great_nice"),I18n.t("throw_variety_all")};
        row(activity,options,I18n.t("smart_throw_variety"),varietyNames,preferences.variety(),index->{set("Variety",index);if(afterVariety[0]!=null)afterVariety[0].run();});
        TextView varietyHelp=new TextView(ui);varietyHelp.setText(I18n.t("smart_variety_help"));options.addView(varietyHelp);
        CheckBox curved=new CheckBox(ui);curved.setText(I18n.t("smart_curveball"));curved.setChecked(preferences.curve());options.addView(curved);
        curved.setOnCheckedChangeListener((v,on)->{set("Curve",on);});
        row(activity,options,I18n.t("smart_catch_speed"),speedNames(),speedIndex(preferences.speed()),index->{set("Speed",SPEED_VALUES[index]);});
        TextView speedHelp=new TextView(ui);speedHelp.setText(I18n.t("smart_speed_help"));options.addView(speedHelp);
        CheckBox gymSpin=new CheckBox(ui);gymSpin.setText(I18n.t("smart_gym_spin"));gymSpin.setChecked(preferences.spinGyms());options.addView(gymSpin);
        TextView gymSpinHelp=new TextView(ui);gymSpinHelp.setText(I18n.t("smart_gym_spin_help"));options.addView(gymSpinHelp);
        gymSpin.setOnCheckedChangeListener((v,on)->{if(on!=preferences.spinGyms())set("SpinGyms",on);});
        TextView candy=button(options,I18n.format("smart_candy_species_fmt",count(preferences.candySpecies(),I18n.t("smart_none"))));
        candy.setOnClickListener(v->SmartCatchSpeciesDialog.show(activity,()->candy.setText(I18n.format("smart_candy_species_fmt",count(preferences.candySpecies(),I18n.t("smart_none"))))));
        CheckBox shinyOnly=new CheckBox(ui);shinyOnly.setText(I18n.t("smart_catch_shinies"));shinyOnly.setChecked(preferences.shinyOnly());options.addView(shinyOnly);
        TextView shinyOnlyHelp=new TextView(ui);shinyOnlyHelp.setText(I18n.t("smart_shiny_only_help"));options.addView(shinyOnlyHelp);
        shinyOnly.setOnCheckedChangeListener((v,on)->{if(on!=preferences.shinyOnly())set("ShinyOnly",on);});
        CheckBox backgroundOnly=new CheckBox(ui);backgroundOnly.setText(I18n.t("smart_backgrounds"));backgroundOnly.setChecked(preferences.backgroundOnly());options.addView(backgroundOnly);
        TextView backgroundOnlyHelp=new TextView(ui);backgroundOnlyHelp.setText(I18n.t("smart_backgrounds_help"));options.addView(backgroundOnlyHelp);
        backgroundOnly.setOnCheckedChangeListener((v,on)->{if(on!=preferences.backgroundOnly())set("BackgroundOnly",on);});
        TextView only=button(options,I18n.format("smart_catch_only_fmt",count(preferences.catchSpecies(),I18n.t("smart_all_species_plain"))));
        TextView onlyHelp=new TextView(ui);onlyHelp.setText(I18n.t("smart_catch_only_help"));options.addView(onlyHelp);
        only.setOnClickListener(v->SmartCatchSpeciesDialog.showCatchOnly(activity,()->only.setText(I18n.format("smart_catch_only_fmt",count(preferences.catchSpecies(),I18n.t("smart_all_species_plain"))))));
        CheckBox trigger=new CheckBox(ui);trigger.setText(I18n.t("smart_triggers"));trigger.setChecked(triggers.enabled());options.addView(trigger);
        LinearLayout triggerOptions=new LinearLayout(ui);triggerOptions.setOrientation(LinearLayout.VERTICAL);options.addView(triggerOptions);
        TextView triggerHelp=new TextView(ui);triggerHelp.setText(I18n.t("smart_trigger_help"));triggerOptions.addView(triggerHelp);
        CheckBox[][] metricChecks=new CheckBox[VgpTriggerPreferences.METRICS][VgpTriggerPreferences.WINDOWS];
        TextView[][] offLimits=new TextView[VgpTriggerPreferences.METRICS][VgpTriggerPreferences.WINDOWS];
        TextView[][] onLimits=new TextView[VgpTriggerPreferences.METRICS][VgpTriggerPreferences.WINDOWS];
        Runnable showLimits=()->{
            for(int i=0;i<VgpTriggerPreferences.METRICS;i++)for(int w=0;w<VgpTriggerPreferences.WINDOWS;w++){
                String label=triggerLabel(i,w);
                String offText=I18n.format("smart_off_at_value",label,triggers.off(i,w));
                if(!offText.equals(offLimits[i][w].getText().toString()))offLimits[i][w].setText(offText);
                int onVal=triggers.on(i,w);
                String onText=onVal==0?I18n.format("smart_on_below_value",label,0)+" "+I18n.t("smart_on_stays_off"):I18n.format("smart_on_below_value",label,onVal);
                if(!onText.equals(onLimits[i][w].getText().toString()))onLimits[i][w].setText(onText);
            }
        };
        TextView triggerNow=new TextView(ui);
        for(int i=0;i<VgpTriggerPreferences.METRICS;i++){
            final int metric=i;
            for(int w=0;w<VgpTriggerPreferences.WINDOWS;w++){
                final int window=w;
                String label=triggerLabel(i,w);
                metricChecks[i][w]=new CheckBox(ui);metricChecks[i][w].setText(label);metricChecks[i][w].setChecked(triggers.metricEnabled(i,w));triggerOptions.addView(metricChecks[i][w]);
                offLimits[i][w]=number(activity,triggerOptions,I18n.format("smart_turn_off_at",label,VgpTriggerPreferences.MAX),()->triggers.off(metric,window),value->setTrigger(metric,window,"Off",value),showLimits);
                onLimits[i][w]=number(activity,triggerOptions,I18n.format("smart_turn_on_below",label),()->triggers.on(metric,window),value->setTrigger(metric,window,"On",value),showLimits);
            }
        }
        showLimits.run();
        triggerOptions.addView(triggerNow);
        final long[] lastNowAt={0},lastNowVersion={-1};
        final String[] lastNowKey={""},lastNowText={""};
        Runnable refresh=()->{
            trigger.setChecked(triggers.enabled());
            long nowMs=android.os.SystemClock.elapsedRealtime();long ver=SessionStats.version();String tKey=triggers.key();
            if(!tKey.equals(lastNowKey[0])||ver!=lastNowVersion[0]||nowMs-lastNowAt[0]>=1000||nowMs<lastNowAt[0]){
                lastNowKey[0]=tKey;lastNowVersion[0]=ver;lastNowAt[0]=nowMs;
                String nextNow=triggerNow();
                if(!nextNow.equals(lastNowText[0])){lastNowText[0]=nextNow;triggerNow.setText(nextNow);}
            }
            showLimits.run();gymSpin.setChecked(preferences.spinGyms());auto.setChecked(preferences.autoBall());
            for(int i=0;i<VgpTriggerPreferences.METRICS;i++)for(int w=0;w<VgpTriggerPreferences.WINDOWS;w++)metricChecks[i][w].setChecked(triggers.metricEnabled(i,w));
            // Collapsed while off; when on, a limit's off/on rows show only once that limit is ticked.
            triggerOptions.setVisibility(triggers.enabled()?android.view.View.VISIBLE:android.view.View.GONE);
            for(int i=0;i<VgpTriggerPreferences.METRICS;i++)for(int w=0;w<VgpTriggerPreferences.WINDOWS;w++){
                int shown=triggers.metricEnabled(i,w)?android.view.View.VISIBLE:android.view.View.GONE;
                offLimits[i][w].setVisibility(shown);onLimits[i][w].setVisibility(shown);
            }
            SettingsUi.enabled(options,Control.vgpOverlay());
            if(Control.vgpOverlay()){
                SettingsUi.enabled(autoTarget,preferences.autoBall());SettingsUi.enabled(standard,!preferences.autoBall());SettingsUi.enabled(rating,preferences.variety()==0);
                SettingsUi.enabled(triggerOptions,triggers.enabled());
                if(triggers.enabled())for(int i=0;i<VgpTriggerPreferences.METRICS;i++)for(int w=0;w<VgpTriggerPreferences.WINDOWS;w++){
                    boolean on=triggers.metricEnabled(i,w);
                    SettingsUi.enabled(offLimits[i][w],on);
                    SettingsUi.enabled(onLimits[i][w],on);
                }
            }
        };
        afterVariety[0]=refresh;
        auto.setOnCheckedChangeListener((v,on)->{if(on!=preferences.autoBall())set("AutoBall",on);refresh.run();});
        trigger.setOnCheckedChangeListener((v,on)->{if(on!=triggers.enabled())setTrigger("Enabled",on);refresh.run();});
        for(int i=0;i<VgpTriggerPreferences.METRICS;i++)for(int w=0;w<VgpTriggerPreferences.WINDOWS;w++){final int metric=i,window=w;metricChecks[i][w].setOnCheckedChangeListener((v,on)->{if(on!=triggers.metricEnabled(metric,window))setTrigger(metric,window,"Enabled",on);refresh.run();});}
        refresh.run();return refresh;
    }
    public static void show(Activity activity){
        if(activity==null||activity.isFinishing()||activity.isDestroyed())return;
        Context ui=Theme.wrap(activity);LinearLayout body=new LinearLayout(ui);body.setOrientation(LinearLayout.VERTICAL);
        int pad=Theme.dp(ui,16);body.setPadding(pad,pad,pad,pad);Runnable refresh=populate(activity,body);
        ScrollView scroll=new ScrollView(ui);scroll.addView(body);
        AlertDialog dialog=Theme.builder(ui).setTitle(I18n.t("autopilot")).setView(scroll).setPositiveButton(I18n.t("autodlg_done"),null).create();
        DialogLifecycle.bind(activity,dialog,null);dialog.setOnShowListener(d->{Theme.style(body);Theme.chrome(dialog);refresh.run();});dialog.show();
    }
    private interface Choice {void set(int index);}
    private interface Value {void set(String value);}
    private static int bounded(String value,int max){
        try{int n=Integer.parseInt(value.trim());if(n>=0&&n<=max)return n;}catch(NumberFormatException ignored){}
        throw new IllegalArgumentException(I18n.format("batch_p_reserve",max));
    }
    private static String triggerLabel(int metric,int window){return VgpTriggerPreferences.metricLabel(metric)+" ("+VgpTriggerPreferences.windowLabel(window)+")";}
    private static TextView button(LinearLayout body,String text){
        android.widget.Button b=new android.widget.Button(body.getContext());b.setText(text);b.setAllCaps(false);body.addView(b);return b;
    }
    private static TextView row(Activity a,LinearLayout body,String title,String[] names,int selected,Choice save){
        TextView button=button(body,title+": "+names[selected]);final int[] current={selected};
        button.setOnClickListener(v->{
            AlertDialog d=Theme.builder(Theme.wrap(a)).setTitle(title).setSingleChoiceItems(names,current[0],(dialog,index)->{save.set(index);current[0]=index;NewFeatures.setLabel(button,title+": "+names[index]);dialog.dismiss();}).setNegativeButton(I18n.t("cancel"),null).create();
            DialogLifecycle.bind(a,d,null);d.setOnShowListener(x->Theme.chrome(d));d.show();
        });
        return button;
    }
    /** A number button whose text {@code show} keeps up to date, since one value can change another. */
    private static TextView number(Activity a,LinearLayout body,String title,java.util.function.IntSupplier get,Value save,Runnable show){
        TextView button=button(body,"");
        button.setOnClickListener(v->{
            Context ui=Theme.wrap(a);EditText edit=new EditText(ui);edit.setSingleLine(true);edit.setText(String.valueOf(get.getAsInt()));
            edit.setInputType(InputType.TYPE_CLASS_NUMBER);
            AlertDialog d=Theme.builder(ui).setTitle(title).setView(edit).setPositiveButton(I18n.t("save"),null).setNegativeButton(I18n.t("cancel"),null).create();
            DialogLifecycle.bind(a,d,null);d.setOnShowListener(x->{Theme.style(edit);Theme.chrome(d);d.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(w->{
                try{save.set(edit.getText().toString());show.run();d.dismiss();}
                catch(IllegalArgumentException e){edit.setError(e.getMessage());}
            });});d.show();
        });
        return button;
    }
    private static void input(Activity a,LinearLayout body,String title,String initial,Value save,boolean numeric){
        TextView button=button(body,title+": "+(initial.isEmpty()?I18n.t("smart_none"):initial));final String[] current={initial};
        button.setOnClickListener(v->{
            Context ui=Theme.wrap(a);EditText edit=new EditText(ui);edit.setSingleLine(true);edit.setText(current[0]);
            edit.setInputType(numeric?InputType.TYPE_CLASS_NUMBER:InputType.TYPE_CLASS_TEXT);
            AlertDialog d=Theme.builder(ui).setTitle(title).setView(edit).setPositiveButton(I18n.t("save"),null).setNegativeButton(I18n.t("cancel"),null).create();
            DialogLifecycle.bind(a,d,null);d.setOnShowListener(x->{Theme.style(edit);Theme.chrome(d);d.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(w->{
                try{String value=edit.getText().toString();save.set(value);current[0]=numeric?value.trim():normalizeSpecies(value);button.setText(title+": "+(current[0].isEmpty()?I18n.t("smart_none"):current[0]));d.dismiss();}
                catch(IllegalArgumentException e){edit.setError(e.getMessage());}
            });});d.show();
        });
    }
}

/** Feature-specific entry points; all species lists share PokemonSpeciesDialog. */
final class SmartCatchSpeciesDialog {
    private SmartCatchSpeciesDialog() {}
    static void show(Activity activity, Runnable onSaved) {
        PokemonSpeciesDialog.show(activity, I18n.t("smart_candy_species"), "species", 200,
            SmartCatchSettings::candySpecies, SmartCatchSettings::setCandySpecies, onSaved,
            I18n.t("smart_none_candy_species"), null);
    }
    static void showCatchOnly(Activity activity, Runnable onSaved) {
        PokemonSpeciesDialog.show(activity, I18n.t("smart_catch_species"), "species", 200,
            SmartCatchSettings::catchSpecies, SmartCatchSettings::setCatchSpecies, onSaved,
            I18n.t("smart_all_species"), null);
    }
    static void show(Activity activity, String title, String noun, int max,
                     java.util.function.Supplier<String> load, java.util.function.Consumer<String> save, Runnable onSaved) {
        PokemonSpeciesDialog.show(activity, title, noun, max, load, save, onSaved, I18n.t("smart_all_species"), null);
    }
}
