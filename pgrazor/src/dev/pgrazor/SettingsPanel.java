package dev.pgrazor;

import android.app.*;
import android.content.*;
import android.graphics.*;
import android.graphics.drawable.GradientDrawable;
import android.os.*;
import android.text.InputType;
import android.view.*;
import android.widget.*;
import java.util.Locale;

/**
 * The full-screen PGRazor settings body: a home screen of icon rows, one per category, each opening
 * a page that holds that category's switches, checkboxes, status captions and groups, plus their
 * construction and per-frame refresh. Extracted from {@link Pad}, which keeps overlay
 * attachment/lifecycle, the launcher/quick menu and the joystick. This panel never touches those
 * overlays directly; the few cross-cutting actions it triggers go through {@link Host} so Pad's
 * internals stay private. Settings keys and the {@link Control} API are unchanged.
 */
final class SettingsPanel {
    /** Narrow callback surface back into Pad: everything the settings body needs that lives with the overlays/joystick. */
    interface Host {
        /** Full refresh (overlays + this panel); matches Pad's existing single refresh entry point. */
        void refresh();
        /** Re-theme overlays and this panel after a dark/light toggle. */
        void applyTheme();
        /** Release the location joystick, optionally preserving an in-progress walk. */
        void releaseJoystick(boolean preserveWalk);
        /** Persist the joystick-visible choice and reflect it on the overlay Pad owns. */
        void setJoystickVisible(boolean visible);
        /** Open the shared World map (also used by the quick menu). */
        void openMap();
        /** Open the coordinates & speed editor (tied to engine/joystick state Pad owns). */
        void editLocation();
        /** Show or dismiss the window that hosts this full-screen panel. */
        void onSettingsVisibilityChanged(boolean visible);
        /** Set system bar icons on whichever window currently hosts settings. */
        void applySettingsSystemBars(boolean darkIcons);
        void overlayPositions();
    }

    private final Activity activity;
    private final Host host;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final java.util.List<AlertDialog> itemDialogs = new java.util.ArrayList<>();
    private LinearLayout panel, content, body, home, results;
    private ScrollView bodyScroll;
    private TextView coords, speedReadout, homeStatus;
    private View closeIcon, themeIcon, backIcon;
    private TextView title, versionLabel, discord;
    private SettingsUi.Dot homeDot;
    private LinearLayout updateRow;
    private TextView updateTitle, updateDetail;
    private Switch darkSwitch, acrylicSwitch, iconsOnlySwitch;
    // Settings search: the index is built once on first use, after every page has painted its labels.
    private SettingsSearch searchIndex;
    private final java.util.List<View> searchTargets=new java.util.ArrayList<>();
    private final java.util.HashSet<String> searchSeen=new java.util.HashSet<>();
    private LinearLayout searchBar;
    private EditText searchField;
    private View clearSearch;
    private String searchQuery="";
    private boolean suppressSearch, shortWindow;
    private int lastContentWidth=-1;
    // Category navigation: one home row and one page per category; current is -1 on the home screen.
    private final java.util.List<LinearLayout> pages=new java.util.ArrayList<>(), homeRows=new java.util.ArrayList<>();
    private final java.util.List<RowList> rowLists=new java.util.ArrayList<>();
    private final java.util.List<String> pageTitles=new java.util.ArrayList<>();
    private final java.util.List<TextView> pageSummaries=new java.util.ArrayList<>(), homeNames=new java.util.ArrayList<>();
    private final java.util.List<MenuIcon> homeIcons=new java.util.ArrayList<>();
    private HomeList homeTarget;
    private int current=-1, homeScroll;
    private Switch incubatorSwitch, eggPreviewSwitch;
    // Auto-purify rows: master and protection switches, plus Stardust/Candy reserve fields.
    private Switch autoPurifySwitch, autoPurifyHighIvSwitch, autoPurifyPvpSwitch;
    private LinearLayout autoPurifyDustRow, autoPurifyCandyRow;
    private EditText autoPurifyDustField, autoPurifyCandyField;
    private TextView autoPurifyStatus;
    private Button incubatorPriority;
    private Button uiScale;
    private TextView incubatorStatus, eggPreviewStatus;
    // Primary action and cycle/dialog rows.
    private Button mapTap, throwGrade, throwVariety, storageIv, ivCatchMode, ivOwnedMode, itemSettings, cameraSample, interactionCapture, transferKeepList, concealUsernameValue;
    // Evolve-before-transfer rows: enable switch, stages cycle, selection-mode cycle, selected-species picker.
    private Switch evolveTransferSwitch;
    private Button evolveTransferStages, evolveTransferMaxCandy, evolveTransferMode, evolveTransferList;
    // Boolean settings use proper switches.
    private Switch skipTeleportSwitch;
    private Switch idleWalkSwitch, locationSwitch, vgpSwitch, joystickSwitch, cooldownSwitch, localTimeSwitch, encounterCounterSwitch, encounterOverlaySwitch, spawnSwitch, autoTransferSwitch,
        quickSpinSwitch, bulkTransferSwitch, radiusSpinSwitch, showRewardsSwitch, berrySwitch, quickSummarySwitch, catchPreviewSwitch, luckyEggSwitch, starPieceSwitch, curveSwitch, alwaysHitSwitch, arSwitch, blockNonShinySwitch, transferOverlaySwitch, catchChanceSwitch, autoBallSwitch, autoThrowSwitch, autoThrowMapSwitch, skipCutscenesSwitch, friendEggSwitch, concealUsernameSwitch, routeGiftSwitch,
        batteryResSwitch, batteryFpsSwitch, batteryQualitySwitch, batteryWorldSwitch, proximityPocketSwitch;
    private Button autoBallTarget, berryPriority, areaCatch;
    // Transfer keep-IV cutoff: a slider and a number field that mirror each other.
    private LinearLayout transferKeepIvRow;
    private SeekBar transferKeepIvSlider;
    private EditText transferKeepIvField;
    private boolean transferKeepIvDragging;
    private LinearLayout transferKeepLevelRow;
    private EditText transferKeepLevelField;
    // Joystick radius slider.
    private LinearLayout joystickRadiusRow;
    private SeekBar joystickRadiusSlider;
    private TextView joystickRadiusValue;
    private CheckBox joystickScaleCheck;
    private boolean joystickRadiusDragging;
    private BerryPriorityPicker berryPicker;
    private TextView quickSummaryLabel, vgpStatus, cutsceneStatus, healStatus, smartBattleStatus;
    private Switch healSwitch, healReviveSwitch, smartBattleSwitch, gymRepeatSwitch, raidPremiumSwitch;
    private Button healWhen, healThreshold, healItems;
    private final CheckBox[] vgpChoices=new CheckBox[4];
    private CheckBox vgpStatusToggle, vgpCooldownStop;
    private TextView vgpTimer;
    private static String timerLabel(){int m=Control.vgpTimerMinutes();return I18n.format("vgp_timer_label",m==0?I18n.t("off"):m<60||m%60!=0?I18n.format("vgp_minutes",m):I18n.format("vgp_hours",m/60));}
    // Status / caption lines (muted, readiness driven).
    private TextView state, steeringStatus, spawnStatus, quickSummaryStatus, transferStatus, quickSpinStatus,
        buddyStatus, giftStatus, itemStatus, rocketStatus, battleStatus, quickBallStatus, ivStatus, cameraStatus, interactionStatus;
    // Multi-option groups keep checkboxes / radios.
    private final CheckBox[] transferProtection=new CheckBox[13];
    private final Switch[] pvpKeep=new Switch[3];
    private final Button[] pvpRank=new Button[3];
    private final CheckBox[] giftChoices=new CheckBox[3];
    private CheckBox pinPostcardsChoice;
    private final CheckBox[] quickMenuChoices=new CheckBox[QuickMenu.CUSTOMIZABLE.length];
    private final View[] quickMenuRows=new View[QuickMenu.CUSTOMIZABLE.length];
    private final java.util.List<View> quickMenuGrips=new java.util.ArrayList<>();
    private LinearLayout quickMenuList;
    private DragReorder quickMenuDrag;
    private final CheckBox[] rocketChoices=new CheckBox[3];
    private final CheckBox[] battleChoices=new CheckBox[10];
    private Runnable buddyRefresh=()->{},smartRefresh=()->{};
    // Groups gated by backend readiness (catch-summary support, ball-animation support), refreshed without
    // recreation, and the per-page notes shown while some of them are hidden.
    private final java.util.List<View> summaryGated=new java.util.ArrayList<>(), ballGated=new java.util.ArrayList<>(), spoofGated=new java.util.ArrayList<>();
    private final java.util.List<TextView> summaryNotes=new java.util.ArrayList<>(), ballNotes=new java.util.ArrayList<>();
    private LinearLayout cameraRoot, interactionRoot;
    private final java.util.List<TextView> groupHeads=new java.util.ArrayList<>();
    private final java.util.List<TextView> captions=new java.util.ArrayList<>();
    private final java.util.List<CheckBox> languageChoices=new java.util.ArrayList<>();
    private static final String[] LANGUAGE_TAGS={I18n.AUTO,"en","es","fr","ar","pt-BR","ru","zh","ja","de","ko","it","tr","id","nl","sv","nb","da","el","th","vi","fa","pl","uk","he","ms"};
    private static final String[] LANGUAGE_KEYS={"language_auto","language_en","language_es","language_fr","language_ar","language_pt","language_ru","language_zh","language_ja","language_de","language_ko","language_it","language_tr","language_id","language_nl","language_sv","language_nb","language_da","language_el","language_th","language_vi","language_fa","language_pl","language_uk","language_he","language_ms"};
    private String appliedLocale="", appliedSetting="";
    private boolean rebuildingLanguage;

    private int dp(float x){return SettingsUi.dp(activity,x);}
    private int ink(){return Theme.ink();}
    private int muted(){return Theme.muted();}
    private int accent(){return Theme.accent();}
    private GradientDrawable rounded(int color,int radius){return SettingsUi.rounded(activity,color,radius);}
    private void styleTree(View view){SettingsUi.styleTree(activity,view);}
    private Context dialogContext(){return Theme.wrap(activity);}
    private TextView text(String label,int size,int color){return SettingsUi.text(activity,label,size,color);}
    private Button button(String label){return SettingsUi.button(activity,label);}

    /** Compares before setting, so a 100 ms refresh tick does no text work and allocates nothing. */
    private static void set(TextView view,String value){
        if(view==null)return;
        String text=value==null?"":value;
        if(!text.contentEquals(NewFeatures.plain(view.getText().toString())))view.setText(text);
    }
    /** A status caption disappears when there is nothing to report instead of leaving a blank strip. */
    private static void status(TextView view,String value){
        if(view==null)return;
        String text=value==null?"":value;
        set(view,text);
        int visibility=text.isEmpty()?View.GONE:View.VISIBLE;
        if(view.getVisibility()!=visibility)view.setVisibility(visibility);
    }

    /** Rows share a card, hairline dividers and flat press feedback. */
    private final class RowList extends LinearLayout {
        RowList(){super(activity);rowLists.add(this);setOrientation(VERTICAL);setShowDividers(SHOW_DIVIDER_MIDDLE);setDividerDrawable(SettingsUi.hairline(activity));setDividerPadding(dp(12));}
        @Override public void addView(View child,int index,ViewGroup.LayoutParams params){
            if(child instanceof SettingsUi.RowButton)((SettingsUi.RowButton)child).setFlat(true);
            super.addView(child,index,params);
        }
    }

    /**
     * Category rows on the home screen: one column on phones and two once the content is wide
     * enough. Pairs are measured together so the two cards in a row stay the same height.
     */
    private final class HomeList extends ViewGroup {
        HomeList(){super(activity);}
        private boolean twoColumns(int width){return getChildCount()>1&&width>=dp(560);}
        private int columnWidth(int width,boolean two){return two?(width-dp(Theme.SPACE_3))/2:width;}
        private int measureChildAt(int index,int width){
            View child=getChildAt(index);
            child.measure(MeasureSpec.makeMeasureSpec(width,MeasureSpec.EXACTLY),MeasureSpec.makeMeasureSpec(0,MeasureSpec.UNSPECIFIED));
            return child.getMeasuredHeight();
        }
        @Override protected void onMeasure(int widthSpec,int heightSpec){
            int width=MeasureSpec.getSize(widthSpec);
            if(MeasureSpec.getMode(widthSpec)==MeasureSpec.UNSPECIFIED)width=getResources().getDisplayMetrics().widthPixels;
            boolean two=twoColumns(width);int column=columnWidth(width,two);int height=0;
            if(two){
                for(int i=0;i<getChildCount();i+=2){
                    int pair=Math.max(measureChildAt(i,column),i+1<getChildCount()?measureChildAt(i+1,column):0);
                    height+=pair;if(i+2<getChildCount())height+=dp(Theme.SPACE_2);
                }
            }else{
                for(int i=0;i<getChildCount();i++){
                    height+=measureChildAt(i,column);if(i+1<getChildCount())height+=dp(Theme.SPACE_2);
                }
            }
            setMeasuredDimension(resolveSize(width,widthSpec),resolveSize(height,heightSpec));
        }
        @Override protected void onLayout(boolean changed,int left,int top,int right,int bottom){
            int width=right-left;boolean two=twoColumns(width);int column=columnWidth(width,two);int y=0;
            if(two){
                for(int i=0;i<getChildCount();i+=2){
                    View first=getChildAt(i),second=i+1<getChildCount()?getChildAt(i+1):null;
                    int height=Math.max(first.getMeasuredHeight(),second==null?0:second.getMeasuredHeight());
                    first.layout(0,y,column,y+height);
                    if(second!=null)second.layout(column+dp(Theme.SPACE_3),y,column+dp(Theme.SPACE_3)+column,y+height);
                    y+=height;if(i+2<getChildCount())y+=dp(Theme.SPACE_2);
                }
            }else{
                for(int i=0;i<getChildCount();i++){
                    View child=getChildAt(i);int height=child.getMeasuredHeight();
                    child.layout(0,y,column,y+height);y+=height;if(i+1<getChildCount())y+=dp(Theme.SPACE_2);
                }
            }
        }
        @Override protected ViewGroup.LayoutParams generateDefaultLayoutParams(){
            return new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,ViewGroup.LayoutParams.WRAP_CONTENT);
        }
    }

    /** One titled card of rows: a quiet label above a surface with a hairline border. */
    private LinearLayout group(LinearLayout owner,String label){
        LinearLayout root=new LinearLayout(activity);root.setOrientation(LinearLayout.VERTICAL);
        TextView head=text(label,(int)Theme.TYPE_SECTION,muted());head.setTypeface(Theme.medium());
        LinearLayout.LayoutParams headParams=new LinearLayout.LayoutParams(-1,-2);headParams.topMargin=dp(20);headParams.bottomMargin=dp(8);headParams.leftMargin=dp(2);
        root.addView(head,headParams);
        LinearLayout card=new LinearLayout(activity);card.setOrientation(LinearLayout.VERTICAL);card.setBackground(SettingsUi.cardBackground(activity));card.setPadding(dp(4),dp(2),dp(4),dp(2));card.setTag(SettingsUi.TAG_CARD,Boolean.TRUE);
        RowList rows=new RowList();rows.setTag(SettingsUi.TAG_GROUP,label);card.addView(rows);
        root.addView(card);owner.addView(root);groupHeads.add(head);
        return rows;
    }
    private LinearLayout plain(LinearLayout owner){LinearLayout v=new LinearLayout(activity);v.setOrientation(LinearLayout.VERTICAL);owner.addView(v);return v;}
    /** Stops what cannot run on the device location, before spoofing is switched off. */
    private void stopTravelAutomation(){
        AutoRaid.stop();AutoRocket.stop();AutoMax.stop();AutoGym.stop();StampRally.stop();
        if(OneShotAutomation.incenseRunning())OneShotAutomation.stopIncense();
        if(ShundoSniper.active())ShundoSniper.setEnabled(activity,false);
    }
    /** A launcher for something that walks or teleports: switched off while Location spoofing is off. */
    private Button travel(LinearLayout owner,String label,Runnable action){Button b=launch(owner,label,action);spoofGated.add(b);return b;}
    private Button launch(LinearLayout owner,String label,Runnable action){Button b=button(taskLabel(label));owner.addView(b);b.setOnClickListener(v->action.run());return b;}

    /** A collapsible card. Its header is the whole hit target, so opening it never needs a second tap target. */
    private LinearLayout section(LinearLayout owner,String label,boolean open){
        LinearLayout card=new LinearLayout(activity);card.setOrientation(LinearLayout.VERTICAL);card.setBackground(SettingsUi.cardBackground(activity));card.setTag(SettingsUi.TAG_CARD,Boolean.TRUE);
        LinearLayout head=new LinearLayout(activity);head.setOrientation(LinearLayout.HORIZONTAL);head.setGravity(Gravity.CENTER_VERTICAL);head.setMinimumHeight(dp(SettingsUi.rowMinHeight(activity)));head.setPadding(dp(14),dp(10),dp(10),dp(10));
        TextView title=text(label,(int)Theme.TYPE_SECTION,ink());title.setTypeface(Theme.medium());title.setLineSpacing(0,1.2f);head.addView(title,new LinearLayout.LayoutParams(0,-2,1f));
        SettingsUi.Chevron chev=new SettingsUi.Chevron(activity);chev.open=open;head.addView(chev,new LinearLayout.LayoutParams(dp(24),dp(24)));
        RowList rows=new RowList();rows.setVisibility(open?View.VISIBLE:View.GONE);rows.setPadding(dp(4),0,dp(4),dp(4));
        rows.setTag(SettingsUi.TAG_SECTION_HEAD,head);
        head.setOnClickListener(v->{boolean o=rows.getVisibility()!=View.VISIBLE;rows.setVisibility(o?View.VISIBLE:View.GONE);chev.open=o;chev.invalidate();});
        card.addView(head);card.addView(rows);
        LinearLayout.LayoutParams cardParams=new LinearLayout.LayoutParams(-1,-2);cardParams.topMargin=dp(20);
        owner.addView(card,cardParams);
        return rows;
    }

    private Switch switchRow(LinearLayout owner,String label){
        LinearLayout r=new LinearLayout(activity);r.setOrientation(LinearLayout.HORIZONTAL);r.setGravity(Gravity.CENTER_VERTICAL);r.setMinimumHeight(dp(SettingsUi.rowMinHeight(activity)));r.setPadding(dp(10),dp(4),dp(6),dp(4));
        TextView t=text(label,(int)Theme.TYPE_BODY,ink());t.setLineSpacing(0,1.2f);t.setPadding(0,0,dp(8),0);r.addView(t,new LinearLayout.LayoutParams(0,-2,1f));
        Switch sw=new Switch(activity);sw.setContentDescription(label);sw.setClickable(true);r.addView(sw,new LinearLayout.LayoutParams(-2,-2));
        owner.addView(r);return sw;
    }
    private TextView caption(LinearLayout owner,String s){
        TextView t=text(s,(int)Theme.TYPE_META,muted());t.setPadding(dp(8),dp(6),dp(8),dp(10));
        owner.addView(t);captions.add(t);return t;
    }

    /** Shows the destination theme: golden sun in dark mode, indigo moon in light mode. */
    private final class ThemeIcon extends View {
        private final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG);
        ThemeIcon(Context c){super(c);setFocusable(true);setClickable(true);setBackground(new android.graphics.drawable.RippleDrawable(android.content.res.ColorStateList.valueOf(Theme.rippleColor()),null,rounded(0xffffffff,24)));}
        protected void onDraw(Canvas c){super.onDraw(c);float x=getWidth()/2f,y=getHeight()/2f;
            // One neutral glyph: the action changes the theme, it is not a second status colour.
            paint.setColor(muted());paint.setStyle(Paint.Style.FILL);paint.setStrokeWidth(dp(2));paint.setStrokeCap(Paint.Cap.ROUND);
            if(Control.darkTheme()){
                c.drawCircle(x,y,dp(5),paint);
                for(int i=0;i<8;i++){double a=i*Math.PI/4;c.drawLine(x+(float)Math.cos(a)*dp(8),y+(float)Math.sin(a)*dp(8),x+(float)Math.cos(a)*dp(11),y+(float)Math.sin(a)*dp(11),paint);}
            }else{
                Path moon=new Path();moon.addCircle(x,y,dp(10),Path.Direction.CW);
                Path cut=new Path();cut.addCircle(x+dp(6),y-dp(4),dp(9),Path.Direction.CW);moon.op(cut,Path.Op.DIFFERENCE);c.drawPath(moon,paint);
            }
        }
    }
    /** A clean close affix: a small X drawn inside a 48dp hitbox. */
    private final class CloseIcon extends View {
        private final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG);
        CloseIcon(Context c){super(c);setContentDescription(I18n.t("close_settings"));setFocusable(true);setClickable(true);
            setBackground(new android.graphics.drawable.RippleDrawable(android.content.res.ColorStateList.valueOf(Theme.rippleColor()),null,rounded(0xffffffff,24)));}
        protected void onDraw(Canvas c){super.onDraw(c);float cx=getWidth()/2f,cy=getHeight()/2f,r=dp(8);paint.setStyle(Paint.Style.STROKE);paint.setStrokeCap(Paint.Cap.ROUND);paint.setStrokeWidth(dp(2));paint.setColor(muted());c.drawLine(cx-r,cy-r,cx+r,cy+r,paint);c.drawLine(cx-r,cy+r,cx+r,cy-r,paint);}
    }

    /** A drawn back chevron inside a 48dp hitbox; shown only while a category page is open. */
    private final class BackIcon extends View {
        private final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG);
        BackIcon(Context c){super(c);setContentDescription(I18n.t("back_all"));setFocusable(true);setClickable(true);
            setBackground(new android.graphics.drawable.RippleDrawable(android.content.res.ColorStateList.valueOf(Theme.rippleColor()),null,rounded(0xffffffff,24)));}
        protected void onDraw(Canvas c){super.onDraw(c);float cx=getWidth()/2f,cy=getHeight()/2f,r=dp(7);paint.setStyle(Paint.Style.STROKE);paint.setStrokeCap(Paint.Cap.ROUND);paint.setStrokeJoin(Paint.Join.ROUND);paint.setStrokeWidth(dp(2));paint.setColor(accent());
            Path p=new Path();p.moveTo(cx+r/2,cy-r);p.lineTo(cx-r/2,cy);p.lineTo(cx+r/2,cy+r);c.drawPath(p,paint);}
    }

    /**
     * Adds a category: an icon tile row on the home screen and the page it opens. Content is built
     * directly into the returned page container.
     */
    private LinearLayout page(int icon,String label){
        final int index=pages.size();
        LinearLayout row=new LinearLayout(activity);row.setOrientation(LinearLayout.HORIZONTAL);row.setGravity(Gravity.CENTER_VERTICAL);row.setMinimumHeight(dp(72));
        row.setPadding(dp(14),dp(12),dp(10),dp(12));row.setClickable(true);row.setFocusable(true);
        row.setBackground(SettingsUi.ripple(SettingsUi.cardBackground(activity)));
        LinearLayout tile=new LinearLayout(activity);tile.setGravity(Gravity.CENTER);tile.setBackground(SettingsUi.rounded(activity,Theme.accentSoft(),10));
        MenuIcon glyph=new MenuIcon(activity,icon);glyph.accent=true;tile.addView(glyph,new LinearLayout.LayoutParams(dp(20),dp(20)));
        row.addView(tile,new LinearLayout.LayoutParams(dp(40),dp(40)));
        LinearLayout texts=new LinearLayout(activity);texts.setOrientation(LinearLayout.VERTICAL);texts.setPadding(dp(12),0,0,0);
        TextView name=text(label,(int)Theme.TYPE_BODY,ink());name.setTypeface(Theme.medium());name.setLineSpacing(0,1.2f);name.setMaxLines(2);name.setEllipsize(android.text.TextUtils.TruncateAt.END);texts.addView(name);
        TextView summary=text("",(int)Theme.TYPE_META,muted());summary.setLineSpacing(0,1.25f);summary.setMaxLines(2);summary.setEllipsize(android.text.TextUtils.TruncateAt.END);texts.addView(summary);
        row.addView(texts,new LinearLayout.LayoutParams(0,-2,1f));
        SettingsUi.Chevron chevron=new SettingsUi.Chevron(activity);row.addView(chevron,new LinearLayout.LayoutParams(dp(24),dp(24)));
        LinearLayout.LayoutParams rowParams=new LinearLayout.LayoutParams(-1,-2);(homeTarget==null?home:homeTarget).addView(row,rowParams);
        row.setOnClickListener(v->open(index));
        LinearLayout content=new LinearLayout(activity);content.setOrientation(LinearLayout.VERTICAL);content.setVisibility(View.GONE);content.setPadding(0,0,0,dp(24));body.addView(content);
        pages.add(content);pageTitles.add(label);homeRows.add(row);homeNames.add(name);homeIcons.add(glyph);pageSummaries.add(summary);
        captions.add(summary);
        return content;
    }
    /** Puts the "NEW" chip on each new row, the collapsible card holding it and its home category. */
    private void markNew(){
        for(int i=0;i<pages.size();i++)if(markNew(pages.get(i)))addOrb(homeNames.get(i));
    }
    private boolean markNew(View view){
        if(view==quickMenuList)return false; // Reordering shortcuts is separate from the features they open.
        if(view instanceof ViewGroup){
            boolean any=false;ViewGroup g=(ViewGroup)view;
            for(int i=0;i<g.getChildCount();i++)any|=markNew(g.getChildAt(i));
            Object head=view.getTag(SettingsUi.TAG_SECTION_HEAD);
            if(any&&head instanceof ViewGroup){ViewGroup h=(ViewGroup)head;for(int i=0;i<h.getChildCount();i++)if(h.getChildAt(i) instanceof TextView){addOrb((TextView)h.getChildAt(i));break;}}
            return any;
        }
        if(!(view instanceof TextView)||view instanceof EditText||view instanceof Switch||captions.contains(view))return false;
        if(!NewFeatures.matches(((TextView)view).getText()))return false;
        addOrb((TextView)view);return true;
    }
    private void addOrb(TextView t){
        if(t instanceof SettingsUi.RowButton){((SettingsUi.RowButton)t).markNew();return;}
        if(!NewFeatures.marked(t.getText()))t.setText(NewFeatures.withChip(t.getText()));
    }
    /** Shown at the top of a page while some of its groups are hidden because the game has not reported support. */
    private void unavailableNote(LinearLayout owner,boolean needsBall){
        TextView note=caption(owner,I18n.t("set_unavailable"));
        (needsBall?ballNotes:summaryNotes).add(note);
    }
    /** Shows the home screen (index -1) or one category page, keeping the home scroll position for the way back. */
    private void open(int index){
        hideKeyboard();
        if(current<0&&index>=0)homeScroll=bodyScroll.getScrollY();
        clearQuery();
        current=index;refreshHome();
        results.setVisibility(View.GONE);
        home.setVisibility(index<0?View.VISIBLE:View.GONE);
        for(int i=0;i<pages.size();i++)pages.get(i).setVisibility(i==index?View.VISIBLE:View.GONE);
        searchBar.setVisibility(index<0?View.VISIBLE:View.GONE);
        set(title,index<0?EncounterCounter.title():pageTitles.get(index));
        backIcon.setVisibility(index<0?View.GONE:View.VISIBLE);
        // The theme toggle and version make room for the longer page titles; theme is also under Display & Performance.
        themeIcon.setVisibility(index<0?View.VISIBLE:View.GONE);versionLabel.setVisibility(index<0&&!shortWindow?View.VISIBLE:View.GONE);
        final int y=index<0?homeScroll:0;bodyScroll.post(()->bodyScroll.scrollTo(0,y));
    }

    SettingsPanel(Activity activity, Host host) {
        this.activity = activity; this.host = host;
        panel = new LinearLayout(activity); panel.setOrientation(LinearLayout.VERTICAL);
        // The settings panel is a full-screen modal: it consumes taps so the game behind it stays inert.
        panel.setClickable(true);
        // The column stops growing on tablets and stays centred instead of stretching rows across the screen.
        panel.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,orr,ob)->updateContentWidth());
        populate();
    }

    /** Clears per-build state so the whole body can be rebuilt in place after a language change. */
    private void resetScene(){
        pages.clear();homeRows.clear();pageTitles.clear();pageSummaries.clear();homeNames.clear();homeIcons.clear();
        rowLists.clear();captions.clear();groupHeads.clear();searchTargets.clear();searchSeen.clear();
        summaryGated.clear();ballGated.clear();spoofGated.clear();summaryNotes.clear();ballNotes.clear();
        quickMenuGrips.clear();languageChoices.clear();
        searchIndex=null;current=-1;homeScroll=0;searchQuery="";searchField=null;clearSearch=null;suppressSearch=false;lastContentWidth=-1;
        statsCard=null;updateRow=null;coords=null;speedReadout=null;homeStatus=null;homeDot=null;title=null;versionLabel=null;discord=null;
        searchBar=null;results=null;body=null;home=null;bodyScroll=null;updateTitle=null;updateDetail=null;
        darkSwitch=null;acrylicSwitch=null;iconsOnlySwitch=null;quickMenuList=null;cameraSample=null;interactionCapture=null;
        homeTarget=null;
    }

    /** Builds the whole settings body into the stable panel view. */
    private void populate(){
        resetScene();
        android.content.res.Configuration config=activity.getResources().getConfiguration();
        // Short windows (a phone in landscape) keep only the controls that navigate; version and
        // the community footer move out of the way so the scrolling body keeps a usable viewport.
        shortWindow=config.screenHeightDp>0&&config.screenHeightDp<480;
        int gutter=dp(SettingsUi.gutter(activity));
        panel.setPadding(gutter, dp(8), gutter, dp(12));
        panel.setBackgroundColor(Theme.bg());
        panel.removeAllViews();
        content = new LinearLayout(activity); content.setOrientation(LinearLayout.VERTICAL);
        panel.addView(content,new LinearLayout.LayoutParams(-1,-1));
        appliedLocale=I18n.activeTag(); appliedSetting=Control.uiLanguage();
        // Full-screen settings header: back (on a category page), title, theme and close controls.
        LinearLayout header = new LinearLayout(activity); header.setOrientation(LinearLayout.HORIZONTAL); header.setGravity(Gravity.CENTER_VERTICAL); header.setMinimumHeight(dp(56));
        backIcon = new BackIcon(activity); backIcon.setVisibility(View.GONE); header.addView(backIcon, new LinearLayout.LayoutParams(dp(48), dp(48)));
        backIcon.setOnClickListener(v -> open(-1));
        // Title and version stack so the title keeps its width on small phones.
        LinearLayout titles = new LinearLayout(activity); titles.setOrientation(LinearLayout.VERTICAL); titles.setGravity(Gravity.CENTER_VERTICAL);
        title = text("PGRazor", (int)Theme.TYPE_TITLE, ink()); title.setTypeface(Theme.medium()); title.setPadding(dp(4), 0, 0, 0);
        title.setMaxLines(2); title.setEllipsize(android.text.TextUtils.TruncateAt.END); title.setGravity(Gravity.CENTER_VERTICAL);
        titles.addView(title, new LinearLayout.LayoutParams(-1, -2));
        versionLabel = text(BuildVersion.NAME, (int)Theme.TYPE_MICRO, Theme.faint());
        versionLabel.setTypeface(Theme.mono());
        versionLabel.setSingleLine(true); versionLabel.setGravity(Gravity.CENTER_VERTICAL);
        versionLabel.setPadding(dp(4), dp(1), dp(6), 0);
        versionLabel.setContentDescription(I18n.format("version", BuildVersion.NAME));
        captions.add(versionLabel);
        titles.addView(versionLabel, new LinearLayout.LayoutParams(-2, -2));
        if(shortWindow)versionLabel.setVisibility(View.GONE);
        header.addView(titles, new LinearLayout.LayoutParams(0, -2, 1f));
        themeIcon = new ThemeIcon(activity); header.addView(themeIcon,new LinearLayout.LayoutParams(dp(48),dp(48)));
        themeIcon.setOnClickListener(v -> {Control.setDarkTheme(!Control.darkTheme());host.applyTheme();});
        closeIcon = new CloseIcon(activity); header.addView(closeIcon, new LinearLayout.LayoutParams(dp(48), dp(48)));
        content.addView(header);

        // Search sits at the top of Settings, above the scrolling body, so it is always one tap away.
        searchBar = new LinearLayout(activity); searchBar.setOrientation(LinearLayout.HORIZONTAL); searchBar.setGravity(Gravity.CENTER_VERTICAL);
        searchBar.setBackground(SettingsUi.fieldBackground(activity)); searchBar.setMinimumHeight(dp(48)); searchBar.setPadding(dp(12),0,dp(2),0);
        SettingsUi.SearchGlyph glass = new SettingsUi.SearchGlyph(activity);
        LinearLayout.LayoutParams glassParams=new LinearLayout.LayoutParams(dp(18),dp(18));glassParams.rightMargin=dp(10);searchBar.addView(glass,glassParams);
        searchField = new EditText(activity);
        searchField.setTag(SettingsUi.TAG_PLAIN_FIELD,Boolean.TRUE);
        searchField.setBackground(null);
        searchField.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, Theme.TYPE_BODY); searchField.setTextColor(ink()); searchField.setHintTextColor(Theme.faint());
        searchField.setIncludeFontPadding(false); searchField.setGravity(Gravity.CENTER_VERTICAL);
        searchField.setHint(I18n.t("search")); searchField.setSingleLine(true); searchField.setPadding(0,dp(8),0,dp(8)); searchField.setMinHeight(dp(48));
        searchField.setInputType(InputType.TYPE_CLASS_TEXT);
        searchField.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_SEARCH);
        searchField.setContentDescription(I18n.t("search_desc"));
        searchBar.addView(searchField,new LinearLayout.LayoutParams(0,-2,1f));
        clearSearch = new SettingsUi.ClearGlyph(activity); clearSearch.setVisibility(View.GONE);
        searchBar.addView(clearSearch,new LinearLayout.LayoutParams(dp(48),dp(48)));
        clearSearch.setOnClickListener(v -> searchField.setText(""));
        searchField.addTextChangedListener(new android.text.TextWatcher(){
            public void beforeTextChanged(CharSequence s,int start,int count,int after){}
            public void onTextChanged(CharSequence s,int start,int before,int count){}
            public void afterTextChanged(android.text.Editable s){if(!suppressSearch)applySearch(s.toString());}
        });
        LinearLayout.LayoutParams searchParams=new LinearLayout.LayoutParams(-1,-2);searchParams.bottomMargin=dp(12);content.addView(searchBar,searchParams);

        body = new LinearLayout(activity); body.setOrientation(LinearLayout.VERTICAL);
        bodyScroll = new ScrollView(activity); bodyScroll.setFillViewport(false); bodyScroll.setVerticalScrollBarEnabled(false);
        bodyScroll.addView(body, new ScrollView.LayoutParams(-1,-2));
        content.addView(bodyScroll, new LinearLayout.LayoutParams(-1,0,1));

        discord = text(I18n.t("discord"), (int)Theme.TYPE_META, accent());
        discord.setGravity(Gravity.CENTER); discord.setMinimumHeight(dp(44)); discord.setPadding(dp(8),dp(8),dp(8),dp(8));
        discord.setContentDescription(I18n.t("discord_desc"));
        discord.setClickable(true); discord.setFocusable(true);
        discord.setBackground(SettingsUi.pressable(activity));
        content.addView(discord, new LinearLayout.LayoutParams(-1,-2));
        if(shortWindow)discord.setVisibility(View.GONE);
        discord.setOnClickListener(v -> {
            try { activity.startActivity(new Intent(Intent.ACTION_VIEW, android.net.Uri.parse("https://discord.gg/9QqfkDSQX3"))); }
            catch (android.content.ActivityNotFoundException unavailable) {
                android.widget.Toast.makeText(activity, I18n.t("discord_unavailable"), android.widget.Toast.LENGTH_SHORT).show();
            }
        });

        // Home screen: the live telemetry card, then grouped category cards.
        home = new LinearLayout(activity); home.setOrientation(LinearLayout.VERTICAL); body.addView(home);
        buildUpdateRow();
        buildTelemetryCard();
        homeTarget=homeGroup(I18n.t("category_play"));
        buildLocationPage();
        buildCatchingPage();
        buildPokemonPage();
        buildGoPlusPage();
        buildBattlesPage();
        buildSocialPage();
        homeTarget=homeGroup(I18n.t("category_automation"));
        buildAutomationPage();
        buildEventsPage();
        homeTarget=homeGroup(I18n.t("category_app"));
        buildLanguagePage();
        buildDisplayPage();
        buildAccountsPage();   // last: its Diagnostics group collects status lines created by the pages above
        homeTarget=null;
        markNew();
        results = new LinearLayout(activity); results.setOrientation(LinearLayout.VERTICAL); results.setVisibility(View.GONE); body.addView(results);

        // Closing the full-screen settings panel simply returns to the game (or the quick menu on the next tap).
        closeIcon.setOnClickListener(v -> { hideKeyboard(); hide(); });
        applyLayoutDirection();
        updateContentWidth();
    }

    /** Applies left-to-right or right-to-left layout and text direction for the active locale. */
    private void applyLayoutDirection(){
        boolean rtl=I18n.isRtl(I18n.activeTag());
        int dir=rtl?View.LAYOUT_DIRECTION_RTL:View.LAYOUT_DIRECTION_LTR;
        int textDir=rtl?View.TEXT_DIRECTION_RTL:View.TEXT_DIRECTION_LTR;
        panel.setLayoutDirection(dir);
        panel.setTextDirection(textDir);
        if(content!=null){content.setLayoutDirection(dir);content.setTextDirection(textDir);}
    }

    /** Rebuilds the settings body right away when the language setting or resolved locale changes. */
    private void rebuildForLanguage(){
        if(rebuildingLanguage)return;
        rebuildingLanguage=true;
        try{
            int pageIndex=current;
            String query=searchField==null?"":searchField.getText().toString();
            // Drop the cached index and targets: their names/descriptions are in the old language.
            searchIndex=null;searchTargets.clear();searchSeen.clear();
            populate();
            applyTheme();
            if(pageIndex>=0&&pageIndex<pages.size())open(pageIndex);else open(-1);
            if(!query.trim().isEmpty()){
                suppressSearch=true;searchField.setText(query);suppressSearch=false;searchQuery="";applySearch(query);
            }
            refresh();
        }finally{rebuildingLanguage=false;}
    }

    private void updateContentWidth(){
        int width=panel.getWidth()-panel.getPaddingLeft()-panel.getPaddingRight();
        if(width<=0)return;
        int extra=Math.max(0,(width-dp(SettingsUi.contentMaxDp(activity)))/2);
        if(extra==lastContentWidth)return;
        lastContentWidth=extra;content.setPadding(extra,0,extra,0);
    }

    private void hideKeyboard(){
        try{
            android.view.inputmethod.InputMethodManager keyboard=(android.view.inputmethod.InputMethodManager)activity.getSystemService(Context.INPUT_METHOD_SERVICE);
            if(keyboard!=null&&searchField!=null)keyboard.hideSoftInputFromWindow(searchField.getWindowToken(),0);
            if(searchField!=null)searchField.clearFocus();
        }catch(RuntimeException ignored){}
    }

    private HomeList homeGroup(String label){
        TextView head=text(label,(int)Theme.TYPE_MICRO,Theme.faint());head.setTypeface(Theme.medium());
        LinearLayout.LayoutParams headParams=new LinearLayout.LayoutParams(-1,-2);headParams.topMargin=dp(22);headParams.bottomMargin=dp(8);headParams.leftMargin=dp(2);
        home.addView(head,headParams);
        HomeList list=new HomeList();home.addView(list);
        return list;
    }

    private static final String[][] TASK_LABELS={
        {"EZ Button Dailies","task_ez_dailies"},{"Shiny Sniper","task_shiny_sniper"},{"Shiny Scanner (Experimental)","task_shiny_scanner"},
        {"Auto-Raid","task_auto_raid"},{"Auto Rocket","task_auto_rocket"},{"Auto Max","task_auto_max"},{"Auto Gym","task_auto_gym"},
        {"PokéStop Tour","task_pokestop_tour"},{"Remote Gym Feeding","remote_gym_feeding"},{"Send & Open Gifts","task_send_open_gifts"},
        {"Friends","task_friends"},{"Trade","task_trade"},{"Mass Evolve","mass_evolve"},{"Mass Purify","mass_purify"}};
    private static String taskLabel(String label){for(String[] pair:TASK_LABELS)if(pair[0].equals(label))return I18n.t(pair[1]);return label;}
    private static String mapTapLabel(){int m=Math.max(0,Math.min(3,Control.mapTapMode()));String[] keys={"map_tap_none","map_tap_walk","map_tap_teleport","map_tap_walk_teleport"};return I18n.format("set_map_tap",I18n.t(keys[m]));}
    private static String throwGradeLabel(){int m=Math.max(0,Math.min(3,Control.throwRating()));String[] keys={"toggle_off","throw_rating_nice","throw_rating_great","throw_rating_excellent"};return I18n.format("throw_rating",I18n.t(keys[m]));}
    private static String throwVarietyLabel(){int m=Math.max(0,Math.min(3,Control.throwVariety()));String[] keys={"off","throw_variety_excellent_great","throw_variety_excellent_great_nice","throw_variety_all"};return I18n.format("throw_variety",I18n.t(keys[m]));}
    private static String leagueLabel(int i){String[] keys={"league_great","league_ultra","league_master"};return I18n.t(keys[Math.max(0,Math.min(2,i))]);}
    private static String ivMode(int mode){String[] modes={"","Lv · 15/14/12","Lv · IV","Lv · IV · 15/14/12","Lv · IV · 15/14/12 · PvP"};return mode<=0?"":modes[Math.min(mode,modes.length-1)];}

    private SessionStatsCard statsCard;
    private void buildTelemetryCard(){
        LinearLayout card=new LinearLayout(activity);card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(SettingsUi.cardBackground(activity));card.setTag(SettingsUi.TAG_CARD,Boolean.TRUE);card.setPadding(dp(14),dp(12),dp(14),dp(12));
        LinearLayout top=new LinearLayout(activity);top.setOrientation(LinearLayout.HORIZONTAL);top.setGravity(Gravity.CENTER_VERTICAL);
        homeDot=new SettingsUi.Dot(activity,Theme.success());top.addView(homeDot,new LinearLayout.LayoutParams(dp(8),dp(8)));
        homeStatus=text(I18n.t("set_starting"),(int)Theme.TYPE_META,muted());homeStatus.setSingleLine(true);homeStatus.setEllipsize(android.text.TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams statusParams=new LinearLayout.LayoutParams(0,-2,1f);statusParams.leftMargin=dp(8);top.addView(homeStatus,statusParams);
        speedReadout=text(I18n.format("speed_kmh",0.0),(int)Theme.TYPE_META,accent());speedReadout.setTypeface(Theme.mono());top.addView(speedReadout);
        card.addView(top);
        coords=text(String.format(Locale.US,"%.6f, %.6f",Control.engine.latitude,Control.engine.longitude),(int)Theme.TYPE_META,ink());coords.setTypeface(Theme.mono());coords.setLineSpacing(0,1.15f);coords.setMaxLines(2);coords.setEllipsize(android.text.TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams coordsParams=new LinearLayout.LayoutParams(-1,-2);coordsParams.topMargin=dp(8);card.addView(coords,coordsParams);
        home.addView(card);
        statsCard=new SessionStatsCard(activity);
        LinearLayout.LayoutParams statsParams=new LinearLayout.LayoutParams(-1,-2);statsParams.topMargin=dp(10);
        home.addView(statsCard.view(),statsParams);
    }

    private void buildLocationPage() {
        LinearLayout loc = page(MenuIcon.TELEPORT, I18n.t("page_location"));
        LinearLayout core = group(loc, I18n.t("set_location_movement"));
        locationSwitch=switchRow(core,I18n.t("location_spoofing"));locationSwitch.setChecked(Control.desiredEnabled());
        locationSwitch.setOnCheckedChangeListener((v,checked)->{if(checked==Control.desiredEnabled())return;host.releaseJoystick(true);if(!checked)stopTravelAutomation();Control.setLocationSpoofing(checked);host.refresh();});
        steeringStatus = caption(core, I18n.t("joystick_follows_camera"));
        travel(core, I18n.t("coordinates_speed"), host::editLocation);
        launch(core, I18n.t("worldmap_title"), host::openMap);
        joystickSwitch = switchRow(core, I18n.t("set_show_joystick")); joystickSwitch.setChecked(Control.joystickVisible());
        joystickSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.joystickVisible())return; host.setJoystickVisible(checked); });
        LinearLayout radiusRow=new LinearLayout(activity);radiusRow.setOrientation(LinearLayout.VERTICAL);radiusRow.setPadding(dp(10),dp(6),dp(6),dp(4));
        radiusRow.setTag(SettingsUi.TAG_SEARCH_ROW,I18n.t("joystick_radius"));
        LinearLayout radiusLine=new LinearLayout(activity);radiusLine.setOrientation(LinearLayout.HORIZONTAL);radiusLine.setGravity(Gravity.CENTER_VERTICAL);
        radiusLine.addView(text(I18n.t("joystick_radius"),14,ink()),new LinearLayout.LayoutParams(0,-2,1f));
        joystickRadiusValue=text(joystickRadiusLabel(),13,muted());joystickRadiusValue.setTypeface(Theme.mono());
        radiusLine.addView(joystickRadiusValue,new LinearLayout.LayoutParams(-2,-2));
        radiusRow.addView(radiusLine);
        joystickRadiusSlider=new SeekBar(activity);joystickRadiusSlider.setMax(Control.JOYSTICK_RADIUS_MAX-Control.JOYSTICK_RADIUS_MIN);
        joystickRadiusSlider.setContentDescription(I18n.t("joystick_radius"));
        joystickRadiusSlider.setProgress(displayedJoystickRadius()-Control.JOYSTICK_RADIUS_MIN);
        LinearLayout.LayoutParams radiusBarParams=new LinearLayout.LayoutParams(-1,dp(40));radiusBarParams.topMargin=dp(2);
        radiusRow.addView(joystickRadiusSlider,radiusBarParams);
        CheckBox scaleCheck=new CheckBox(activity);scaleCheck.setText(I18n.t("set_scale_with_ui"));scaleCheck.setChecked(Control.joystickScalesWithUi());
        joystickScaleCheck=scaleCheck;radiusRow.addView(scaleCheck);
        joystickRadiusSlider.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener(){
            public void onProgressChanged(SeekBar bar,int progress,boolean fromUser){
                if(!fromUser)return;
                int value=Control.JOYSTICK_RADIUS_MIN+progress;
                if(joystickRadiusValue!=null)set(joystickRadiusValue,I18n.format("dp_value",value));
                if(joystickScaleCheck!=null&&joystickScaleCheck.isChecked())joystickScaleCheck.setChecked(false);
                if(!joystickRadiusDragging){host.releaseJoystick(true);Control.setJoystickRadius(value);host.refresh();}
            }
            public void onStartTrackingTouch(SeekBar bar){joystickRadiusDragging=true;}
            public void onStopTrackingTouch(SeekBar bar){joystickRadiusDragging=false;host.releaseJoystick(true);Control.setJoystickRadius(Control.JOYSTICK_RADIUS_MIN+bar.getProgress());host.refresh();}
        });
        scaleCheck.setOnClickListener(v->{
            host.releaseJoystick(true);
            Control.setJoystickRadius(scaleCheck.isChecked()?Control.JOYSTICK_RADIUS_AUTO:(Control.JOYSTICK_RADIUS_MIN+joystickRadiusSlider.getProgress()));
            host.refresh();
        });
        joystickRadiusRow=radiusRow;core.addView(radiusRow);
        idleWalkSwitch = switchRow(core, I18n.t("idle_walking"));idleWalkSwitch.setChecked(Control.idleWalking());
        idleWalkSwitch.setOnCheckedChangeListener((v,checked)->{if(checked!=Control.idleWalking())Control.setIdleWalking(checked);});
        caption(core, I18n.t("idle_walk_caption"));
        spoofGated.add(joystickSwitch); spoofGated.add(idleWalkSwitch);
        caption(core, I18n.t("set_spoof_off_caption"));

        LinearLayout map = group(loc, I18n.t("group_game_map"));
        mapTap = button(mapTapLabel()); map.addView(mapTap);
        mapTap.setOnClickListener(v -> { Control.setMapTapMode((Control.mapTapMode()+1)%4); host.refresh(); });
        spawnSwitch = switchRow(map, I18n.t("spawn_booster")); spawnSwitch.setChecked(Control.spawnBooster());
        spawnSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.spawnBooster())return; Control.setSpawnBooster(spawnSwitch.isChecked()); });
        spawnStatus = caption(map, "");
        caption(map, I18n.t("set_spawn_caption"));

        LinearLayout overlays = group(loc, I18n.t("group_cooldown_time"));
        cooldownSwitch = switchRow(overlays, I18n.t("cooldown_overlay")); cooldownSwitch.setChecked(Control.cooldownOverlay());
        cooldownSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.cooldownOverlay())return; Control.setCooldownOverlay(cooldownSwitch.isChecked()); host.refresh(); });
        launch(overlays, I18n.t("cooldown_history"), () -> Cooldown.show(activity));
        skipTeleportSwitch = switchRow(overlays, I18n.t("skip_teleport_confirm")); skipTeleportSwitch.setChecked(Control.skipTeleportConfirm());
        skipTeleportSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.skipTeleportConfirm())return; Control.setSkipTeleportConfirm(checked); });
        localTimeSwitch = switchRow(overlays, I18n.t("show_local_time")); localTimeSwitch.setChecked(Control.localTimeOverlay());
        localTimeSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.localTimeOverlay())return; Control.setLocalTimeOverlay(localTimeSwitch.isChecked()); host.refresh(); });
        caption(overlays, I18n.t("set_spoofed_time_caption"));
        LinearLayout encounters = group(loc, I18n.t("group_encounter_counter"));
        encounterCounterSwitch = switchRow(encounters, I18n.t("count_encounters")); encounterCounterSwitch.setChecked(Control.encounterCounter());
        encounterCounterSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.encounterCounter())return; Control.setEncounterCounter(encounterCounterSwitch.isChecked()); host.refresh(); });
        encounterOverlaySwitch = switchRow(encounters, I18n.t("show_encounter_count")); encounterOverlaySwitch.setChecked(Control.encounterOverlay());
        encounterOverlaySwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.encounterOverlay())return; Control.setEncounterOverlay(encounterOverlaySwitch.isChecked()); host.refresh(); });
        caption(encounters, I18n.t("set_encounter_counter_caption"));
    }

    private void buildCatchingPage() {
        LinearLayout page = page(MenuIcon.CATCH, I18n.t("page_catching"));
        unavailableNote(page, true);

        // ----- Quick catch (gated by catch-summary support) -----
        LinearLayout quick = group(page, I18n.t("quick_catch")); summaryGated.add((View)quick.getParent());
        LinearLayout sumRow = new LinearLayout(activity); sumRow.setOrientation(LinearLayout.HORIZONTAL); sumRow.setGravity(Gravity.CENTER_VERTICAL); sumRow.setMinimumHeight(dp(SettingsUi.rowMinHeight(activity)));
        quickSummaryLabel = text("",(int)Theme.TYPE_BODY,ink()); sumRow.addView(quickSummaryLabel, new LinearLayout.LayoutParams(0,-2,1f));
        quickSummarySwitch = new Switch(activity); quickSummarySwitch.setContentDescription(I18n.t("quick_catch")); sumRow.addView(quickSummarySwitch, new LinearLayout.LayoutParams(-2,-2)); quick.addView(sumRow);
        quickSummarySwitch.setChecked(Control.quickSummaryEnabled());
        quickSummarySwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.quickSummaryEnabled())return; Control.setQuickSummaryEnabled(quickSummarySwitch.isChecked()); host.refresh(); });
        quickSummaryStatus = caption(quick, "");
        // Same row layout as Quick catch: a sibling setting, not a child of it.
        LinearLayout previewRow = new LinearLayout(activity); previewRow.setOrientation(LinearLayout.HORIZONTAL); previewRow.setGravity(Gravity.CENTER_VERTICAL); previewRow.setMinimumHeight(dp(SettingsUi.rowMinHeight(activity)));
        TextView previewLabel = text(I18n.t("catch_preview"),(int)Theme.TYPE_BODY,ink()); previewRow.addView(previewLabel, new LinearLayout.LayoutParams(0,-2,1f));
        catchPreviewSwitch = new Switch(activity); catchPreviewSwitch.setContentDescription(I18n.t("catch_preview")); previewRow.addView(catchPreviewSwitch, new LinearLayout.LayoutParams(-2,-2)); quick.addView(previewRow);
        catchPreviewSwitch.setChecked(Control.catchPreview());
        catchPreviewSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.catchPreview())return; Control.setCatchPreview(checked); host.refresh(); });

        // ----- Throws, ball choice and auto throw (gated by ball-animation support) -----
        LinearLayout throwC = group(page, I18n.t("group_throws")); ballGated.add((View)throwC.getParent());
        throwGrade = button(throwGradeLabel()); throwC.addView(throwGrade);
        throwGrade.setOnClickListener(v -> { Control.setThrowGrade((Control.throwRating()+1)%4); host.refresh(); });
        throwVariety = button(throwVarietyLabel()); throwC.addView(throwVariety);
        throwVariety.setOnClickListener(v -> { Control.setThrowVariety((Control.throwVariety()+1)%4); host.refresh(); });
        caption(throwC, I18n.t("set_throw_variety_caption"));
        curveSwitch = switchRow(throwC, I18n.t("always_curveball")); curveSwitch.setChecked(Control.throwCurve());
        curveSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.throwCurve())return; Control.setThrowCurve(curveSwitch.isChecked()); host.refresh(); });
        alwaysHitSwitch = switchRow(throwC, I18n.t("always_hit")); alwaysHitSwitch.setChecked(Control.throwAlwaysHit());
        alwaysHitSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.throwAlwaysHit())return; Control.setThrowAlwaysHit(alwaysHitSwitch.isChecked()); host.refresh(); });
        arSwitch = switchRow(throwC, I18n.t("ar_throw_bonus")); arSwitch.setChecked(Control.throwAr());
        arSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.throwAr())return; Control.setThrowAr(arSwitch.isChecked()); host.refresh(); });
        blockNonShinySwitch = switchRow(throwC, I18n.t("block_non_shiny")); blockNonShinySwitch.setChecked(Control.blockNonShiny());
        blockNonShinySwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.blockNonShiny())return; Control.setBlockNonShiny(checked); host.refresh(); });

        LinearLayout ballC = group(page, I18n.t("group_catch_chance_ball")); ballGated.add((View)ballC.getParent());
        catchChanceSwitch = switchRow(ballC, I18n.t("show_catch_chance")); catchChanceSwitch.setChecked(Control.catchChanceShown());
        catchChanceSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.catchChanceShown())return; Control.setCatchChanceShown(checked); host.refresh(); });
        autoBallSwitch = switchRow(ballC, I18n.t("auto_ball")); autoBallSwitch.setChecked(Control.autoBall());
        autoBallSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.autoBall())return; Control.setAutoBall(checked); host.refresh(); });
        autoBallTarget = button(I18n.format("auto_ball_target",Control.autoBallTarget())); ballC.addView(autoBallTarget);
        autoBallTarget.setOnClickListener(v -> {
            int[] targets=Control.AUTO_BALL_TARGETS;int next=targets[0];
            for(int i=0;i<targets.length;i++)if(targets[i]==Control.autoBallTarget()){next=targets[(i+1)%targets.length];break;}
            Control.setAutoBallTarget(next); host.refresh(); });
        caption(ballC, I18n.t("set_catch_chance_caption"));

        LinearLayout autoC = group(page, I18n.t("auto_throw")); ballGated.add((View)autoC.getParent());
        autoThrowSwitch = switchRow(autoC, I18n.t("auto_throw")); autoThrowSwitch.setChecked(Control.autoThrow());
        autoThrowSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.autoThrow())return; Control.setAutoThrow(autoThrowSwitch.isChecked()); host.refresh(); });
        autoThrowMapSwitch = switchRow(autoC, I18n.t("catch_on_map"));
        autoThrowMapSwitch.setChecked(Control.autoThrowOnMap());
        autoThrowMapSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.autoThrowOnMap())return; Control.setAutoThrowOnMap(checked); host.refresh(); });
        areaCatch = button(areaCatchLabel()); autoC.addView(areaCatch);
        areaCatch.setOnClickListener(v -> {
            int[] radii=Control.AREA_CATCH_RADII;int next=radii[0];
            for(int i=0;i<radii.length;i++)if(radii[i]==Control.areaCatch()){next=radii[(i+1)%radii.length];break;}
            Control.setAreaCatch(next); host.refresh(); });
        quickBallStatus = caption(autoC, "");

        LinearLayout berryC = group(page, I18n.t("group_berries")); summaryGated.add((View)berryC.getParent());
        berrySwitch = switchRow(berryC, I18n.t("catch_berries_overlay")); berrySwitch.setChecked(Control.encounterBerryEnabled());
        berrySwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.encounterBerryEnabled())return; Control.setEncounterBerryEnabled(berrySwitch.isChecked()); host.refresh(); });
        berryPicker = new BerryPriorityPicker(activity, host::refresh);
        berryPriority = button(I18n.format("berry_priority",BerryPriorityPicker.summary())); berryC.addView(berryPriority);
        berryPriority.setOnClickListener(v -> berryPicker.show());
        buildStopsAndItems(page);
    }

    private static String areaCatchLabel(){int m=Control.areaCatch();return I18n.format("area_catch",m==0?I18n.t("off"):I18n.format("area_catch_meters",m));}

    /**
     * I18n.t("keep_iv_at_or_above") row: the label and a number field on one line, the 0..100 slider under
     * them. The slider saves when it is released (or moved by keys); the field saves on Done or when
     * it loses focus, so a half-typed "9" never becomes the cutoff while a catch is being transferred.
     */
    private void keepIvRow(LinearLayout owner){
        LinearLayout row=new LinearLayout(activity);row.setOrientation(LinearLayout.VERTICAL);row.setPadding(dp(10),dp(6),dp(6),dp(4));
        row.setTag(SettingsUi.TAG_SEARCH_ROW,I18n.t("keep_iv_at_or_above"));
        LinearLayout line=new LinearLayout(activity);line.setOrientation(LinearLayout.HORIZONTAL);line.setGravity(Gravity.CENTER_VERTICAL);
        TextView label=text(I18n.t("keep_iv_at_or_above"),(int)Theme.TYPE_BODY,ink());line.addView(label,new LinearLayout.LayoutParams(0,-2,1f));
        EditText field=new EditText(activity);field.setInputType(InputType.TYPE_CLASS_NUMBER);field.setSingleLine(true);field.setGravity(Gravity.CENTER);
        field.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP,Theme.TYPE_BODY);field.setIncludeFontPadding(false);
        field.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(3)});field.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_DONE);
        field.setContentDescription(I18n.t("keep_iv_desc"));field.setSelectAllOnFocus(true);
        line.addView(field,new LinearLayout.LayoutParams(dp(80),dp(44)));
        TextView unit=text("%",(int)Theme.TYPE_BODY,muted());unit.setPadding(dp(6),0,dp(4),0);line.addView(unit,new LinearLayout.LayoutParams(-2,-2));
        row.addView(line);
        SeekBar slider=new SeekBar(activity);slider.setMax(100);slider.setContentDescription(I18n.t("keep_iv_at_or_above"));
        LinearLayout.LayoutParams sliderParams=new LinearLayout.LayoutParams(-1,dp(40));sliderParams.topMargin=dp(2);row.addView(slider,sliderParams);
        transferKeepIvRow=row;transferKeepIvSlider=slider;transferKeepIvField=field;
        slider.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener(){
            public void onProgressChanged(SeekBar bar,int value,boolean fromUser){
                if(!fromUser)return;
                set(field,String.valueOf(value));
                if(!transferKeepIvDragging){Control.setTransferKeepIv(value);host.refresh();}
            }
            public void onStartTrackingTouch(SeekBar bar){transferKeepIvDragging=true;}
            public void onStopTrackingTouch(SeekBar bar){transferKeepIvDragging=false;Control.setTransferKeepIv(bar.getProgress());host.refresh();}
        });
        field.setOnEditorActionListener((v,action,event)->{
            if(action!=android.view.inputmethod.EditorInfo.IME_ACTION_DONE)return false;
            commitKeepIvField();field.clearFocus();
            android.view.inputmethod.InputMethodManager ime=(android.view.inputmethod.InputMethodManager)activity.getSystemService(Context.INPUT_METHOD_SERVICE);
            if(ime!=null)ime.hideSoftInputFromWindow(field.getWindowToken(),0);
            return true;
        });
        field.setOnFocusChangeListener((v,focused)->{if(!focused)commitKeepIvField();});
        owner.addView(row);
        showKeepIv(true);
    }
    /** I18n.t("keep_level_at_or_above") row: the label and a 0..50 number field (0 is off), saved on Done or when it loses focus. */
    private void keepLevelRow(LinearLayout owner){
        LinearLayout line=new LinearLayout(activity);line.setOrientation(LinearLayout.HORIZONTAL);line.setGravity(Gravity.CENTER_VERTICAL);line.setPadding(dp(10),dp(6),dp(6),dp(4));
        line.setTag(SettingsUi.TAG_SEARCH_ROW,I18n.t("keep_level_at_or_above"));
        TextView label=text(I18n.t("keep_level_at_or_above"),14,ink());line.addView(label,new LinearLayout.LayoutParams(0,-2,1f));
        EditText field=new EditText(activity);field.setInputType(InputType.TYPE_CLASS_NUMBER);field.setSingleLine(true);field.setGravity(Gravity.CENTER);
        field.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(2)});field.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_DONE);
        field.setContentDescription(I18n.t("keep_level_desc"));field.setSelectAllOnFocus(true);
        line.addView(field,new LinearLayout.LayoutParams(dp(72),dp(44)));
        TextView spacer=text("%",14,muted());spacer.setPadding(dp(6),0,dp(4),0);spacer.setVisibility(View.INVISIBLE);line.addView(spacer,new LinearLayout.LayoutParams(-2,-2));
        transferKeepLevelRow=line;transferKeepLevelField=field;
        field.setOnEditorActionListener((v,action,event)->{
            if(action!=android.view.inputmethod.EditorInfo.IME_ACTION_DONE)return false;
            commitKeepLevelField();field.clearFocus();
            android.view.inputmethod.InputMethodManager ime=(android.view.inputmethod.InputMethodManager)activity.getSystemService(Context.INPUT_METHOD_SERVICE);
            if(ime!=null)ime.hideSoftInputFromWindow(field.getWindowToken(),0);
            return true;
        });
        field.setOnFocusChangeListener((v,focused)->{if(!focused)commitKeepLevelField();});
        owner.addView(line);
        showKeepLevel(true);
    }
    private void commitKeepLevelField(){
        if(transferKeepLevelField==null)return;
        int value=-1;try{value=Integer.parseInt(transferKeepLevelField.getText().toString().trim());}catch(NumberFormatException ignored){}
        if(Control.validTransferKeepLevel(value))Control.setTransferKeepLevel(value);
        showKeepLevel(true);host.refresh();
    }
    private void showKeepLevel(boolean force){
        if(transferKeepLevelField==null)return;
        if(force||!transferKeepLevelField.hasFocus())set(transferKeepLevelField,String.valueOf(Control.transferKeepLevel()));
    }
    /** Saves a typed cutoff; an empty or out-of-range entry snaps back to the saved value. */
    private void commitKeepIvField(){
        if(transferKeepIvField==null)return;
        String typed=transferKeepIvField.getText().toString().trim();int value=-1;
        try{value=Integer.parseInt(typed);}catch(NumberFormatException ignored){}
        if(Control.validTransferKeepIv(value))Control.setTransferKeepIv(value);
        showKeepIv(true);host.refresh();
    }
    /** Mirrors the saved cutoff into the row; leaves a field being typed in or a slider being dragged alone. */
    private void showKeepIv(boolean force){
        if(transferKeepIvSlider==null)return;
        int value=Control.transferKeepIv();
        if((force||!transferKeepIvDragging)&&transferKeepIvSlider.getProgress()!=value)transferKeepIvSlider.setProgress(value);
        // While the slider is held, the field shows the slider's unsaved value, not the saved one.
        if(force||(!transferKeepIvDragging&&!transferKeepIvField.hasFocus()))set(transferKeepIvField,String.valueOf(value));
    }

    /** A non-negative reserve field; invalid entries snap back to the saved value. */
    private LinearLayout reserveRow(LinearLayout owner,String label,boolean dust){
        LinearLayout line=new LinearLayout(activity);line.setOrientation(LinearLayout.HORIZONTAL);line.setGravity(Gravity.CENTER_VERTICAL);line.setPadding(dp(10),dp(6),dp(6),dp(4));
        line.setTag(SettingsUi.TAG_SEARCH_ROW,label);
        line.addView(text(label,14,ink()),new LinearLayout.LayoutParams(0,-2,1f));
        EditText field=new EditText(activity);field.setInputType(InputType.TYPE_CLASS_NUMBER);field.setSingleLine(true);field.setGravity(Gravity.CENTER);
        field.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(10)});field.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_DONE);
        field.setContentDescription(I18n.format("reserve_desc",label));field.setSelectAllOnFocus(true);
        line.addView(field,new LinearLayout.LayoutParams(dp(110),dp(44)));
        if(dust)autoPurifyDustField=field;else autoPurifyCandyField=field;
        field.setOnEditorActionListener((v,action,event)->{
            if(action!=android.view.inputmethod.EditorInfo.IME_ACTION_DONE)return false;
            commitReserveField(dust);field.clearFocus();
            android.view.inputmethod.InputMethodManager ime=(android.view.inputmethod.InputMethodManager)activity.getSystemService(Context.INPUT_METHOD_SERVICE);
            if(ime!=null)ime.hideSoftInputFromWindow(field.getWindowToken(),0);
            return true;
        });
        field.setOnFocusChangeListener((v,focused)->{if(!focused)commitReserveField(dust);});
        owner.addView(line);
        return line;
    }
    private void commitReserveField(boolean dust){
        EditText field=dust?autoPurifyDustField:autoPurifyCandyField;
        if(field==null)return;
        long value=-1;try{value=Long.parseLong(field.getText().toString().trim());}catch(NumberFormatException ignored){}
        if(Control.validAutoPurifyReserve(value)){if(dust)Control.setAutoPurifyDustReserve(value);else Control.setAutoPurifyCandyReserve(value);}
        refreshAutoPurify(true);host.refresh();
    }
    private void refreshAutoPurify(boolean force){
        if(autoPurifySwitch==null)return;
        autoPurifySwitch.setChecked(Control.autoPurifyEnabled());
        autoPurifyHighIvSwitch.setChecked(Control.autoPurifySkipHighIv());
        autoPurifyPvpSwitch.setChecked(Control.autoPurifySkipPvp());
        if(force||!autoPurifyDustField.hasFocus())set(autoPurifyDustField,String.valueOf(Control.autoPurifyDustReserve()));
        if(force||!autoPurifyCandyField.hasFocus())set(autoPurifyCandyField,String.valueOf(Control.autoPurifyCandyReserve()));
        String state=Control.autoPurifyStatus();
        if(Control.autoPurifyEnabled()&&!Control.autoPurifyReady())state=I18n.t("waiting_game_ready");
        status(autoPurifyStatus,state);
    }

    private void buildPokemonPage() {
        LinearLayout page = page(MenuIcon.BOX, I18n.t("page_pokemon"));
        unavailableNote(page, false);

        // ----- Transfer on catch (gated by catch-summary support) -----
        LinearLayout transfer = plain(page); summaryGated.add(transfer);
        LinearLayout txC = group(transfer, I18n.t("group_transfer_on_catch"));
        autoTransferSwitch = switchRow(txC, I18n.t("transfer_new_catches")); autoTransferSwitch.setChecked(Control.autoTransferEnabled());
        autoTransferSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.autoTransferEnabled())return; Control.setAutoTransferEnabled(autoTransferSwitch.isChecked()); host.refresh(); });
        keepIvRow(txC);
        keepLevelRow(txC);
        caption(txC, I18n.t("set_transfer_caption"));
        transferStatus = caption(txC, "");

        LinearLayout keepC = group(transfer, I18n.t("group_always_keep"));
        // Indexed by protection bit; costume (7), shadow (8), Dynamax (9), Gigantamax (10), raid (11) and research (12) are listed next to event.
        String[] protections={I18n.t("protect_legendary"),I18n.t("protect_shiny"),I18n.t("protect_event"),I18n.t("protect_background"),I18n.t("protect_xxs"),I18n.t("protect_xxl"),I18n.t("protect_zero_iv"),I18n.t("protect_costume"),I18n.t("protect_shadow"),I18n.t("protect_dynamax"),I18n.t("protect_gigantamax"),I18n.t("protect_raid"),I18n.t("protect_research")};
        for(int i:new int[]{0,1,2,7,8,9,10,11,12,3,4,5,6}){final int bit=1<<i;CheckBox box=new CheckBox(activity);box.setText(protections[i]);box.setChecked((Control.transferProtect()&bit)!=0);transferProtection[i]=box;keepC.addView(box);
            box.setOnClickListener(v->Control.setTransferProtect(box.isChecked()?Control.transferProtect()|bit:Control.transferProtect()&~bit));}
        transferKeepList = button(I18n.t("custom_keep_list")); keepC.addView(transferKeepList);
        transferKeepList.setOnClickListener(v -> TransferKeepDialog.show(activity, host::refresh));
        transferOverlaySwitch = switchRow(keepC, I18n.t("keep_all_overlay_button")); transferOverlaySwitch.setChecked(Control.transferOverlayEnabled());
        transferOverlaySwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.transferOverlayEnabled())return; Control.setTransferOverlayEnabled(transferOverlaySwitch.isChecked()); host.refresh(); });
        caption(keepC, I18n.t("set_keep_caption"));

        LinearLayout pvpC = group(transfer, I18n.t("group_keep_pvp"));
        // One row per league: its switch, then the rank it keeps (tap to cycle).
        for(int i=0;i<3;i++){final int league=i;
            LinearLayout row=new LinearLayout(activity);row.setOrientation(LinearLayout.HORIZONTAL);row.setGravity(Gravity.CENTER_VERTICAL);row.setMinimumHeight(dp(SettingsUi.rowMinHeight(activity)));
            TextView label=text(I18n.format("keep_league_ivs",leagueLabel(i)),(int)Theme.TYPE_BODY,ink());label.setLineSpacing(0,1.2f);row.addView(label,new LinearLayout.LayoutParams(0,-2,1f));
            Button rank=button(I18n.format("pvp_top",Control.pvpRank(i)));pvpRank[i]=rank;row.addView(rank,new LinearLayout.LayoutParams(-2,-2));
            Switch sw=new Switch(activity);sw.setContentDescription(I18n.format("keep_league_ivs",leagueLabel(i)));sw.setChecked(Control.pvpKeep(i));pvpKeep[i]=sw;
            LinearLayout.LayoutParams swParams=new LinearLayout.LayoutParams(-2,-2);swParams.leftMargin=dp(8);row.addView(sw,swParams);
            sw.setOnCheckedChangeListener((v,checked)->{if(checked==Control.pvpKeep(league))return;Control.setPvpKeep(league,checked);host.refresh();});
            rank.setOnClickListener(v->{
                int[] ranks=Control.PVP_RANKS;int next=ranks[0];
                for(int j=0;j<ranks.length;j++)if(ranks[j]==Control.pvpRank(league)){next=ranks[(j+1)%ranks.length];break;}
                Control.setPvpRank(league,next);host.refresh();});
            pvpC.addView(row);}
        caption(pvpC, I18n.format("set_pvp_caption",Control.PVP_META));

        LinearLayout evolveC = group(transfer, I18n.t("evolve_before_transfer"));
        evolveTransferSwitch = switchRow(evolveC, I18n.t("evolve_before_transfer"));
        evolveTransferSwitch.setChecked(Control.evolveTransferEnabled());
        evolveTransferSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.evolveTransferEnabled())return; Control.setEvolveTransferEnabled(evolveTransferSwitch.isChecked()); host.refresh(); });
        evolveTransferStages = button(I18n.format("evolve_stages",I18n.t("evolve_once"))); evolveC.addView(evolveTransferStages);
        evolveTransferStages.setOnClickListener(v -> { Control.setEvolveTransferStages(Control.evolveTransferStages()==2?1:2); host.refresh(); });
        // Tap to cycle: No limit, 12, 25, 50, 100, 200 candy per evolution.
        evolveTransferMaxCandy = button(I18n.format("evolve_max_candy",I18n.t("evolve_no_limit"))); evolveC.addView(evolveTransferMaxCandy);
        evolveTransferMaxCandy.setOnClickListener(v -> { int[] c=Control.EVOLVE_TRANSFER_MAX_CANDY;int i=0;while(i<c.length&&c[i]!=Control.evolveTransferMaxCandy())i++;Control.setEvolveTransferMaxCandy(c[(i+1)%c.length]); host.refresh(); });
        evolveTransferMode = button(I18n.format("evolve_applies",I18n.t("evolve_current_rules"))); evolveC.addView(evolveTransferMode);
        evolveTransferMode.setOnClickListener(v -> { Control.setEvolveTransferMode(Control.evolveTransferMode()==1?0:1); host.refresh(); });
        evolveTransferList = button(I18n.t("selected_species")); evolveC.addView(evolveTransferList);
        evolveTransferList.setOnClickListener(v -> TransferKeepDialog.show(activity, I18n.t("selected_species"), I18n.t("species_selected_label"), Control::evolveTransferSpecies, Control::setEvolveTransferSpecies, host::refresh));
        caption(evolveC, I18n.t("set_evolve_caption"));

        // ----- IV display: the encounter, Pokemon details and storage list IV overlays -----
        LinearLayout iv = group(page, I18n.t("group_iv_display"));
        // One button per screen; each tap moves to the next format, with Off between the last and first.
        ivCatchMode = button(""); iv.addView(ivCatchMode);
        ivCatchMode.setOnClickListener(v -> { Control.setIvCatchMode(Control.nextIvMode(Control.ivCatchMode())); host.refresh(); });
        ivOwnedMode = button(""); iv.addView(ivOwnedMode);
        ivOwnedMode.setOnClickListener(v -> { Control.setIvOwnedMode(Control.nextIvMode(Control.ivOwnedMode())); host.refresh(); });
        storageIv = button(storageIvLabel()); iv.addView(storageIv);
        storageIv.setOnClickListener(v -> { Control.setStorageIvMode(Control.nextIvMode(Control.storageIvMode())); host.refresh(); });
        ivStatus = caption(iv, "");

        LinearLayout purify = group(page, I18n.t("group_auto_purify"));
        autoPurifySwitch = switchRow(purify, I18n.t("auto_purify_switch"));
        autoPurifySwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.autoPurifyEnabled())return; Control.setAutoPurifyEnabled(checked); host.refresh(); });
        autoPurifyHighIvSwitch = switchRow(purify, I18n.t("skip_high_iv"));
        autoPurifyHighIvSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.autoPurifySkipHighIv())return; Control.setAutoPurifySkipHighIv(checked); host.refresh(); });
        autoPurifyPvpSwitch = switchRow(purify, I18n.t("skip_pvp_relevant"));
        autoPurifyPvpSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.autoPurifySkipPvp())return; Control.setAutoPurifySkipPvp(checked); host.refresh(); });
        autoPurifyDustRow = reserveRow(purify, I18n.t("keep_stardust"), true);
        autoPurifyCandyRow = reserveRow(purify, I18n.t("keep_candy"), false);
        autoPurifyStatus = caption(purify, "");
        caption(purify, I18n.t("set_purify_caption"));
        refreshAutoPurify(true);

        LinearLayout tools = group(page, I18n.t("group_tools"));
        launch(tools, I18n.t("mass_evolve"), () -> BatchEvolutionSettings.show(activity));
        launch(tools, I18n.t("mass_purify"), () -> BatchPurifySettings.show(activity));
        launch(tools, I18n.t("export_owned_pokemon"), () -> PokemonDumpSettings.request(activity));
        bulkTransferSwitch = switchRow(tools, I18n.t("bulk_transfer")); bulkTransferSwitch.setChecked(Control.bulkTransferSpecials());
        bulkTransferSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.bulkTransferSpecials())return; Control.setBulkTransferSpecials(checked); host.refresh(); });
    }

    private void buildGoPlusPage() {
        LinearLayout page = page(MenuIcon.BAG, I18n.t("page_autopilot"));
        unavailableNote(page, false);

        LinearLayout vgpC=group(page,I18n.t("page_autopilot"));
        vgpSwitch=switchRow(vgpC,I18n.t("autopilot_button"));vgpSwitch.setChecked(Control.vgpOverlay());
        vgpSwitch.setOnCheckedChangeListener((b,checked)->{if(checked!=Control.vgpOverlay())Control.setVgpOverlay(checked);host.refresh();});
        vgpStatusToggle=new CheckBox(activity);vgpStatusToggle.setText(I18n.t("autopilot_status"));vgpStatusToggle.setContentDescription(I18n.t("autopilot_status_desc"));vgpStatusToggle.setChecked(Control.vgpStatusOverlay());vgpC.addView(vgpStatusToggle);
        vgpStatusToggle.setOnClickListener(v->{Control.setVgpStatusOverlay(vgpStatusToggle.isChecked());host.refresh();});
        String[] vgpLabels={I18n.t("vgp_nearby_pokemon"),I18n.t("vgp_nearby_pokestops"),I18n.t("vgp_push_notifications"),I18n.t("vgp_nearby_power_spots")};
        for(int i=0;i<vgpChoices.length;i++){final int bit=1<<i;CheckBox box=new CheckBox(activity);box.setText(vgpLabels[i]);box.setChecked((Control.vgpOptionsSetting()&bit)!=0);vgpChoices[i]=box;vgpC.addView(box);
            box.setOnClickListener(v->{Control.setVgpOptions(box.isChecked()?Control.vgpOptionsSetting()|bit:Control.vgpOptionsSetting()&~bit);
                if(bit==4&&box.isChecked()&&Build.VERSION.SDK_INT>=33&&activity.checkSelfPermission("android.permission.POST_NOTIFICATIONS")!=android.content.pm.PackageManager.PERMISSION_GRANTED)activity.requestPermissions(new String[]{"android.permission.POST_NOTIFICATIONS"},7301);
            });
        }
        vgpCooldownStop=new CheckBox(activity);vgpCooldownStop.setText(I18n.t("vgp_stop_cooldown"));vgpCooldownStop.setContentDescription(I18n.t("vgp_stop_cooldown_desc"));vgpCooldownStop.setChecked(Control.vgpStopOnCooldown());vgpC.addView(vgpCooldownStop);
        vgpCooldownStop.setOnClickListener(v->{if(vgpCooldownStop.isChecked()!=Control.vgpStopOnCooldown())Control.setVgpStopOnCooldown(vgpCooldownStop.isChecked());host.refresh();});
        vgpTimer=new android.widget.Button(activity);vgpTimer.setText(timerLabel());((android.widget.Button)vgpTimer).setAllCaps(false);vgpC.addView(vgpTimer);
        vgpTimer.setOnClickListener(v->{int[] all=Control.VGP_TIMER_MINUTES;int next=all[0];
            for(int i=0;i<all.length;i++)if(all[i]==Control.vgpTimerMinutes()){next=all[(i+1)%all.length];break;}
            Control.setVgpTimerMinutes(next);NewFeatures.setLabel(vgpTimer,timerLabel());host.refresh();});
        vgpStatus=caption(vgpC,Control.vgpStatus());
        smartRefresh=SmartCatchSettings.populate(activity,vgpC);
    }

    /** PokéStops, Routes, Items and Boosts: the end of the Catch & Collect page. */
    private void buildStopsAndItems(LinearLayout page) {
        LinearLayout stops = group(page, I18n.t("group_pokestops")); summaryGated.add((View)stops.getParent());
        quickSpinSwitch = switchRow(stops, I18n.t("quick_spin")); quickSpinSwitch.setChecked(Control.quickSpinEnabled());
        quickSpinSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.quickSpinEnabled())return; Control.setQuickSpinEnabled(quickSpinSwitch.isChecked()); });
        quickSpinStatus = caption(stops, "");
        radiusSpinSwitch = switchRow(stops, I18n.t("area_spin")); radiusSpinSwitch.setChecked(Control.radiusSpin());
        radiusSpinSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.radiusSpin())return; Control.setRadiusSpin(checked); });
        showRewardsSwitch = switchRow(stops, I18n.t("show_rewards")); showRewardsSwitch.setChecked(Control.showRewards());
        showRewardsSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.showRewards())return; Control.setShowRewards(checked); });
        caption(stops, I18n.t("set_show_rewards_caption"));

        LinearLayout routesC = group(page, I18n.t("group_routes")); summaryGated.add((View)routesC.getParent());
        routeGiftSwitch = switchRow(routesC, I18n.t("mateo_exchange")); routeGiftSwitch.setChecked(Control.routeGiftExchange());
        routeGiftSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.routeGiftExchange())return; Control.setRouteGiftExchange(checked); });
        caption(routesC, I18n.t("set_mateo_caption"));

        // ----- Inventory (opens its modal directly) -----
        LinearLayout itemsC = group(page, I18n.t("group_items")); summaryGated.add((View)itemsC.getParent());
        itemSettings = button(I18n.t("auto_transfer_items")); itemsC.addView(itemSettings); itemSettings.setOnClickListener(v -> showItemSettings());
        itemStatus = caption(itemsC, "");

        // ----- Boosts: use one whenever it is not running -----
        LinearLayout boostC = group(page, I18n.t("group_boosts")); summaryGated.add((View)boostC.getParent());
        luckyEggSwitch = switchRow(boostC, I18n.t("auto_lucky_egg")); luckyEggSwitch.setChecked(Control.autoLuckyEgg());
        luckyEggSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.autoLuckyEgg())return; Control.setAutoLuckyEgg(checked); host.refresh(); });
        starPieceSwitch = switchRow(boostC, I18n.t("auto_star_piece")); starPieceSwitch.setChecked(Control.autoStarPiece());
        starPieceSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.autoStarPiece())return; Control.setAutoStarPiece(checked); host.refresh(); });
    }

    private void buildBattlesPage() {
        LinearLayout page = page(MenuIcon.BATTLE, I18n.t("page_battles"));
        unavailableNote(page, false);
        LinearLayout battleC = plain(page); summaryGated.add(battleC);
        LinearLayout all = group(battleC, I18n.t("group_all_battles"));
        buildSmartBattle(all);
        buildHealing(all);

        // ----- Team Rocket -----
        LinearLayout rocketC = group(battleC, I18n.t("group_team_rocket"));
        String[] rocketLabels={I18n.t("battle_auto_quick"),I18n.t("battle_auto_charged"),I18n.t("battle_auto_shield")};
        for(int i=0;i<3;i++){final int bit=1<<i;CheckBox box=new CheckBox(activity);box.setText(rocketLabels[i]);box.setChecked((Control.rocketOptionsSetting()&bit)!=0);rocketChoices[i]=box;rocketC.addView(box);
            box.setOnClickListener(v->Control.setRocketOptions(box.isChecked()?Control.rocketOptionsSetting()|bit:Control.rocketOptionsSetting()&~bit));}
        caption(rocketC, I18n.t("set_rocket_caption"));
        rocketStatus = caption(rocketC, "");
        travel(rocketC, I18n.t("task_auto_rocket"), () -> AutoRocketDialog.show(activity));

        LinearLayout gymC = group(battleC, I18n.t("group_gyms"));
        launch(gymC, I18n.t("gym_slotter"), () -> GymAutomationSettings.show(activity));
        battleChoice(gymC,2,I18n.t("battle_auto_quick"));
        battleChoice(gymC,3,I18n.t("battle_auto_charged"));
        battleChoice(gymC,8,I18n.t("battle_auto_dodge"));
        gymRepeatSwitch = switchRow(gymC, I18n.t("gym_repeat")); gymRepeatSwitch.setChecked(Control.gymRepeatSetting());
        gymRepeatSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.gymRepeatSetting())return; Control.setGymRepeatEnabled(checked); });
        caption(gymC, I18n.t("set_gym_repeat_caption"));
        launch(gymC, I18n.t("remote_gym_feeding"), () -> AutomationPanel.showRemoteFeed(activity));

        LinearLayout raidC = group(battleC, I18n.t("group_raids"));
        battleChoice(raidC,0,I18n.t("battle_auto_quick"));
        battleChoice(raidC,1,I18n.t("battle_auto_charged"));
        battleChoice(raidC,7,I18n.t("battle_auto_dodge"));
        raidPremiumSwitch = switchRow(raidC, I18n.t("raid_premium_catch")); raidPremiumSwitch.setChecked(Control.raidPremiumCatch());
        raidPremiumSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.raidPremiumCatch())return; Control.setRaidPremiumCatch(checked); });
        caption(raidC, I18n.t("set_raid_premium_caption"));
        travel(raidC, I18n.t("task_auto_raid"), () -> AutoRaidDialog.show(activity));

        LinearLayout maxC = group(battleC, I18n.t("group_dynamax"));
        battleChoice(maxC,4,I18n.t("battle_auto_quick"));
        battleChoice(maxC,5,I18n.t("battle_auto_charged"));
        battleChoice(maxC,6,I18n.t("battle_auto_max"));
        battleChoice(maxC,9,I18n.t("battle_auto_dodge"));
        caption(maxC,I18n.t("set_dynamax_caption"));
        travel(maxC, I18n.t("task_auto_max"), () -> AutoMaxDialog.show(activity));
        battleStatus = caption(battleC, "");
    }

    private void buildSmartBattle(LinearLayout owner) {
        smartBattleSwitch = switchRow(owner, I18n.t("smart_battling")); smartBattleSwitch.setChecked(Control.smartBattle());
        smartBattleSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.smartBattle())return; Control.setSmartBattle(checked); refreshSmartBattle(); });
        caption(owner, I18n.t("set_smart_battle_caption"));
        smartBattleStatus = caption(owner, "");
        refreshSmartBattle();
    }

    private void refreshSmartBattle() {
        if(smartBattleSwitch==null)return;
        smartBattleSwitch.setChecked(Control.smartBattle());
        status(smartBattleStatus,Control.smartBattleStatus());
    }

    private void buildHealing(LinearLayout owner) {
        healSwitch = switchRow(owner, I18n.t("smart_healing")); healSwitch.setChecked(Control.healEnabled());
        healSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.healEnabled())return; Control.setHealEnabled(checked); refreshHealing(); });
        healWhen = button(""); owner.addView(healWhen);
        healWhen.setOnClickListener(v -> { Control.setHealWhen((Control.healWhen()+1)%3); refreshHealing(); });
        healThreshold = button(""); owner.addView(healThreshold);
        healThreshold.setOnClickListener(v -> { Control.cycleHealThreshold(); refreshHealing(); });
        healItems = button(""); owner.addView(healItems);
        healItems.setOnClickListener(v -> { Control.setHealFull(!Control.healFull()); refreshHealing(); });
        healReviveSwitch = switchRow(owner, I18n.t("revive_fainted")); healReviveSwitch.setChecked(Control.healRevive());
        healReviveSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.healRevive())return; Control.setHealRevive(checked); });
        healStatus = caption(owner, "");
        refreshHealing();
    }

    private void refreshHealing() {
        if(healSwitch==null)return;
        healSwitch.setChecked(Control.healEnabled()); healReviveSwitch.setChecked(Control.healRevive());
        String[] healKeys={"heal_after_battles","heal_periodically","heal_after_and_periodically"};
        set(healWhen,I18n.format("heal_when_label",I18n.t(healKeys[Math.max(0,Math.min(2,Control.healWhen()))])));
        set(healThreshold,Control.healThreshold()>=100?I18n.t("heal_threshold_any"):I18n.format("heal_threshold_below",Control.healThreshold()));
        set(healItems,Control.healFull()?I18n.t("heal_items_full"):I18n.t("heal_items_smart"));
        boolean on=Control.healEnabled();
        SettingsUi.enabled(healWhen,on); SettingsUi.enabled(healThreshold,on); SettingsUi.enabled(healItems,on); SettingsUi.enabled(healReviveSwitch,on);
        status(healStatus,Control.healStatus());
    }

    private void battleChoice(LinearLayout owner,int index,String label) {
        // Keep the persisted/native option bits unchanged when moving controls between groups.
        final int bit=1<<index;
        CheckBox box=new CheckBox(activity);box.setText(label);
        box.setChecked((Control.battleOptionsSetting()&bit)!=0);battleChoices[index]=box;owner.addView(box);
        box.setOnClickListener(v->Control.setBattleOptions(box.isChecked()?Control.battleOptionsSetting()|bit:Control.battleOptionsSetting()&~bit));
    }

    private void buildSocialPage() {
        LinearLayout page = page(MenuIcon.HEART, I18n.t("page_social"));
        unavailableNote(page, false);

        LinearLayout buddyC=group(page,I18n.t("group_buddy")); summaryGated.add((View)buddyC.getParent());
        buddyRefresh=BuddyEmotionSettings.populate(activity,buddyC);
        buddyStatus=caption(buddyC,"");

        LinearLayout eggsC = group(page, I18n.t("group_eggs"));
        incubatorSwitch = switchRow(eggsC, I18n.t("auto_incubate"));
        incubatorSwitch.setChecked(Control.autoIncubate());
        incubatorSwitch.setOnCheckedChangeListener((v, checked) -> {
            if (checked != Control.autoIncubate()) Control.setAutoIncubate(checked);
        });
        incubatorPriority = button(I18n.t("incubator_priority_shortest")); eggsC.addView(incubatorPriority);
        incubatorPriority.setOnClickListener(v -> { Control.setIncubateLongest(!Control.incubateLongest()); host.refresh(); });
        caption(eggsC, I18n.t("unlimited_incubator_caption"));
        incubatorStatus = caption(eggsC, Control.incubatorStatus());
        eggPreviewSwitch = switchRow(eggsC, I18n.t("egg_preview"));
        eggPreviewSwitch.setChecked(Control.eggPreview());
        eggPreviewSwitch.setOnCheckedChangeListener((v, checked) -> {
            if (checked != Control.eggPreview()) Control.setEggPreview(checked);
        });
        caption(eggsC, I18n.t("set_egg_preview_caption"));
        eggPreviewStatus = caption(eggsC, "");
        friendEggSwitch = switchRow(eggsC, I18n.t("friend_lucky_egg")); friendEggSwitch.setChecked(Control.friendLevelUpLuckyEgg());
        friendEggSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.friendLevelUpLuckyEgg())return; Control.setFriendLevelUpLuckyEgg(checked); });

        LinearLayout giftC = group(page, I18n.t("group_friend_gifts")); summaryGated.add((View)giftC.getParent());
        String[] giftLabels={I18n.t("gift_auto_open"),I18n.t("gift_auto_send"),I18n.t("gift_add_sticker")};
        for(int i=0;i<3;i++){final int bit=1<<i;CheckBox box=new CheckBox(activity);box.setText(giftLabels[i]);box.setChecked((Control.giftOptions()&bit)!=0);giftChoices[i]=box;giftC.addView(box);box.setOnClickListener(v->Control.setGiftOptions(box.isChecked()?Control.giftOptions()|bit:Control.giftOptions()&~bit));}
        caption(giftC, I18n.t("set_gift_sticker_caption"));
        pinPostcardsChoice = new CheckBox(activity);
        pinPostcardsChoice.setText(I18n.t("pin_postcards"));
        pinPostcardsChoice.setChecked(GiftBatchSettings.pinPostcardsDefault());
        giftC.addView(pinPostcardsChoice);
        pinPostcardsChoice.setOnClickListener(v -> GiftBatchSettings.setChoices(GiftBatchSettings.fullBagDefault(), pinPostcardsChoice.isChecked()));
        caption(giftC, I18n.t("set_pin_postcards_caption"));
        giftStatus = caption(giftC, "");
        launch(giftC, I18n.t("task_send_open_gifts"), () -> GiftBatchDialog.show(activity));
        launch(giftC, I18n.t("task_friends"), () -> FriendsDialog.show(activity));
    }

    private void buildAutomationPage() {
        // One-shot manual tasks; mirrors the quick-menu Automation hub, plus Research.
        LinearLayout page = page(MenuIcon.AUTOMATION, I18n.t("page_automation"));
        LinearLayout tasks = group(page, I18n.t("group_one_shot_tasks"));
        caption(tasks, I18n.t("one_shot_caption"));
        launch(tasks, "EZ Button Dailies", () -> EzDailiesDialog.show(activity));
        travel(tasks, "Shiny Sniper", () -> ShundoSniper.show(activity));
        launch(tasks, "Shiny Scanner (Experimental)", () -> ShinyScanner.show(activity));
        travel(tasks, "Auto-Raid", () -> AutoRaidDialog.show(activity));
        travel(tasks, "Auto Rocket", () -> AutoRocketDialog.show(activity));
        travel(tasks, "Auto Max", () -> AutoMaxDialog.show(activity));
        travel(tasks, "Auto Gym", () -> AutoGymDialog.show(activity));
        travel(tasks, "PokéStop Tour", () -> StampRallyDialog.show(activity));
        launch(tasks, "Remote Gym Feeding", () -> AutomationPanel.showRemoteFeed(activity));
        launch(tasks, "Send & Open Gifts", () -> GiftBatchDialog.show(activity));
        launch(tasks, "Friends", () -> FriendsDialog.show(activity));
        launch(tasks, "Trade", () -> TradeDialog.show(activity));
        launch(tasks, "Mass Evolve", () -> BatchEvolutionSettings.show(activity));
        launch(tasks, "Mass Purify", () -> BatchPurifySettings.show(activity));
        LinearLayout research = group(page, I18n.t("group_field_research"));
        launch(research, I18n.t("task_research"), () -> ResearchSettings.show(activity));
    }

    private void buildEventsPage() {
        LinearLayout page = page(MenuIcon.EVENTS, I18n.t("page_events"));
        LinearLayout events = group(page, I18n.t("group_event_settings"));
        caption(events, I18n.t("event_settings_caption"));
        launch(events, I18n.t("event_halloween"), () -> dev.pgrazor.events.EventPanel.showHalloween(activity, Control.darkTheme()));
        launch(events, I18n.t("event_go_wild"), () -> dev.pgrazor.events.EventPanel.showGoWild(activity, Control.darkTheme()));
    }

    private void buildLanguagePage() {
        LinearLayout page = page(MenuIcon.SETTINGS, I18n.t("page_language"));
        LinearLayout langGroup = group(page, I18n.t("group_language"));
        for(int i=0;i<LANGUAGE_TAGS.length;i++){
            final String tag=LANGUAGE_TAGS[i];
            CheckBox choice=new CheckBox(activity);
            choice.setText(I18n.t(LANGUAGE_KEYS[i]));
            choice.setTextSize((int)Theme.TYPE_BODY);
            choice.setChecked(tag.equals(Control.uiLanguage()));
            choice.setPadding(dp(10),dp(6),dp(10),dp(8));
            choice.setContentDescription(I18n.t(LANGUAGE_KEYS[i]));
            choice.setOnCheckedChangeListener((b,checked)->{
                if(rebuildingLanguage)return;
                if(checked){
                    if(!tag.equals(Control.uiLanguage())){ Control.setUiLanguage(tag); host.refresh(); }
                }else if(tag.equals(Control.uiLanguage())) b.setChecked(true);
            });
            langGroup.addView(choice);
            languageChoices.add(choice);
        }
        caption(page, I18n.t("language_note"));
    }

    private void buildDisplayPage() {
        LinearLayout page = page(MenuIcon.SETTINGS, I18n.t("page_display"));
        LinearLayout look = group(page, I18n.t("group_interface"));
        darkSwitch = switchRow(look, I18n.t("dark_theme")); darkSwitch.setChecked(Control.darkTheme());
        darkSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.darkTheme())return; Control.setDarkTheme(checked); host.applyTheme(); });
        acrylicSwitch = switchRow(look, I18n.t("acrylic_ui")); acrylicSwitch.setChecked(Control.acrylicUi());
        acrylicSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.acrylicUi())return; Control.setAcrylicUi(checked); host.applyTheme(); });
        uiScale=button(I18n.format("ui_scale",Control.uiScalePercent()));look.addView(uiScale);
        uiScale.setOnClickListener(v->{final int[] values={100,75,50,25};String[] labels={"100%","75%","50%","25%"};int selected=0;for(int i=0;i<values.length;i++)if(values[i]==Control.uiScalePercent())selected=i;
            Theme.show(Theme.builder(dialogContext()).setTitle(I18n.t("overlay_scale_title")).setSingleChoiceItems(labels,selected,(dialog,which)->{host.releaseJoystick(true);Control.setUiScalePercent(values[which]);host.refresh();dialog.dismiss();}).setNegativeButton(I18n.t("cancel"),null));});
        Button positions=button(I18n.t("overlay_positions"));look.addView(positions);
        positions.setOnClickListener(v->host.overlayPositions());
        skipCutscenesSwitch = switchRow(look, I18n.t("skip_cutscenes")); skipCutscenesSwitch.setChecked(Control.skipCutscenes());
        skipCutscenesSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.skipCutscenes())return; Control.setSkipCutscenes(checked); });
        cutsceneStatus = caption(look, "");  // shown only when the native module reports an error
        concealUsernameSwitch = switchRow(look, I18n.t("conceal_username")); concealUsernameSwitch.setChecked(Control.concealUsername());
        concealUsernameSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.concealUsername())return; Control.setConcealUsername(checked); host.refresh(); });
        concealUsernameValue = button(I18n.format("replacement_name",Control.concealUsernameText())); look.addView(concealUsernameValue);
        concealUsernameValue.setOnClickListener(v -> editConcealUsernameText());
        concealUsernameValue.setEnabled(Control.concealUsername());  // dependent row: grayed out while the switch is off

        LinearLayout battery = group(page, I18n.t("group_battery"));
        caption(battery, I18n.t("battery_caption_intro"));
        batteryResSwitch = switchRow(battery, I18n.t("lower_resolution")); batteryResSwitch.setChecked(Control.batteryLowRes());
        batteryResSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked!=Control.batteryLowRes())Control.setBatteryLowRes(checked); });
        caption(battery, I18n.t("battery_res_caption"));
        batteryFpsSwitch = switchRow(battery, I18n.t("limit_fps")); batteryFpsSwitch.setChecked(Control.batteryFps20());
        batteryFpsSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked!=Control.batteryFps20())Control.setBatteryFps20(checked); });
        batteryQualitySwitch = switchRow(battery, I18n.t("minimal_graphics")); batteryQualitySwitch.setChecked(Control.batteryLowQuality());
        batteryQualitySwitch.setOnCheckedChangeListener((v,checked) -> { if(checked!=Control.batteryLowQuality())Control.setBatteryLowQuality(checked); });
        caption(battery, I18n.t("battery_quality_caption"));
        batteryWorldSwitch = switchRow(battery, I18n.t("hide_3d_world")); batteryWorldSwitch.setChecked(Control.batteryNoWorld());
        batteryWorldSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked!=Control.batteryNoWorld())Control.setBatteryNoWorld(checked); });
        caption(battery, I18n.t("battery_world_caption"));
        proximityPocketSwitch = switchRow(battery, I18n.t("proximity_pocket")); proximityPocketSwitch.setChecked(Control.proximityPocketMode());
        proximityPocketSwitch.setOnCheckedChangeListener((v,checked) -> { if(checked!=Control.proximityPocketMode()){ Control.setProximityPocketMode(checked); host.refresh(); } });
        caption(battery, I18n.t("battery_pocket_caption"));

        LinearLayout menu = group(page,I18n.t("group_quick_menu_entries"));
        caption(menu,I18n.t("quick_menu_entries_caption"));
        iconsOnlySwitch = switchRow(menu, I18n.t("icons_only")); iconsOnlySwitch.setChecked(Control.quickMenuIconsOnly());
        iconsOnlySwitch.setOnCheckedChangeListener((v,checked) -> { if(checked==Control.quickMenuIconsOnly())return; Control.setQuickMenuIconsOnly(checked); host.refresh(); });
        quickMenuList=new RowList();menu.addView(quickMenuList);
        quickMenuDrag=new DragReorder(quickMenuList,this::saveQuickMenuOrder);
        for(int i=0;i<QuickMenu.CUSTOMIZABLE.length;i++){
            final int bit=1<<i;
            LinearLayout row=new LinearLayout(activity);row.setOrientation(LinearLayout.HORIZONTAL);row.setGravity(Gravity.CENTER_VERTICAL);
            String entryName=QuickMenu.entryLabel(i);
            DragReorder.Grip grip=new DragReorder.Grip(activity,entryName);row.addView(grip,new LinearLayout.LayoutParams(dp(40),dp(48)));
            CheckBox box=new CheckBox(activity);box.setText(entryName);row.addView(box,new LinearLayout.LayoutParams(0,-2,1f));
            box.setChecked(Control.quickMenuVisible(bit));quickMenuChoices[i]=box;quickMenuRows[i]=row;quickMenuGrips.add(grip);
            box.setOnClickListener(v->{Control.setQuickMenuVisible(bit,box.isChecked());host.refresh();});
        }
        arrangeQuickMenuList();
        for(int i=0;i<quickMenuRows.length;i++)quickMenuDrag.grip(quickMenuRows[i],quickMenuGrips.get(i));
        launch(menu,I18n.t("reset_order"),()->{Control.setQuickMenuOrder(null);arrangeQuickMenuList();host.refresh();});
    }

    /** Lists the quick menu entries in their saved order, unless that is already shown. */
    private void arrangeQuickMenuList(){
        int[] order=Control.quickMenuOrder();
        boolean same=quickMenuList.getChildCount()==order.length;
        for(int i=0;same&&i<order.length;i++)same=quickMenuList.getChildAt(i)==quickMenuRows[order[i]];
        if(same)return;
        quickMenuList.removeAllViews();
        for(int id:order)if(id>=0&&id<quickMenuRows.length)quickMenuList.addView(quickMenuRows[id]);
    }
    private void saveQuickMenuOrder(){
        int[] order=new int[quickMenuList.getChildCount()];
        for(int i=0;i<order.length;i++)order[i]=java.util.Arrays.asList(quickMenuRows).indexOf(quickMenuList.getChildAt(i));
        Control.setQuickMenuOrder(order);host.refresh();
    }

    private void buildAccountsPage() {
        LinearLayout page = page(MenuIcon.ACCOUNTS, I18n.t("page_accounts"));
        LinearLayout data = group(page, I18n.t("group_account_data"));
        launch(data, I18n.t("label_accounts"), () -> AccountsDialog.show(activity));
        launch(data, I18n.t("label_export_import"), () -> {
            if(PgAssets.rooted())new SettingsBackup(activity).show();
            else activity.startActivity(new Intent(activity,LogActivity.class).putExtra("settingsBackup",true));
        });
        launch(data, I18n.t("label_run_log"), () -> LogActivity.open(activity));
        LinearLayout live = group(page, I18n.t("group_live_map"));
        caption(live, I18n.t("label_live_map_caption"));
        launch(live, I18n.t("label_live_map_sharing"), () -> LiveShare.show(activity));

        // ----- Diagnostics (status plumbing kept out of everyday settings) -----
        LinearLayout diag = section(page, I18n.t("group_diagnostics"), false);
        state = caption(diag, Control.connection);
        for(TextView status:new TextView[]{steeringStatus,spawnStatus,quickSummaryStatus,transferStatus,quickSpinStatus,buddyStatus,giftStatus,itemStatus,rocketStatus,battleStatus,quickBallStatus}){
            ((ViewGroup)status.getParent()).removeView(status);diag.addView(status);
        }
        cameraRoot = new LinearLayout(activity); cameraRoot.setOrientation(LinearLayout.VERTICAL); diag.addView(cameraRoot);
        cameraStatus = caption(cameraRoot, ""); cameraStatus.setMaxLines(3); cameraStatus.setEllipsize(android.text.TextUtils.TruncateAt.END);
        cameraSample = button(I18n.t("button_sample_camera")); cameraRoot.addView(cameraSample);
        cameraSample.setOnClickListener(v -> { if (Control.requestCameraSample()) { host.releaseJoystick(false); host.refresh(); } });
        interactionRoot = new LinearLayout(activity); interactionRoot.setOrientation(LinearLayout.VERTICAL); diag.addView(interactionRoot);
        interactionStatus = caption(interactionRoot, ""); interactionStatus.setMaxLines(3); interactionStatus.setEllipsize(android.text.TextUtils.TruncateAt.END);
        interactionCapture = button(I18n.t("button_capture_interaction")); interactionRoot.addView(interactionCapture);
        interactionCapture.setOnClickListener(v -> {
            if (Control.interactionDiagnosticRunning()) Control.requestInteractionStop();
            else if (Control.requestInteractionTrace()) host.releaseJoystick(false);
            host.refresh();
        });
    }

    /** Home-row summary: the features that are on, or a plain I18n.t("all_off"). Arguments alternate name, state. */
    private static String active(Object... pairs){
        StringBuilder out=new StringBuilder();
        for(int i=0;i+1<pairs.length;i+=2)if(Boolean.TRUE.equals(pairs[i+1])){if(out.length()>0)out.append(" · ");out.append(pairs[i]);}
        return out.length()==0?I18n.t("all_off"):out.toString();
    }
    private void summary(int index,String value){TextView view=pageSummaries.get(index);if(!value.contentEquals(view.getText()))view.setText(value);}
    /** First on the home screen and hidden until a newer release is found: one tap downloads and installs it. */
    private void buildUpdateRow(){
        updateRow=new LinearLayout(activity);updateRow.setOrientation(LinearLayout.VERTICAL);updateRow.setMinimumHeight(dp(64));
        updateRow.setPadding(dp(14),dp(10),dp(14),dp(10));updateRow.setGravity(Gravity.CENTER_VERTICAL);
        updateRow.setClickable(true);updateRow.setFocusable(true);updateRow.setVisibility(View.GONE);
        updateRow.setBackground(SettingsUi.ripple(SettingsUi.rounded(activity,Theme.accentSoft(),12)));
        updateTitle=text("",(int)Theme.TYPE_BODY,accent());updateTitle.setTypeface(Theme.medium());updateRow.addView(updateTitle);
        updateDetail=text("",(int)Theme.TYPE_META,muted());updateDetail.setMaxLines(2);updateDetail.setEllipsize(android.text.TextUtils.TruncateAt.END);updateRow.addView(updateDetail);captions.add(updateDetail);
        LinearLayout.LayoutParams params=new LinearLayout.LayoutParams(-1,-2);params.bottomMargin=dp(12);home.addView(updateRow,params);
        updateRow.setOnClickListener(v->Updater.tap(activity));
        Updater.listen(this::refreshUpdate);
    }
    private void refreshUpdate(){
        if(updateRow==null)return;
        boolean shown=Updater.visible();
        updateRow.setVisibility(shown?View.VISIBLE:View.GONE);
        if(!shown)return;
        updateTitle.setTextColor(accent());updateTitle.setText(Updater.title());updateDetail.setText(Updater.detail());
        updateRow.setContentDescription(Updater.title()+". "+Updater.detail());
    }
    private void refreshHome(){
        refreshUpdate();
        if(current>=0)return;
        summary(0,active(I18n.t("summary_spoofing"),Control.desiredEnabled(),I18n.t("summary_joystick"),Control.joystickVisible(),I18n.t("summary_idle_walk"),Control.idleWalking(),I18n.t("summary_cooldown"),Control.cooldownOverlay(),I18n.t("summary_local_time"),Control.localTimeOverlay()));
        summary(1,active(I18n.t("quick_catch"),Control.quickSummaryEnabled(),I18n.t("auto_throw"),Control.autoThrow(),I18n.t("auto_ball"),Control.autoBall(),I18n.t("summary_curveball"),Control.throwCurve(),I18n.t("always_hit"),Control.throwAlwaysHit(),I18n.t("group_berries"),Control.encounterBerryEnabled(),I18n.t("quick_spin"),Control.quickSpinEnabled(),I18n.t("area_spin"),Control.radiusSpin(),I18n.t("summary_item_cleanup"),Control.itemTransferEnabled(),I18n.t("summary_lucky_egg"),Control.autoLuckyEgg(),I18n.t("summary_star_piece"),Control.autoStarPiece()));
        summary(2,active(I18n.t("summary_auto_transfer"),Control.autoTransferEnabled(),I18n.t("summary_evolve_first"),Control.autoTransferEnabled()&&Control.evolveTransferEnabled(),I18n.t("summary_ivs_shown"),Control.ivCatchMode()!=0||Control.ivOwnedMode()!=0||Control.storageIvMode()!=0));
        summary(3,active(I18n.t("autopilot_button"),Control.vgpOverlay(),I18n.t("summary_status"),Control.vgpStatusOverlay(),I18n.t("summary_stop_cooldown"),Control.vgpStopOnCooldown()));
        summary(4,active(I18n.t("smart_battling"),Control.smartBattle(),I18n.t("smart_healing"),Control.healEnabled(),I18n.t("summary_auto_attacks"),Control.battleOptionsSetting()!=0||Control.rocketOptions()!=0,I18n.t("summary_gym_repeat"),Control.gymRepeatSetting(),I18n.t("summary_raid_premium"),Control.raidPremiumCatch()));
        summary(5,active(I18n.t("summary_buddy_engine"),BuddyEmotionSettings.enabled(),I18n.t("auto_incubate"),Control.autoIncubate(),I18n.t("egg_preview"),Control.eggPreview(),I18n.t("summary_open_gifts"),(Control.giftOptions()&1)!=0,I18n.t("summary_send_gifts"),(Control.giftOptions()&2)!=0,I18n.t("summary_vivillon_postcards"),GiftBatchSettings.pinPostcardsDefault()));
        summary(6,EzDailies.running()?I18n.t("summary_ez_dailies_running"):Trade.running()?I18n.t("summary_trade_running"):AutoRaid.running()?I18n.t("summary_auto_raid_running"):AutoRocket.running()?I18n.t("summary_auto_rocket_running"):AutoMax.running()?I18n.t("summary_auto_max_running"):AutoGym.running()?I18n.t("summary_auto_gym_running"):StampRally.running()?I18n.t("summary_pokestop_tour_running"):ShundoSniper.active()?I18n.t("summary_shiny_sniper_running"):ShinyScanner.enabled()?I18n.t("summary_shiny_scanner_on"):I18n.t("summary_automation_idle"));
        summary(7,I18n.t("summary_events"));
        summary(8,I18n.format("summary_display",Control.uiScalePercent(),Control.darkTheme()?I18n.t("option_dark"):I18n.t("option_light"),Control.skipCutscenes()?I18n.t("summary_skip_cutscenes_suffix"):"",Control.concealUsername()?I18n.t("summary_conceal_suffix"):""));
        summary(9,I18n.t("summary_accounts"));
    }

    /** The root panel view; Pad owns attachment to the window and insets wiring. */
    View view(){return panel;}
    boolean isVisible(){return panel.getVisibility()==View.VISIBLE;}
    void show(){show(null);}
    /** The page and the home list have independent scroll positions. */
    static final class Page {
        final int index,homeY,y;
        final SearchDraft query;
        Page(SettingsPanel settings){
            index=settings.current;
            homeY=settings.homeScroll;
            y=settings.bodyScroll.getScrollY();
            query=index<0 ? new SearchDraft(settings.searchField) : null;
        }
    }
    Page savePage(){return isVisible()?new Page(this):null;}
    void show(Page page){
        homeScroll=0;
        open(page==null || page.index>=pages.size() ? -1 : page.index);
        panel.setVisibility(View.VISIBLE);host.onSettingsVisibilityChanged(true);panel.bringToFront();panel.requestApplyInsets();syncSystemBars();
        if(page!=null){
            homeScroll=page.homeY;
            if(page.query!=null)page.query.restore(searchField);
            // open() posts its default scroll first. Restore after the selected page is laid out.
            bodyScroll.post(()->{if(isVisible() && current==page.index)bodyScroll.scrollTo(0,page.y);});
        }
    }
    /**
     * Applies the bar glyphs now and once more after layout. Unity re-applies its own window
     * appearance while it is starting up, so a single call during show() can be undone before the
     * frame is drawn; the posted repeat lands after that.
     */
    private void syncSystemBars(){
        host.applySettingsSystemBars(!Theme.dark());
        panel.postDelayed(()->{if(panel.getVisibility()==View.VISIBLE)host.applySettingsSystemBars(!Theme.dark());},250);
    }
    /** Hidden state matches the original startup and the close affix: returns to the game underneath. */
    void hide(){panel.setVisibility(View.GONE);host.onSettingsVisibilityChanged(false);SettingsUi.systemBars(activity,false);}
    /** Release this panel's dialog polling when its owning activity panel is detached. */
    void close(){
        if(berryPicker!=null)berryPicker.close();
        for(AlertDialog dialog:new java.util.ArrayList<>(itemDialogs))dialog.dismiss();
        itemDialogs.clear();handler.removeCallbacksAndMessages(null);
    }

    // ------------------------------------------------------------------ settings search
    /** Applies a query immediately: the catalogue is small, so each keystroke filters the same list. */
    private void applySearch(String raw){
        String query=raw==null?"":raw.trim();
        if(query.contentEquals(searchQuery))return;
        searchQuery=query;
        clearSearch.setVisibility(query.isEmpty()?View.GONE:View.VISIBLE);
        if(query.isEmpty()){
            results.setVisibility(View.GONE);
            if(current<0)home.setVisibility(View.VISIBLE);
            else pages.get(current).setVisibility(View.VISIBLE);
            return;
        }
        ensureSearchIndex();
        java.util.List<SettingsSearch.Entry> hits=searchIndex.find(query);
        renderResults(hits);
        home.setVisibility(View.GONE);
        for(int i=0;i<pages.size();i++)pages.get(i).setVisibility(View.GONE);
        results.setVisibility(View.VISIBLE);
        bodyScroll.scrollTo(0,0);
    }

    /** Empties the field without letting the watcher fight the page transition that is about to happen. */
    private void clearQuery(){
        if(searchField==null)return;
        if(searchField.length()>0){suppressSearch=true;searchField.setText("");suppressSearch=false;}
        searchQuery="";
        if(clearSearch!=null)clearSearch.setVisibility(View.GONE);
        if(results!=null)results.setVisibility(View.GONE);
    }

    private void ensureSearchIndex(){
        if(searchIndex!=null)return;
        searchIndex=new SettingsSearch();searchTargets.clear();searchSeen.clear();
        for(int i=0;i<pages.size();i++)collectSearch(pages.get(i),pageTitles.get(i),"",i);
    }

    /**
     * Scans one page once. Rows are recognised by their control, not by a second registry: a switch
     * row contributes its label, a checkbox or button contributes its own text. Group cards carry
     * their display label in {@link SettingsUi#TAG_GROUP}, so every hit can name its category.
     */
    private void collectSearch(View view,String category,String group,int pageIndex){
        Object tag=view.getTag(SettingsUi.TAG_GROUP);
        if(tag instanceof String)group=(String)tag;
        Object row=view.getTag(SettingsUi.TAG_SEARCH_ROW);
        if(row instanceof String){registerSearch((String)row,group,category,pageIndex,view);return;}
        if(view instanceof ViewGroup){
            ViewGroup list=(ViewGroup)view;
            if(hasSwitch(list)){
                String label=firstText(list);
                if(label!=null)registerSearch(label,group,category,pageIndex,view);
                return;
            }
            for(int i=0;i<list.getChildCount();i++)collectSearch(list.getChildAt(i),category,group,pageIndex);
        }else if(view instanceof CheckBox){
            registerSearch(((CheckBox)view).getText().toString(),group,category,pageIndex,view);
        }else if(view instanceof Button){
            registerSearch(((Button)view).getText().toString(),group,category,pageIndex,view);
        }
    }

    private static boolean hasSwitch(ViewGroup group){
        for(int i=0;i<group.getChildCount();i++)if(group.getChildAt(i) instanceof Switch)return true;
        return false;
    }

    private static String firstText(ViewGroup group){
        for(int i=0;i<group.getChildCount();i++){
            View child=group.getChildAt(i);
            if(child instanceof TextView){
                CharSequence text=((TextView)child).getText();
                if(text!=null&&text.length()>0)return text.toString();
            }
        }
        return null;
    }

    private void registerSearch(String raw,String group,String category,int pageIndex,View target){
        String name=SettingsSearch.cleanName(NewFeatures.plain(raw).trim());
        if(name.isEmpty())return;
        String key=pageIndex+"|"+name.toLowerCase(Locale.ROOT);
        if(!searchSeen.add(key))return;
        int id=searchIndex.add(name,group==null?"":group,category,pageIndex);
        while(searchTargets.size()<=id)searchTargets.add(null);
        searchTargets.set(id,target);
    }

    private void renderResults(java.util.List<SettingsSearch.Entry> hits){
        results.removeAllViews();
        if(hits.isEmpty()){
            LinearLayout card=new LinearLayout(activity);card.setOrientation(LinearLayout.VERTICAL);
            card.setBackground(SettingsUi.cardBackground(activity));card.setTag(SettingsUi.TAG_CARD,Boolean.TRUE);card.setPadding(dp(16),dp(16),dp(16),dp(12));
            TextView empty=text(I18n.t("no_settings_found"),(int)Theme.TYPE_BODY,ink());empty.setTypeface(Theme.medium());card.addView(empty);
            TextView hint=text(I18n.t("search_hint"),(int)Theme.TYPE_META,muted());
            hint.setPadding(0,dp(4),0,dp(10));card.addView(hint);
            Button clear=button(I18n.t("clear_search"));clear.setOnClickListener(v->searchField.setText(""));card.addView(clear);
            results.addView(card);
            return;
        }
        TextView count=text(hits.size()==1?I18n.t("settings_count_one"):hits.size()<=60?I18n.format("settings_count_many",hits.size()):I18n.format("settings_count_limited",hits.size()),(int)Theme.TYPE_MICRO,Theme.faint());
        count.setTypeface(Theme.mono());
        results.addView(count);
        int limit=Math.min(hits.size(),60);
        for(int i=0;i<limit;i++){
            final SettingsSearch.Entry entry=hits.get(i);
            final View target=searchTargets.get(entry.id);
            LinearLayout row=new LinearLayout(activity);row.setOrientation(LinearLayout.HORIZONTAL);row.setGravity(Gravity.CENTER_VERTICAL);
            row.setBackground(SettingsUi.ripple(SettingsUi.cardBackground(activity)));
            row.setTag(SettingsUi.TAG_CARD_ROW,Boolean.TRUE);
            row.setClickable(true);row.setFocusable(true);row.setMinimumHeight(dp(SettingsUi.rowMinHeight(activity)));row.setPadding(dp(14),dp(10),dp(10),dp(10));
            LinearLayout texts=new LinearLayout(activity);texts.setOrientation(LinearLayout.VERTICAL);
            TextView name=text(entry.name,(int)Theme.TYPE_BODY,ink());name.setTypeface(Theme.medium());name.setMaxLines(2);name.setEllipsize(android.text.TextUtils.TruncateAt.END);texts.addView(name);
            String meta=entry.group==null||entry.group.isEmpty()?entry.category:entry.group+" · "+entry.category;
            TextView where=text(meta,(int)Theme.TYPE_MICRO,muted());where.setMaxLines(2);where.setLineSpacing(0,1.15f);where.setEllipsize(android.text.TextUtils.TruncateAt.END);texts.addView(where);
            row.addView(texts,new LinearLayout.LayoutParams(0,-2,1f));
            SettingsUi.Chevron chevron=new SettingsUi.Chevron(activity);row.addView(chevron,new LinearLayout.LayoutParams(dp(20),dp(20)));
            row.setOnClickListener(v->jumpTo(entry.page,target));
            LinearLayout.LayoutParams rowParams=new LinearLayout.LayoutParams(-1,-2);rowParams.topMargin=i==0?dp(8):dp(6);results.addView(row,rowParams);
        }
    }

    /** Opens the owning page, scrolls the target row to the top of the body and flashes an accent wash. */
    private void jumpTo(int pageIndex,View target){
        open(pageIndex);
        if(target==null)return;
        bodyScroll.post(()->{
            // A match can live in a collapsed group: open it, then measure once layout has settled.
            for(View parent=target;parent!=null&&parent!=body;){
                Object header=parent.getTag(SettingsUi.TAG_SECTION_HEAD);
                if(header instanceof View&&parent.getVisibility()!=View.VISIBLE)((View)header).performClick();
                ViewParent next=parent.getParent();
                parent=next instanceof View?(View)next:null;
            }
            bodyScroll.post(()->reveal(pageIndex,target));
        });
    }

    private void reveal(int pageIndex,View target){
        if(current!=pageIndex||target.getParent()==null)return;
        int y=0;View view=target;
        while(view!=null&&view!=body){
            y+=view.getTop();
            ViewParent parent=view.getParent();
            view=parent instanceof View?(View)parent:null;
        }
        if(view!=body)return;
        bodyScroll.scrollTo(0,Math.max(0,y-dp(16)));
        target.setForeground(SettingsUi.rounded(activity,Theme.accentSoft(),Theme.RADIUS_CONTROL));
        handler.postDelayed(()->target.setForeground(null),900);
    }

    /** Pads the full-screen settings panel inside the status bar, navigation bar, and IME. */
    void applyInsets(WindowInsets insets) {
        if(insets==null)return;
        int top,bottom,left,right;
        if(Build.VERSION.SDK_INT>=30){
            android.graphics.Insets bars=insets.getInsets(WindowInsets.Type.systemBars()|WindowInsets.Type.ime());
            android.graphics.Insets safe=insets.getInsetsIgnoringVisibility(WindowInsets.Type.systemBars()|WindowInsets.Type.displayCutout());
            top=Math.max(bars.top,safe.top);bottom=Math.max(bars.bottom,safe.bottom);left=Math.max(bars.left,safe.left);right=Math.max(bars.right,safe.right);
        }else{
            top=insets.getSystemWindowInsetTop();bottom=insets.getSystemWindowInsetBottom();
            left=insets.getSystemWindowInsetLeft();right=insets.getSystemWindowInsetRight();
        }
        if(top==0){int id=activity.getResources().getIdentifier("status_bar_height","dimen","android");top=id!=0?activity.getResources().getDimensionPixelSize(id):dp(28);}
        int gutter=dp(SettingsUi.gutter(activity));
        panel.setPadding(gutter+left,dp(8)+top,gutter+right,dp(12)+bottom);
        updateContentWidth();
    }

    void applyTheme(){
        panel.setBackgroundColor(Theme.bg());styleTree(panel);
        if(panel.getVisibility()==View.VISIBLE)syncSystemBars();
        for(TextView head:groupHeads){head.setTextColor(muted());head.setTypeface(Theme.medium());}
        for(TextView c:captions)c.setTextColor(muted());
        if(coords!=null)coords.setTextColor(ink());
        if(speedReadout!=null)speedReadout.setTextColor(accent());
        if(statsCard!=null)statsCard.applyTheme();
        if(homeStatus!=null)homeStatus.setTextColor(muted());
        if(title!=null)title.setTextColor(ink());
        if(versionLabel!=null)versionLabel.setTextColor(Theme.faint());
        if(discord!=null)discord.setTextColor(accent());
        for(LinearLayout row:homeRows)row.setBackground(SettingsUi.ripple(SettingsUi.cardBackground(activity)));
        if(updateRow!=null){updateRow.setBackground(SettingsUi.ripple(SettingsUi.rounded(activity,Theme.accentSoft(),12)));refreshUpdate();}
        for(RowList rows:rowLists)rows.setDividerDrawable(SettingsUi.hairline(activity));
        for(View grip:quickMenuGrips)grip.invalidate();
        for(TextView name:homeNames){name.setTextColor(ink());name.setTypeface(Theme.medium());}
        for(TextView summary:pageSummaries)summary.setTextColor(muted());
        if(searchBar!=null)searchBar.setBackground(SettingsUi.fieldBackground(activity));
        if(searchField!=null){searchField.setTextColor(ink());searchField.setHintTextColor(Theme.faint());}
        if(homeDot!=null)homeDot.setColor(telemetryColor());
        for(MenuIcon icon:homeIcons)icon.invalidate();
        if(backIcon!=null)backIcon.invalidate();
        if(closeIcon!=null)closeIcon.invalidate();
        if(themeIcon!=null){themeIcon.setContentDescription(Control.darkTheme()?I18n.t("theme_to_light"):I18n.t("theme_to_dark"));themeIcon.invalidate();}
    }

    private static int telemetryColor(){
        if(!Control.desiredEnabled())return Theme.faint();
        return Control.engine.enabled?Theme.success():Theme.warn();
    }

    private void showItemSettings(){
        Control.requestItemCatalog();
        LinearLayout form=new LinearLayout(activity);form.setOrientation(LinearLayout.VERTICAL);form.setPadding(dp(16),dp(8),dp(16),dp(8));
        CheckBox enabled=new CheckBox(activity);enabled.setText(I18n.t("items_dialog_enable"));enabled.setChecked(Control.itemTransferEnabled());form.addView(enabled);
        TextView explanation=new TextView(activity);explanation.setText(I18n.t("items_dialog_explain"));form.addView(explanation);
        java.util.Map<Integer,Integer> limits=new java.util.HashMap<>();java.util.Set<Integer> selected=new java.util.HashSet<>();
        for(String row:Control.itemLimits().split(";"))try{String[] b=row.split(":");limits.put(Integer.parseInt(b[0]),Integer.parseInt(b[1]));}catch(RuntimeException ignored){}
        for(String row:Control.itemRules().split(";"))try{String[] b=row.split(":");int id=Integer.parseInt(b[0]);selected.add(id);limits.put(id,Integer.parseInt(b[1]));}catch(RuntimeException ignored){}
        LinearLayout rows=new LinearLayout(activity);rows.setOrientation(LinearLayout.VERTICAL);ScrollView scroll=new ScrollView(activity);scroll.addView(rows);form.addView(scroll,new LinearLayout.LayoutParams(-1,dp(380)));
        java.util.Map<Integer,CheckBox> boxes=new java.util.LinkedHashMap<>();java.util.Map<Integer,EditText> inputs=new java.util.LinkedHashMap<>();
        Runnable populate=()->{for(String row:Control.itemCatalog().split("\n")){String[] b=row.split("\\|",-1);if(b.length!=3)continue;int id;try{id=Integer.parseInt(b[0]);}catch(NumberFormatException invalid){continue;}if(boxes.containsKey(id)){boxes.get(id).setText(I18n.format("items_dialog_in_bag",b[1],b[2]));continue;}
            LinearLayout line=new LinearLayout(activity);line.setOrientation(LinearLayout.HORIZONTAL);line.setGravity(Gravity.CENTER_VERTICAL);
            CheckBox box=new CheckBox(activity);box.setText(I18n.format("items_dialog_in_bag",b[1],b[2]));box.setChecked(selected.contains(id));line.addView(box,new LinearLayout.LayoutParams(0,-2,1));
            EditText cap=new EditText(dialogContext());cap.setInputType(InputType.TYPE_CLASS_NUMBER);cap.setSingleLine(true);cap.setHint(I18n.t("items_dialog_max_hint"));cap.setText(String.valueOf(limits.containsKey(id)?limits.get(id):100));cap.setContentDescription(I18n.format("items_dialog_max_desc",b[1]));SettingsUi.enabled(cap,enabled.isChecked()&&box.isChecked());box.setOnCheckedChangeListener((button,checked)->SettingsUi.enabled(cap,enabled.isChecked()&&checked));line.addView(cap,new LinearLayout.LayoutParams(dp(80),-2));rows.addView(line);styleTree(line);boxes.put(id,box);inputs.put(id,cap);
        }};populate.run();
        Runnable dependencies=()->{for(java.util.Map.Entry<Integer,CheckBox> entry:boxes.entrySet()){SettingsUi.enabled(entry.getValue(),enabled.isChecked());SettingsUi.enabled(inputs.get(entry.getKey()),enabled.isChecked()&&entry.getValue().isChecked());}};
        enabled.setOnCheckedChangeListener((v,on)->dependencies.run());dependencies.run();
        TextView status=new TextView(activity);status.setText(Control.itemStatus());form.addView(status);
        AlertDialog dialog=Theme.builder(dialogContext()).setTitle(I18n.t("items_dialog_title")).setView(form).setNegativeButton(I18n.t("cancel"),null).setPositiveButton(I18n.t("items_dialog_save"),null).create();
        final Runnable[] poll=new Runnable[1];poll[0]=()->{if(!dialog.isShowing())return;Control.requestItemCatalog();populate.run();dependencies.run();status.setText(Control.itemStatus());handler.postDelayed(poll[0],1000);};
        itemDialogs.add(dialog);
        dialog.setOnDismissListener(d->{handler.removeCallbacks(poll[0]);itemDialogs.remove(dialog);});dialog.show();Theme.chrome(dialog);styleTree(form);handler.post(poll[0]);
        dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v->{StringBuilder rules=new StringBuilder(),all=new StringBuilder();for(java.util.Map.Entry<Integer,EditText> e:inputs.entrySet()){int cap;try{cap=Integer.parseInt(e.getValue().getText().toString().trim());if(cap<0||cap>100000)throw new NumberFormatException();}catch(NumberFormatException invalid){e.getValue().setError(I18n.t("items_dialog_range_error"));return;}String rule=e.getKey()+":"+cap+";";all.append(rule);if(boxes.get(e.getKey()).isChecked())rules.append(rule);}
            Control.saveItemRules(enabled.isChecked(),rules.toString(),all.toString());dialog.dismiss();host.refresh();});
    }

    private void editConcealUsernameText(){
        LinearLayout form=new LinearLayout(activity);form.setOrientation(LinearLayout.VERTICAL);form.setPadding(dp(24),dp(8),dp(24),dp(8));
        EditText field=new EditText(dialogContext());field.setSingleLine(true);field.setHint(Control.CONCEAL_USERNAME_DEFAULT);
        field.setText(Control.concealUsernameText());field.setSelectAllOnFocus(true);
        field.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD);
        field.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(Control.CONCEAL_USERNAME_MAX_LEN)});
        form.addView(field);
        AlertDialog dialog=Theme.builder(dialogContext()).setTitle(I18n.t("conceal_dialog_title")).setView(form)
            .setNeutralButton(I18n.t("default_value"),(d,w)->{Control.setConcealUsernameText(Control.CONCEAL_USERNAME_DEFAULT);host.refresh();})
            .setNegativeButton(I18n.t("cancel"),null).setPositiveButton(I18n.t("apply"),null).create();
        DialogLifecycle.bind(activity,dialog,null);
        dialog.setOnShowListener(d->{Theme.chrome(dialog);dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v->{
            String entered=field.getText().toString().trim();
            if(!Control.validConcealUsernameText(entered)){field.setError(I18n.format("conceal_dialog_error",Control.CONCEAL_USERNAME_MAX_LEN));return;}
            Control.setConcealUsernameText(entered);host.refresh();dialog.dismiss();
        });});
        dialog.show();styleTree(form);
    }
    void refresh() {
        if(!appliedLocale.equals(I18n.activeTag())||!appliedSetting.equals(Control.uiLanguage())){ rebuildForLanguage(); return; }
        Updater.check(activity);
        refreshHome();
        darkSwitch.setChecked(Control.darkTheme());
        acrylicSwitch.setChecked(Control.acrylicUi());
        iconsOnlySwitch.setChecked(Control.quickMenuIconsOnly());
        refreshLocationStatus();
        refreshDiagnostics();
        refreshSummaryVisibility();
        refreshTransfer();
        refreshAutoPurify(false);
        refreshVgpStatus();
        refreshIncubation();
        refreshVgpOptions();
        refreshBuddy();
        refreshGifts();
        refreshBattles();
        refreshRocket();
        refreshItems();
        refreshQuickCatch();
        refreshLocationOptions();
        refreshThrows();
        skipCutscenesSwitch.setChecked(Control.skipCutscenes());friendEggSwitch.setChecked(Control.friendLevelUpLuckyEgg());concealUsernameSwitch.setChecked(Control.concealUsername());if(bulkTransferSwitch!=null)bulkTransferSwitch.setChecked(Control.bulkTransferSpecials());
        if(concealUsernameValue!=null)set(concealUsernameValue,I18n.format("replacement_name",Control.concealUsernameText()));if(concealUsernameValue!=null)concealUsernameValue.setEnabled(Control.concealUsername());
        routeGiftSwitch.setChecked(Control.routeGiftExchange());
        batteryWorldSwitch.setChecked(Control.batteryNoWorld());
        batteryResSwitch.setChecked(Control.batteryLowRes());batteryFpsSwitch.setChecked(Control.batteryFps20());batteryQualitySwitch.setChecked(Control.batteryLowQuality());proximityPocketSwitch.setChecked(Control.proximityPocketMode());
        status(cutsceneStatus,Control.cutsceneSkipStatus());
        refreshHealing();
        refreshSmartBattle();
        refreshDependencies();
    }

    private void refreshDependencies(){
        for(CheckBox box:vgpChoices)SettingsUi.enabled(box,Control.vgpOverlay());
        SettingsUi.enabled(vgpStatusToggle,Control.vgpOverlay());
        SettingsUi.enabled(vgpCooldownStop,Control.vgpOverlay());SettingsUi.enabled(vgpTimer,Control.vgpOverlay());smartRefresh.run();
        for(CheckBox box:transferProtection)SettingsUi.enabled(box,Control.autoTransferEnabled());
        SettingsUi.enabled(transferKeepList,Control.autoTransferEnabled());
        if(transferKeepIvRow!=null)SettingsUi.enabled(transferKeepIvRow,Control.autoTransferEnabled());
        if(transferKeepLevelRow!=null)SettingsUi.enabled(transferKeepLevelRow,Control.autoTransferEnabled());
        SettingsUi.enabled((View)transferOverlaySwitch.getParent(),Control.autoTransferEnabled());
        // Evolve before transferring needs the auto-transfer master; its options need the feature on, and
        // the selected-species list only matters in "Selected species only" mode.
        SettingsUi.enabled((View)evolveTransferSwitch.getParent(),Control.autoTransferEnabled());
        boolean evolveOn=Control.autoTransferEnabled()&&Control.evolveTransferEnabled();
        SettingsUi.enabled(evolveTransferStages,evolveOn);
        SettingsUi.enabled(evolveTransferMaxCandy,evolveOn);
        SettingsUi.enabled(evolveTransferMode,evolveOn);
        SettingsUi.enabled(evolveTransferList,evolveOn&&Control.evolveTransferMode()==1);
        SettingsUi.enabled(incubatorPriority,Control.autoIncubate()&&Control.incubatorAvailable());
        SettingsUi.enabled(giftChoices[2],!GiftBatchSettings.running());
        if (pinPostcardsChoice != null) SettingsUi.enabled(pinPostcardsChoice, !GiftBatchSettings.running());
        SettingsUi.enabled((View)joystickSwitch.getParent(),Control.desiredEnabled());
        if(joystickRadiusRow!=null)SettingsUi.enabled(joystickRadiusRow,Control.desiredEnabled()&&Control.joystickVisible());
        SettingsUi.enabled(mapTap,Control.desiredEnabled()&&Control.quickBallConfigured());
        boolean autoPurifyOn=Control.autoPurifyEnabled();
        SettingsUi.enabled((View)autoPurifyHighIvSwitch.getParent(),autoPurifyOn);
        SettingsUi.enabled((View)autoPurifyPvpSwitch.getParent(),autoPurifyOn);
        SettingsUi.enabled(autoPurifyDustRow,autoPurifyOn);
        SettingsUi.enabled(autoPurifyCandyRow,autoPurifyOn);
        for(View v:spoofGated)SettingsUi.enabled(v,Control.desiredEnabled());
    }

    private void refreshLocationStatus() {
        if(uiScale!=null)set(uiScale,I18n.format("ui_scale",Control.uiScalePercent()));
        set(coords,String.format(Locale.US,"%.6f, %.6f",Control.engine.latitude,Control.engine.longitude));
        set(speedReadout,I18n.format("speed_kmh",Control.engine.speedKmh));
        if(statsCard!=null)statsCard.refresh(false);
        MotionEngine.RouteProgress route=Control.engine.routeProgress();
        locationSwitch.setChecked(Control.desiredEnabled());
        String movement=!Control.desiredEnabled()?I18n.t("status_device_location"):Control.engine.enabled ? (Control.engine.walking ? I18n.t("status_walking") : I18n.t("toggle_on")) : I18n.t("status_waiting_adapter");
        if (route.total>1 && route.active) movement=I18n.format("status_route_progress",route.visited+1,route.total,route.remainingMeters);
        else if (route.total>1 && route.visited==route.total) movement=I18n.t("status_route_complete");
        set(homeStatus,!Control.desiredEnabled()?I18n.t("status_device_location_title"):movement);
        if(homeDot!=null)homeDot.setColor(telemetryColor());
        set(state,I18n.format("status_coordinate_reads",Control.connection,movement,Control.latitudeReads,Control.longitudeReads));
        set(steeringStatus,Control.cameraSteeringConfigured() ? Control.cameraSteeringStatus() : I18n.t("joystick_follows_camera"));
    }

    private void refreshDiagnostics() {
        cameraRoot.setVisibility(Control.cameraDiagnosticsConfigured() ? View.VISIBLE : View.GONE);
        status(cameraStatus,Control.cameraDiagnosticStatus());
        set(cameraSample,Control.cameraDiagnosticRunning() ? I18n.t("status_camera_sampling") : I18n.t("button_sample_camera"));
        cameraSample.setEnabled(Control.cameraDiagnosticsReady() && !Control.cameraSamplePending());
        interactionRoot.setVisibility(Control.interactionDiagnosticsConfigured() ? View.VISIBLE : View.GONE);
        status(interactionStatus,Control.interactionDiagnosticStatus());
        set(interactionCapture,Control.interactionDiagnosticRunning() ? I18n.t("status_stop_capture") : I18n.t("button_capture_interaction"));
        interactionCapture.setEnabled(Control.interactionDiagnosticRunning() || (Control.interactionDiagnosticsReady() && !Control.interactionTracePending()));
    }

    private void refreshSummaryVisibility() {
        boolean summary = Control.quickSummaryConfigured(), ball = Control.quickBallConfigured();
        for(View root:summaryGated)root.setVisibility(summary ? View.VISIBLE : View.GONE);
        for(View root:ballGated)root.setVisibility(ball ? View.VISIBLE : View.GONE);
        for(TextView note:summaryNotes)note.setVisibility(summary ? View.GONE : View.VISIBLE);
        for(TextView note:ballNotes)note.setVisibility(summary && ball ? View.GONE : View.VISIBLE);
    }

    private void refreshTransfer() {
        status(quickSummaryStatus,Control.quickSummaryStatus());
        autoTransferSwitch.setChecked(Control.autoTransferEnabled());
        showKeepIv(false);showKeepLevel(false);
        for(int i=0;i<transferProtection.length;i++)transferProtection[i].setChecked((Control.transferProtect()&(1<<i))!=0);
        for(int i=0;i<3;i++){pvpKeep[i].setChecked(Control.pvpKeep(i));set(pvpRank[i],I18n.format("pvp_top",Control.pvpRank(i)));pvpRank[i].setEnabled(Control.pvpKeep(i));}
        if(transferKeepList!=null){String kept=Control.transferKeepSpecies();int n=kept.isEmpty()?0:kept.split(",").length;set(transferKeepList,n>0?I18n.format("custom_keep_list_count",n):I18n.t("custom_keep_list"));}
        if(transferOverlaySwitch!=null){transferOverlaySwitch.setChecked(Control.transferOverlayEnabled());transferOverlaySwitch.setEnabled(Control.autoTransferEnabled());transferOverlaySwitch.setAlpha(1f);}
        if(evolveTransferSwitch!=null)evolveTransferSwitch.setChecked(Control.evolveTransferEnabled());
        set(evolveTransferStages,I18n.format("evolve_stages",Control.evolveTransferStages()==2?I18n.t("evolve_all_stages"):I18n.t("evolve_once")));
        set(evolveTransferMaxCandy,I18n.format("evolve_max_candy",Control.evolveTransferMaxCandy()==0?I18n.t("evolve_no_limit"):String.valueOf(Control.evolveTransferMaxCandy())));
        set(evolveTransferMode,I18n.format("evolve_applies",Control.evolveTransferMode()==1?I18n.t("evolve_selected_only"):I18n.t("evolve_current_rules")));
        if(evolveTransferList!=null){String sel=Control.evolveTransferSpecies();int n=sel.isEmpty()?0:sel.split(",").length;set(evolveTransferList,n>0?I18n.format("selected_species_count",n):I18n.t("selected_species"));}
        status(transferStatus,Control.transferStatus());
    }

    private void refreshVgpStatus() {
        vgpSwitch.setChecked(Control.vgpOverlay());status(vgpStatus,Control.vgpStatus());
    }

    private void refreshIncubation() {
        incubatorSwitch.setChecked(Control.autoIncubate());
        incubatorSwitch.setEnabled(Control.incubatorAvailable());
        set(incubatorPriority,I18n.t(Control.incubateLongest()?"incubator_priority_longest":"incubator_priority_shortest"));
        status(incubatorStatus,Control.autoIncubate() ? Control.incubatorStatus() : I18n.t("off"));
        if (eggPreviewSwitch != null) eggPreviewSwitch.setChecked(Control.eggPreview());
        status(eggPreviewStatus, Control.eggPreviewStatus());
    }

    private void refreshVgpOptions() {
        for(int i=0;i<vgpChoices.length;i++)vgpChoices[i].setChecked((Control.vgpOptionsSetting()&(1<<i))!=0);
        vgpStatusToggle.setChecked(Control.vgpStatusOverlay());
        vgpCooldownStop.setChecked(Control.vgpStopOnCooldown());
        if(vgpTimer!=null)NewFeatures.setLabel(vgpTimer,timerLabel());
    }

    private void refreshBuddy() {buddyRefresh.run();status(buddyStatus,BuddyEmotionSettings.status());}

    private void refreshGifts() {
        for(int i=0;i<3;i++)giftChoices[i].setChecked((Control.giftOptions()&(1<<i))!=0);
        if (pinPostcardsChoice != null) pinPostcardsChoice.setChecked(GiftBatchSettings.pinPostcardsDefault());
        status(giftStatus,Control.giftStatus());
    }

    private void refreshBattles() {
        for(int i=0;i<10;i++)battleChoices[i].setChecked((Control.battleOptionsSetting()&(1<<i))!=0);status(battleStatus,Control.battleStatus());
        gymRepeatSwitch.setChecked(Control.gymRepeatSetting());
        raidPremiumSwitch.setChecked(Control.raidPremiumCatch());
    }

    private void refreshRocket() {
        for(int i=0;i<3;i++)rocketChoices[i].setChecked((Control.rocketOptionsSetting()&(1<<i))!=0);status(rocketStatus,Control.rocketStatus());
    }

    private void refreshItems() {
        set(itemSettings,I18n.format("auto_transfer_items_state",Control.itemTransferEnabled()?I18n.t("toggle_on"):I18n.t("toggle_off")));status(itemStatus,Control.itemStatus());
    }

    private void refreshQuickCatch() {
        berrySwitch.setChecked(Control.encounterBerryEnabled());
        set(berryPriority,I18n.format("berry_priority",BerryPriorityPicker.summary()));
        berryPicker.refresh();
        quickSpinSwitch.setChecked(Control.quickSpinEnabled());radiusSpinSwitch.setChecked(Control.radiusSpin());showRewardsSwitch.setChecked(Control.showRewards());status(quickSpinStatus,Control.quickSpinStatus());
        luckyEggSwitch.setChecked(Control.autoLuckyEgg());starPieceSwitch.setChecked(Control.autoStarPiece());
        set(quickSummaryLabel,Control.quickSummaryAutoDismiss() ? I18n.t("quick_catch") : I18n.t("faster_catch_summary"));
        quickSummarySwitch.setChecked(Control.quickSummaryEnabled());
        quickSummarySwitch.setEnabled(Control.quickSummaryConfigured());
        catchPreviewSwitch.setChecked(Control.catchPreview());
        catchPreviewSwitch.setEnabled(Control.quickBallConfigured());
        status(quickBallStatus,Control.quickBallStatus());
    }

    private static int scaledDefaultJoystickRadius(){
        return Math.round(Control.JOYSTICK_RADIUS_DEFAULT*Control.uiScalePercent()/100f);
    }
    private static int displayedJoystickRadius(){
        if(!Control.joystickScalesWithUi())return Control.joystickRadius();
        return Math.max(Control.JOYSTICK_RADIUS_MIN,Math.min(Control.JOYSTICK_RADIUS_MAX,scaledDefaultJoystickRadius()));
    }
    private static String joystickRadiusLabel(){
        return Control.joystickScalesWithUi()?I18n.format("ui_scale_dp_value",scaledDefaultJoystickRadius()):I18n.format("dp_value",Control.joystickRadius());
    }
    private void refreshLocationOptions() {
        for(int i=0;i<quickMenuChoices.length;i++)quickMenuChoices[i].setChecked(Control.quickMenuVisible(1<<i));
        if(!quickMenuDrag.dragging())arrangeQuickMenuList();
        if(joystickRadiusSlider!=null&&!joystickRadiusDragging){
            int progress=displayedJoystickRadius()-Control.JOYSTICK_RADIUS_MIN;
            if(joystickRadiusSlider.getProgress()!=progress)joystickRadiusSlider.setProgress(progress);
            set(joystickRadiusValue,joystickRadiusLabel());
            if(joystickScaleCheck!=null)joystickScaleCheck.setChecked(Control.joystickScalesWithUi());
        }
        idleWalkSwitch.setChecked(Control.idleWalking());idleWalkSwitch.setEnabled(Control.desiredEnabled());idleWalkSwitch.setAlpha(Control.desiredEnabled()?1f:.45f);
        set(mapTap,mapTapLabel());
        mapTap.setEnabled(Control.quickBallConfigured());
        spawnSwitch.setChecked(Control.spawnBooster());spawnSwitch.setEnabled(Control.spawnAllowed());status(spawnStatus,Control.spawnStatus());
        localTimeSwitch.setChecked(Control.localTimeOverlay());
        skipTeleportSwitch.setChecked(Control.skipTeleportConfirm());
        encounterCounterSwitch.setChecked(Control.encounterCounter());encounterOverlaySwitch.setChecked(Control.encounterOverlay());
        SettingsUi.enabled(encounterOverlaySwitch,Control.encounterCounter());
        if(current<0)set(title,EncounterCounter.title());
    }

    // Indexed by IV mode: 0 off, 1 level and attack/defense/stamina, 2 level and percent, 3 all three.
    private static String storageIvLabel(){int m=Control.storageIvMode();return I18n.format("storage_iv",m<=0?I18n.t("off"):ivMode(m));}
    

    private void refreshThrows() {
        set(throwGrade,throwGradeLabel());
        throwGrade.setEnabled(Control.quickBallConfigured()&&Control.throwVariety()==0);
        set(throwVariety,throwVarietyLabel());
        throwVariety.setEnabled(Control.quickBallConfigured());
        curveSwitch.setChecked(Control.throwCurve());curveSwitch.setEnabled(Control.quickBallConfigured());
        alwaysHitSwitch.setChecked(Control.throwAlwaysHit());alwaysHitSwitch.setEnabled(Control.throwAlwaysHitReady() || Control.throwAlwaysHit());
        arSwitch.setChecked(Control.throwAr());arSwitch.setEnabled(Control.throwArReady());
        blockNonShinySwitch.setChecked(Control.blockNonShiny());
        catchChanceSwitch.setChecked(Control.catchChanceShown());autoBallSwitch.setChecked(Control.autoBall());
        set(autoBallTarget,I18n.format("auto_ball_target",Control.autoBallTarget()));autoBallTarget.setEnabled(Control.autoBall());
        autoThrowSwitch.setChecked(Control.autoThrow());
        autoThrowMapSwitch.setChecked(Control.autoThrowOnMap());
        autoThrowMapSwitch.setEnabled(Control.autoThrow());
        set(areaCatch,areaCatchLabel());areaCatch.setEnabled(Control.autoThrow()&&Control.autoThrowOnMap());
        set(ivCatchMode,I18n.format("iv_encounter",Control.ivCatchMode()<=0?I18n.t("off"):ivMode(Control.ivCatchMode())));ivCatchMode.setEnabled(Control.quickBallConfigured());
        set(ivOwnedMode,I18n.format("iv_stats_screen",Control.ivOwnedMode()<=0?I18n.t("off"):ivMode(Control.ivOwnedMode())));ivOwnedMode.setEnabled(Control.quickBallConfigured());
        set(storageIv,storageIvLabel());
        String ivText=Control.ivDisplayStatus(), storageText=Control.storageIvStatus();
        status(ivStatus,ivText.isEmpty()?storageText:storageText.isEmpty()?ivText:ivText+"\n"+storageText);
    }
}
