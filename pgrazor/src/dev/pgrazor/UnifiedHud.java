package dev.pgrazor;

import android.app.Activity;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.Locale;

/** One draggable map HUD containing the location, cooldown and automation status modules. */
final class UnifiedHud extends LinearLayout {
    private final Activity activity;
    private final TextView handle, cooldown, location, encounter, batch, showcase;
    private final HudStatsOverlay session;
    private final LocalTimeOverlay localTime;
    private final LinearLayout details;
    private final long startedAt = android.os.SystemClock.elapsedRealtime();
    private boolean closed;

    UnifiedHud(Activity activity) {
        super(activity);
        this.activity = activity;
        setOrientation(VERTICAL);
        int pad=SettingsUi.dp(activity,8);
        setPadding(pad,pad,pad,pad);
        setElevation(SettingsUi.dp(activity,8));
        handle=label("≡ PGRazor",13,SettingsUi.accent());
        handle.setTypeface(SettingsUi.medium());
        handle.setGravity(Gravity.CENTER_VERTICAL);
        handle.setPadding(SettingsUi.dp(activity,4),SettingsUi.dp(activity,3),SettingsUi.dp(activity,4),SettingsUi.dp(activity,3));
        handle.setContentDescription("Drag to move the Unified HUD. Tap to expand or collapse.");
        handle.setClickable(true);
        handle.setOnClickListener(v->{
            boolean expanded=!Control.unifiedHudExpanded();
            Control.setUnifiedHudExpanded(expanded);
            details.setVisibility(expanded?View.VISIBLE:View.GONE);
            update();
        });
        addView(handle,new LayoutParams(-1,-2));
        cooldown=label("",11,SettingsUi.ink());
        cooldown.setTypeface(SettingsUi.mono());
        cooldown.setOnClickListener(v->Cooldown.show(activity));
        cooldown.setClickable(true);
        location=label("",11,SettingsUi.ink());
        location.setTypeface(SettingsUi.mono());
        addView(cooldown,new LayoutParams(-1,-2));
        addView(location,new LayoutParams(-1,-2));
        details=new LinearLayout(activity);
        details.setOrientation(VERTICAL);
        LayoutParams detailParams=new LayoutParams(-1,-2);
        detailParams.topMargin=SettingsUi.dp(activity,4);
        addView(details,detailParams);
        session=new HudStatsOverlay(activity,null);
        details.addView(session,new LayoutParams(-1,-2));
        localTime=new LocalTimeOverlay(activity);
        details.addView(localTime,new LayoutParams(-1,-2));
        encounter=label("",11,SettingsUi.ink());
        details.addView(encounter,new LayoutParams(-1,-2));
        batch=label("",11,SettingsUi.ink());
        batch.setMaxLines(2);
        batch.setOnClickListener(v->AutomationPanel.showRunning(activity));
        batch.setClickable(true);
        details.addView(batch,new LayoutParams(-1,-2));
        showcase=label("",11,SettingsUi.ink());
        showcase.setOnClickListener(v->BatchShowcaseSettings.show(activity));
        showcase.setClickable(true);
        details.addView(showcase,new LayoutParams(-1,-2));
        details.setVisibility(Control.unifiedHudExpanded()?View.VISIBLE:View.GONE);
        applyTheme();
    }

    private TextView label(String text,int size,int color){
        TextView view=SettingsUi.text(activity,text,size,color);
        view.setSingleLine(true);
        view.setEllipsize(android.text.TextUtils.TruncateAt.END);
        view.setPadding(SettingsUi.dp(activity,4),SettingsUi.dp(activity,2),SettingsUi.dp(activity,4),SettingsUi.dp(activity,2));
        return view;
    }

    void refresh(boolean allowed){
        if(closed)return;
        boolean visible=allowed&&Control.unifiedHudEnabled();
        setVisibility(visible?View.VISIBLE:View.GONE);
        if(!visible)return;
        boolean cd=Control.hudCooldownEnabled();
        cooldown.setVisibility(cd?View.VISIBLE:View.GONE);
        if(cd)setTextIfChanged(cooldown,Cooldown.hudLabel());
        boolean gps=Control.hudSpeedEnabled();
        location.setVisibility(gps?View.VISIBLE:View.GONE);
        if(gps){
            double lat=Control.currentLatitude(),lon=Control.currentLongitude();
            String position=Control.locationKnown()
                ?String.format(Locale.US,"GPS %.5f, %.5f",lat,lon)
                :"GPS waiting";
            setTextIfChanged(location,position+String.format(Locale.US," · %.1f km/h",Math.max(0,Control.engine.speedKmh)));
        }
        details.setVisibility(Control.unifiedHudExpanded()?View.VISIBLE:View.GONE);
        boolean stats=Control.hudSessionEnabled();
        session.setVisibility(stats?View.VISIBLE:View.GONE);
        session.refresh(stats);
        localTime.refresh(gps&&Control.localTimeOverlay()&&details.getVisibility()==View.VISIBLE);
        boolean showEncounter=Control.encounterCounter()&&Control.encounterOverlay();
        encounter.setVisibility(showEncounter&&details.getVisibility()==View.VISIBLE?View.VISIBLE:View.GONE);
        if(showEncounter)setTextIfChanged(encounter,EncounterCounter.label());
        boolean showBatch=Control.hudBatchEnabled();
        batch.setVisibility(showBatch?View.VISIBLE:View.GONE);
        if(showBatch)setTextIfChanged(batch,batchLabel());
        boolean showShowcase=Control.hudShowcaseEnabled();
        showcase.setVisibility(showShowcase?View.VISIBLE:View.GONE);
        if(showShowcase)setTextIfChanged(showcase,BatchShowcaseSettings.progressLabel());
        setTextIfChanged(handle,"≡ "+formatDuration(android.os.SystemClock.elapsedRealtime()-startedAt));
    }

    private static void setTextIfChanged(TextView view,CharSequence value){
        if(!android.text.TextUtils.equals(view.getText(),value))view.setText(value);
    }

    private static String batchLabel(){
        if(BatchPurifySettings.enabled())return "Mass Purify · "+BatchPurifySettings.progressLabel();
        if(BatchShowcaseSettings.running())return "Showcase entering";
        if(Trade.running())return "Trade · "+Trade.overlayStatus();
        if(EzDailies.running())return "Dailies · "+EzDailies.status();
        if(AutoRaid.running())return "Auto-Raid · "+AutoRaid.status();
        if(AutoRocket.running())return "Auto Rocket · "+AutoRocket.status();
        if(AutoMax.running())return "Auto Max · "+AutoMax.status();
        if(AutoGym.running())return "Auto Gym · "+AutoGym.status();
        if(StampRally.running())return "PokéStop Tour · "+StampRally.status();
        if(OneShotAutomation.overlayVisible())return OneShotAutomation.overlayStatus();
        return "Automation · idle";
    }

    private static String formatDuration(long elapsed){
        long seconds=Math.max(0,elapsed/1000);
        return String.format(Locale.US,"%d:%02d:%02d",seconds/3600,(seconds/60)%60,seconds%60);
    }

    void applyTheme(){
        setBackground(SettingsUi.shape(activity,SettingsUi.bg(),SettingsUi.RADIUS_CARD,SettingsUi.border()));
        handle.setTextColor(SettingsUi.accent());
        cooldown.setTextColor(Cooldown.remaining()>0?SettingsUi.warn():SettingsUi.ink());
        location.setTextColor(SettingsUi.ink());
        batch.setTextColor(SettingsUi.ink());
        showcase.setTextColor(SettingsUi.ink());
        encounter.setTextColor(SettingsUi.ink());
        session.applyTheme();
        localTime.applyTheme();
    }

    View dragHandle(){return handle;}

    void close(){
        closed=true;
        session.close();
        localTime.close();
        setVisibility(View.GONE);
    }
}
