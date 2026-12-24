package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import org.json.JSONArray;
import org.json.JSONObject;

/** Session-only controls for a manually previewed batch of Shadow Pokemon purifications. */
public final class BatchPurifySettings {
    private BatchPurifySettings() {}

    private static final Object LOCK=new Object();
    private static final long MAX_PURIFY=100000;
    private static long nextToken=System.currentTimeMillis()>0?System.currentTimeMillis():1;
    private static long token;
    private static int mode;
    private static String tag="";
    private static boolean skipHighIv=true,skipPvp=true,skipCostume=true;
    private static long maxPurify=10,minDustReserve,minCandyReserve;
    private static String phase="idle";
    private static String message="";
    private static long total,completed,skipped,elapsedMs;
    private static long dustCost=-1,candyCost=-1;
    private static List<String> purifiedLines=new ArrayList<>();
    private static List<String> purifiableLines=new ArrayList<>();
    private static List<String> skipLines=new ArrayList<>();

    /** Polled by the transport daemon; mode 0 is idle/stop, 1 preview, 2 run. */
    public static String config() {
        synchronized(LOCK) {
            String safeTag=tag.trim();
            return "P1|"+token+"|"+mode+"|0|"+(skipHighIv?1:0)+"|"+(skipPvp?1:0)
                +"|"+(skipCostume?1:0)+"|"+maxPurify+"|"+minDustReserve+"|"+minCandyReserve+"|"+safeTag;
        }
    }

    public static boolean enabled() {
        synchronized(LOCK) {return mode!=0||"stopping".equals(phase);}
    }

    /** A stale or malformed event must never change the current preview. */
    public static void publish(String json) {
        if(json==null)return;
        try {
            JSONObject event=new JSONObject(json);
            if(!"batch-purify".equals(strictString(event,"kind")))return;
            long eventToken=whole(event,"token");
            String eventPhase=strictString(event,"phase");
            if(!validPhase(eventPhase))return;
            String eventMessage=strictString(event,"message");
            long eventTotal=nonnegative(event,"total");
            long eventCompleted=nonnegative(event,"completed");
            long eventSkipped=nonnegative(event,"skipped");
            long eventElapsed=nonnegative(event,"elapsedMs");
            if(eventCompleted>eventTotal)return;
            long eventDust=optionalNonnegative(event,"dustCost");
            long eventCandy=optionalNonnegative(event,"candyCost");
            List<String> eventPurified=parsePurified(event);
            List<String> eventPurifiable=parsePurifiable(event,eventDust>=0&&eventCandy>=0);
            List<String> eventSkips=parseSkips(event);
            synchronized(LOCK) {
                if(token==0||eventToken!=token||(mode==0&&!"stopping".equals(phase)))return;
                boolean stopping="stopping".equals(phase);
                if(stopping&&!("running".equals(eventPhase)||"done".equals(eventPhase)
                    ||"stopped".equals(eventPhase)||"error".equals(eventPhase)))return;
                if(mode==1&&"running".equals(eventPhase))return;
                if(mode==2&&("scanning".equals(eventPhase)||"ready".equals(eventPhase)))return;
                if(!stopping||"done".equals(eventPhase)||"stopped".equals(eventPhase)
                    ||"error".equals(eventPhase)) {
                    phase=eventPhase;message=eventMessage;
                }
                total=eventTotal;completed=eventCompleted;skipped=eventSkipped;elapsedMs=eventElapsed;
                dustCost=eventDust;candyCost=eventCandy;
                purifiedLines=eventPurified;purifiableLines=eventPurifiable;skipLines=eventSkips;
                if("done".equals(phase)||"stopped".equals(phase)||"error".equals(phase))mode=0;
            }
        } catch(Exception ignored) {}
    }

    /** Called on logout/account reset. This also invalidates late native events. */
    public static void reset() {
        synchronized(LOCK) {
            invalidate();tag="";
            skipHighIv=skipPvp=skipCostume=true;
            maxPurify=10;minDustReserve=minCandyReserve=0;
        }
    }

    private static long whole(JSONObject event,String key) throws Exception {
        Object value=event.get(key);
        if(!(value instanceof Integer)&&!(value instanceof Long))throw new IllegalArgumentException(key);
        Number number=(Number)value;
        long result=number.longValue();
        if(number.doubleValue()!=result)throw new IllegalArgumentException(key);
        return result;
    }
    private static String strictString(JSONObject event,String key) throws Exception {
        Object value=event.get(key);
        if(!(value instanceof String))throw new IllegalArgumentException(key);
        return (String)value;
    }
    private static long nonnegative(JSONObject event,String key) throws Exception {
        long value=whole(event,key);
        if(value<0)throw new IllegalArgumentException(key);
        return value;
    }
    private static long optionalNonnegative(JSONObject event,String key) throws Exception {
        return event.has(key)?nonnegative(event,key):-1;
    }
    /** Parses the names purified during the current run. */
    private static List<String> parsePurified(JSONObject event) throws Exception {
        List<String> out=new ArrayList<>();
        if(!event.has("purified_list"))return out;
        Object raw=event.get("purified_list");
        if(!(raw instanceof JSONArray))throw new IllegalArgumentException("purified_list");
        JSONArray array=(JSONArray)raw;
        if(array.length()>500)throw new IllegalArgumentException("purified_list");
        for(int i=0;i<array.length();i++) {
            Object value=array.get(i);
            if(!(value instanceof String))throw new IllegalArgumentException("purified_list");
            String name=(String)value;
            if(name.isEmpty()||name.length()>200)throw new IllegalArgumentException("purified_list");
            out.add(name);
        }
        return out;
    }
    /** Parses the preview purifiable summary; malformed entries reject the whole event. */
    private static List<String> parsePurifiable(JSONObject event,boolean costsKnown) throws Exception {
        List<String> out=new ArrayList<>();
        if(!event.has("purifiable"))return out;
        Object raw=event.get("purifiable");
        if(!(raw instanceof JSONArray))throw new IllegalArgumentException("purifiable");
        JSONArray array=(JSONArray)raw;
        if(array.length()>500)throw new IllegalArgumentException("purifiable");
        for(int i=0;i<array.length();i++) {
            Object value=array.get(i);
            if(!(value instanceof JSONObject))throw new IllegalArgumentException("purifiable");
            JSONObject item=(JSONObject)value;
            String name=strictString(item,"name");
            long count=nonnegative(item,"count");
            long dust=nonnegative(item,"dustCost");
            long candy=nonnegative(item,"candyCost");
            if(name.isEmpty()||name.length()>120)throw new IllegalArgumentException("name");
            out.add(costsKnown?name+" x"+count+" (dust "+dust+", candy "+candy+")":name+" x"+count);
        }
        return out;
    }
    /** Parses per-species skip reasons; multiple reasons are already joined by the native side. */
    private static List<String> parseSkips(JSONObject event) throws Exception {
        List<String> out=new ArrayList<>();
        if(!event.has("skipReasons"))return out;
        Object raw=event.get("skipReasons");
        if(!(raw instanceof JSONArray))throw new IllegalArgumentException("skipReasons");
        JSONArray array=(JSONArray)raw;
        if(array.length()>500)throw new IllegalArgumentException("skipReasons");
        for(int i=0;i<array.length();i++) {
            Object value=array.get(i);
            if(!(value instanceof JSONObject))throw new IllegalArgumentException("skipReasons");
            JSONObject item=(JSONObject)value;
            String name=strictString(item,"name");
            String reason=strictString(item,"reason");
            if(name.isEmpty()||name.length()>120||reason.length()>500)throw new IllegalArgumentException("skipReasons");
            if(reason.length()>80)reason=reason.substring(0,77)+"...";
            out.add(name+" ("+reason+")");
        }
        return out;
    }
    private static boolean validPhase(String value) {
        return "scanning".equals(value)||"ready".equals(value)||"running".equals(value)
            ||"done".equals(value)||"stopped".equals(value)||"error".equals(value);
    }
    private static boolean busy() {
        return "scanning".equals(phase)||"running".equals(phase)||"stopping".equals(phase);
    }
    private static void clearResults() {
        purifiedLines=new ArrayList<>();purifiableLines=new ArrayList<>();skipLines=new ArrayList<>();
    }
    private static void invalidate() {
        token=0;mode=0;phase="idle";message="";
        total=completed=skipped=elapsedMs=0;dustCost=candyCost=-1;
        clearResults();
    }
    private static long freshToken() {
        if(nextToken==Long.MAX_VALUE)nextToken=1;
        else nextToken++;
        return nextToken;
    }
    /** The tag is optional; an empty result means no tag filter. */
    private static String normalizedTag(String input) {
        String value=input.trim();
        if(value.startsWith("#"))value=value.substring(1).trim();
        if(value.isEmpty())return "";
        int bytes=value.getBytes(StandardCharsets.UTF_8).length;
        if(bytes>64)throw new IllegalArgumentException(I18n.t("batch_tag_too_long"));
        for(int i=0;i<value.length();i++) {
            char c=value.charAt(i);
            if(c=='|'||Character.isISOControl(c))throw new IllegalArgumentException(I18n.t("batch_tag_invalid"));
        }
        return value;
    }
    /** Clamps to 1..MAX_PURIFY; blank input keeps the fallback. */
    private static long parseMax(EditText input,long fallback) {
        String text=input.getText().toString().trim();
        if(text.isEmpty())return fallback;
        try {return Math.max(1,Math.min(MAX_PURIFY,Long.parseLong(text)));}
        catch(NumberFormatException e) {
            if(text.matches("[0-9]+"))return MAX_PURIFY;
            input.setError(I18n.format("batch_p_range1",MAX_PURIFY));
            return -1;
        }
    }
    /** Reserves only need to be non-negative; large Stardust/Candy balances are valid. */
    private static long parseReserve(EditText input,long fallback) {
        String text=input.getText().toString().trim();
        if(text.isEmpty())return fallback;
        try {
            long value=Long.parseLong(text);
            if(!Control.validAutoPurifyReserve(value))throw new NumberFormatException();
            return value;
        } catch(NumberFormatException e) {
            input.setError(I18n.format("batch_p_reserve",Control.AUTO_PURIFY_MAX_RESERVE));
            return -1;
        }
    }
    private static EditText numberInput(Context ui,String hint,long value) {
        EditText input=new EditText(ui);input.setSingleLine(true);
        input.setInputType(InputType.TYPE_CLASS_NUMBER);input.setHint(hint);
        input.setText(String.valueOf(value));
        return input;
    }

    public static void show(Activity activity) {
        if(activity==null||activity.isFinishing()||activity.isDestroyed())return;
        Context ui=Theme.wrap(activity);
        LinearLayout body=new LinearLayout(ui);body.setOrientation(LinearLayout.VERTICAL);
        int pad=Theme.dp(ui,16);body.setPadding(pad,pad,pad,pad);
        TextView explanation=new TextView(ui);
        explanation.setText(I18n.t("batch_p_explain"));
        body.addView(explanation);
        EditText tagInput=new EditText(ui);tagInput.setSingleLine(true);tagInput.setHint(I18n.t("batch_p_tag_hint"));
        CheckBox highIv=new CheckBox(ui);highIv.setText(I18n.t("batch_p_skip_high_iv"));
        CheckBox pvp=new CheckBox(ui);pvp.setText(I18n.t("batch_p_skip_pvp"));
        CheckBox costume=new CheckBox(ui);costume.setText(I18n.t("batch_p_skip_costume"));
        EditText max,dust,candy;
        synchronized(LOCK) {
            tagInput.setText(tag);
            highIv.setChecked(skipHighIv);pvp.setChecked(skipPvp);costume.setChecked(skipCostume);
            max=numberInput(ui,I18n.t("batch_p_max_title"),maxPurify);
            dust=numberInput(ui,I18n.t("batch_p_dust_title"),minDustReserve);
            candy=numberInput(ui,I18n.t("batch_p_candy_title"),minCandyReserve);
        }
        body.addView(tagInput);body.addView(highIv);body.addView(pvp);body.addView(costume);
        body.addView(max);body.addView(dust);body.addView(candy);
        TextView status=new TextView(ui);body.addView(status);
        Button preview=new Button(ui);preview.setAllCaps(false);preview.setText(I18n.t("batch_p_preview"));body.addView(preview);
        Button start=new Button(ui);start.setAllCaps(false);start.setText(I18n.t("batch_p_start"));body.addView(start);
        Button stop=new Button(ui);stop.setAllCaps(false);stop.setText(I18n.t("batch_p_stop"));body.addView(stop);
        ScrollView scroll=new ScrollView(ui);scroll.addView(body);
        AlertDialog dialog=new AlertDialog.Builder(ui).setTitle(I18n.t("batch_p_title")).setView(scroll)
            .setPositiveButton(I18n.t("close"),null).setNegativeButton(I18n.t("autodlg_clear"),null).create();
        Handler handler=new Handler(Looper.getMainLooper());
        EditText[] fields={tagInput,max,dust,candy};
        CheckBox[] boxes={highIv,pvp,costume};
        Runnable refresh=new Runnable(){public void run(){
            if(!dialog.isShowing())return;
            refreshControls(status,fields,boxes,preview,start,stop);
            handler.postDelayed(this,1000);
        }};
        TextWatcher watcher=new TextWatcher(){
            public void beforeTextChanged(CharSequence s,int offset,int count,int after){}
            public void onTextChanged(CharSequence s,int offset,int before,int count){
                synchronized(LOCK) {if(!busy())invalidate();}
                refreshControls(status,fields,boxes,preview,start,stop);
            }
            public void afterTextChanged(Editable s){}
        };
        for(EditText field:fields)field.addTextChangedListener(watcher);
        for(CheckBox box:boxes)box.setOnCheckedChangeListener((button,checked)->{
            synchronized(LOCK) {if(!busy())invalidate();}
            refreshControls(status,fields,boxes,preview,start,stop);
        });
        preview.setOnClickListener(v->{
            if(EzDailies.running()||AutoRaid.running()||AutoRocket.running()||AutoMax.running()||AutoGym.running()||StampRally.running()||OneShotAutomation.enabled()||GiftBatchSettings.running()||Friends.running()||Trade.running()||BatchEvolutionSettings.enabled()){android.widget.Toast.makeText(activity,I18n.t("ezd_stop_first"),android.widget.Toast.LENGTH_SHORT).show();return;}
            String value;
            try {value=normalizedTag(tagInput.getText().toString());}
            catch(IllegalArgumentException e){tagInput.setError(e.getMessage());return;}
            long maxValue=parseMax(max,10),dustValue=parseReserve(dust,0),candyValue=parseReserve(candy,0);
            if(maxValue<0||dustValue<0||candyValue<0)return;
            synchronized(LOCK) {
                invalidate();tag=value;
                skipHighIv=highIv.isChecked();skipPvp=pvp.isChecked();skipCostume=costume.isChecked();
                maxPurify=maxValue;minDustReserve=dustValue;minCandyReserve=candyValue;
                token=freshToken();mode=1;phase="scanning";
                message=tag.isEmpty()?I18n.t("batch_p_scanning"):I18n.format("batch_p_scanning_tag",tag);
            }
            refreshControls(status,fields,boxes,preview,start,stop);
        });
        start.setOnClickListener(v->{
            final long expectedToken;
            final long count;
            final long dustSpend,candySpend;
            synchronized(LOCK) {
                if(mode!=1||!"ready".equals(phase)||total<=0)return;
                expectedToken=token;count=total;dustSpend=dustCost;candySpend=candyCost;
            }
            String cost=(dustSpend>=0&&candySpend>=0)
                ?I18n.format("batch_p_up_to",dustSpend,candySpend)
                :I18n.t("batch_p_cost_unknown");
            AlertDialog confirm=new AlertDialog.Builder(Theme.wrap(activity)).setTitle(I18n.t("batch_p_start_title"))
                .setMessage(I18n.format("batch_p_start_message",count,cost))
                .setNegativeButton(I18n.t("cancel"),null).setPositiveButton(I18n.t("batch_p_start"),(d,which)->{
                    synchronized(LOCK) {
                        if(token==expectedToken&&mode==1&&"ready".equals(phase)&&total>0) {
                            mode=2;phase="running";message=I18n.t("batch_starting");clearResults();
                        }
                    }
                    refreshControls(status,fields,boxes,preview,start,stop);
                }).create();
            DialogLifecycle.bind(activity,confirm,null);
            confirm.setOnShowListener(d->Theme.chrome(confirm));confirm.show();
        });
        stop.setOnClickListener(v->{
            synchronized(LOCK) {
                if(mode==0||token==0)return;
                mode=0;phase="stopping";
                message=I18n.t("batch_p_stopping");
            }
            refreshControls(status,fields,boxes,preview,start,stop);
        });
        DialogLifecycle.bind(activity,dialog,()->{handler.removeCallbacks(refresh);synchronized(LOCK){clearResults();}});
        dialog.setOnShowListener(d->{Theme.style(body);Theme.chrome(dialog);
            Button clear=dialog.getButton(AlertDialog.BUTTON_NEGATIVE);
            if(clear!=null)clear.setOnClickListener(v->{
                synchronized(LOCK){clearResults();}
                refreshControls(status,fields,boxes,preview,start,stop);
            });
            synchronized(LOCK){clearResults();}
            handler.post(refresh);
        });
        dialog.show();
    }

    private static void refreshControls(TextView status,EditText[] fields,CheckBox[] boxes,
                                        Button preview,Button start,Button stop) {
        synchronized(LOCK) {
            boolean busy=busy();
            for(EditText field:fields)field.setEnabled(!busy);
            for(CheckBox box:boxes)box.setEnabled(!busy);
            preview.setEnabled(!busy);
            start.setEnabled(mode==1&&"ready".equals(phase)&&total>0);
            stop.setEnabled(mode!=0);status.setText(summary());
        }
    }
    private static String capped(List<String> lines,int max) {
        StringBuilder out=new StringBuilder();
        int limit=Math.min(lines.size(),max);
        for(int i=0;i<limit;i++) {
            if(i>0)out.append(", ");
            out.append(lines.get(i));
        }
        if(lines.size()>max)out.append(I18n.format("batch_more",lines.size()-max));
        return out.toString();
    }
    private static String summary() {
        String shownPhase=phase.substring(0,1).toUpperCase(Locale.US)+phase.substring(1);
        long seconds=elapsedMs/1000;
        StringBuilder text=new StringBuilder();
        text.append(shownPhase);
        if(!"ready".equals(phase)&&!message.isEmpty())text.append(": ").append(message);
        text.append(I18n.format("batch_total_line",total,completed,skipped))
            .append(I18n.format("batch_time",String.format(Locale.US,"%d:%02d",seconds/60,seconds%60)));
        if(!purifiedLines.isEmpty())text.append(I18n.format("batch_purified",capped(purifiedLines,20)));
        if(!purifiableLines.isEmpty())text.append(I18n.format("batch_ready",capped(purifiableLines,12)));
        if(!skipLines.isEmpty())text.append(I18n.format("batch_skipped",capped(skipLines,3)));
        return text.toString();
    }
}
