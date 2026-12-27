package dev.pgrazor;

import android.app.Activity;
import android.app.Dialog;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.Rect;
import android.graphics.RenderEffect;
import android.graphics.Shader;
import android.graphics.drawable.RippleDrawable;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.*;
import android.widget.*;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Compact vertical icon+text quick menu toggled by the R launcher (PGSharp-style).
 * Icons are the shared {@link MenuIcon} glyphs, also used by the settings home screen. Theme and the
 * walking-speed caption follow {@link Control}; map/autowalk/location actions are delegated
 * to the host through {@link Listener} so map handling is never duplicated here.
 *
 * <p>This menu is a single floating surface with collapsible sections. Floating HUD chrome (the
 * cooldown timer, HUD stats overlay and GBL box) is never a child of this view or its Dialog: Pad
 * hosts those separately in its overlay layer so they cannot overlap a row or leave a stray bar
 * when this menu collapses.
 */
public final class QuickMenu {
    public interface Listener {
        void onMap();
        /** Cycles the walk speed and returns the new value (km/h); the caption refreshes from it. */
        double onCycleWalkSpeed();
        void onAutoWalk();
        void onGameRoutes();
        void onFeeds();
        void onFavorites();
        void onHotspots();
        void onTeleport();
        void onAccounts();
        void onSettings();
        /** Asks to hide every PGRazor overlay (three fingers on screen show them again). */
        void onHideOverlays();
        boolean onToggleHudStats();
        boolean isHudStatsEnabled();
        void onToggleAllOverlays();
        boolean areOverlaysHidden();
        void refresh();
    }

    static final int MAP = MenuIcon.MAP, WALK = MenuIcon.WALK, AUTOWALK = MenuIcon.AUTOWALK, FEEDS = MenuIcon.FEEDS, FAVORITES = MenuIcon.FAVORITES, TELEPORT = MenuIcon.TELEPORT,
        ACCOUNTS = MenuIcon.ACCOUNTS, SETTINGS = MenuIcon.SETTINGS, EVENTS = MenuIcon.EVENTS, AUTOMATION = MenuIcon.AUTOMATION, HIDE = MenuIcon.HIDE, ROUTES = MenuIcon.ROUTES, RESEARCH = MenuIcon.RESEARCH;

    static final class Entry {
        final String label;
        final String key;
        final int icon;
        Entry(String label, String key, int icon) { this.label = label; this.key = key; this.icon = icon; }
    }

    // Both the popup and the customizer use this append-only order. The saved bit is
    // 1 << index, independent of the icon ID and the user's drag order.
    static final Entry[] CUSTOMIZABLE = {
        new Entry("Map", "qm_entry_map", MenuIcon.MAP),
        new Entry("Walking speed", "qm_entry_walk_speed", MenuIcon.WALK),
        new Entry("Autowalk", "qm_entry_autowalk", MenuIcon.AUTOWALK),
        new Entry("In-game Routes", "qm_entry_routes", MenuIcon.ROUTES),
        new Entry("Feeds", "qm_entry_feeds", MenuIcon.FEEDS),
        new Entry("Favorites", "qm_entry_favorites", MenuIcon.FAVORITES),
        new Entry("Hotspots", "qm_entry_hotspots", MenuIcon.HOTSPOTS),
        new Entry("Teleport", "qm_entry_teleport", MenuIcon.TELEPORT),
        new Entry("Switch account", "qm_entry_accounts", MenuIcon.ACCOUNTS),
        new Entry("Events", "qm_entry_events", MenuIcon.EVENTS),
        new Entry("Automation", "qm_entry_automation", MenuIcon.AUTOMATION),
        new Entry("Research", "qm_entry_research", MenuIcon.RESEARCH),
        new Entry("Hide overlay", "qm_entry_hide", MenuIcon.HIDE),
        new Entry("Auto throw", "qm_entry_auto_throw", MenuIcon.CATCH),
        new Entry("Game map tap", "qm_entry_map_tap", MenuIcon.MAP_TAP),
        new Entry("Send & Open Gifts", "qm_entry_gifts", MenuIcon.BOX),
        new Entry("Autopilot: shinies only", "qm_entry_shiny_only", MenuIcon.SHINY),
        new Entry("Transfer catches", "qm_entry_transfer", MenuIcon.BAG),
        new Entry("Mini window", "qm_entry_pip", MenuIcon.PIP),
        new Entry("HUD", "qm_entry_hud", MenuIcon.STATS)
    };
    private static final int AUTO_THROW_BIT = 8192, MAP_TAP_BIT = 16384, GIFTS_BIT = 32768, SHINY_ONLY_BIT = 65536, AUTO_TRANSFER_BIT = 131072, PIP_BIT = 262144;
    private static final String[] MAP_TAP_LABELS = {"Off", "Walk", "Teleport", "Walk / double tap teleport"};
    private static final int HUD_STATS_BIT = 524288;
    private static final int HUD_ENTRY_ID = 19;
    private static final String[] HUD_STAT_KEYS = {
        "stats_label_xp", "stats_label_stardust", "stats_label_caught", "stats_label_seen",
        "stats_label_pokestops", "stats_label_walked", "stats_label_hatched"
    };
    private final List<View> rows = new ArrayList<>();
    private final List<Integer> visibilityBits = new ArrayList<>();
    private final List<LinearLayout> categoryHeaders = new ArrayList<>();
    private final List<TextView> categoryLabels = new ArrayList<>();
    private final List<TextView> categoryCounts = new ArrayList<>();
    private final List<TextView> categoryArrows = new ArrayList<>();
    private final List<MenuIcon> categoryIcons = new ArrayList<>();
    private final List<LinearLayout> categoryIconTiles = new ArrayList<>();
    private final List<List<Integer>> categoryItems = new ArrayList<>();
    private final List<TextView> hudOptionLabels = new ArrayList<>();
    private final List<TextView> hudOptionHeadings = new ArrayList<>();
    private final List<Switch> hudStatSwitches = new ArrayList<>();
    private int appliedHidden = -1;
    private int[] appliedOrder;
    private int expandedCategory = Control.quickMenuExpandedCategory();
    private int appliedExpandedCategory = Integer.MIN_VALUE;
    private int appliedIconMode = -1;
    private int shownX=-1,shownY=-1,shownWidth=-1,shownHeight=-1;
    private final Activity activity;
    private final Listener listener;
    private final ViewGroup parent;
    private final View anchor;
    private final FrameLayout root;
    private final ImageView backdrop;
    private final View tint;
    private final LinearLayout card;
    private final LinearLayout header;
    private final ScrollView viewport;
    private TextView headerMark, headerTitle, headerCaption, headerClose;
    private LinearLayout hudOptionsPanel;
    private LinearLayout hudOptionsToggle;
    private TextView hudOptionsArrow;
    private boolean hudOptionsExpanded;
    private Switch allOverlaysSwitch;
    private TextView walkLabel, autoThrowLabel, autoThrowValue, mapTapLabel, mapTapValue;
    private TextView shinyOnlyLabel, shinyOnlyValue, autoTransferLabel, autoTransferValue;
    private TextView hudStatsLabel, hudStatsValue;
    private final Dialog popup;
    private final Handler backdropHandler=new Handler(Looper.getMainLooper());
    private final Runnable nextBackdrop=this::captureBackdrop;
    private boolean copyingBackdrop;
    private int backdropGeneration;
    private final List<TextView> rowLabels = new ArrayList<>();
    private final List<MenuIcon> rowIcons = new ArrayList<>();
    private final List<LinearLayout> iconTiles = new ArrayList<>();
    private final List<Boolean> rowEnabled = new ArrayList<>();
    // Fixed dark slate QuickMenu palette: one dark translucent container (#1B2026 @ 0xE6) with
    // 1 dp #2E3742 dividers, independent of the light/dark app theme so no light surface bleeds through.
    private static final int QM_SURFACE = 0xe61b2026;
    private static final int QM_RAISED = 0xcc242b33;
    private static final int QM_BORDER = 0xff2e3742;
    private static final int QM_INK = 0xffeef2f5;
    private static final int QM_MUTED = 0xffa7b0ba;
    private static final int QM_ACCENT = 0xff45e1ba;
    private static final int QM_ACCENT_SOFT = 0x1f45e1ba;
    private static final int QM_ACCENT_FILL = 0xff0b6e58;
    private static final int QM_ACCENT_INK = 0xff06231d;
    private static final int QM_RIPPLE = 0x3345e1ba;
    private static final int CARD_WIDTH = 208;
    private static final int ICON_CARD_WIDTH = 72;
    private int appliedRowLimit = -1;
    private final View.OnLayoutChangeListener parentLayoutListener=(v,l,t,r,b,ol,ot,or,ob)->{
        if(isShowing()&&(r-l!=or-ol||b-t!=ob-ot))position();
    };

    public QuickMenu(Activity activity, ViewGroup parent, View anchor, Listener listener) {
        this.activity = activity; this.parent=parent; this.anchor = anchor; this.listener = listener;
        root = new FrameLayout(activity);
        root.setOutlineProvider(new ViewOutlineProvider(){
            @Override public void getOutline(View view,android.graphics.Outline outline){
                outline.setRoundRect(0,0,view.getWidth(),view.getHeight(),dp(Theme.RADIUS_CARD));
            }
        });
        root.setClipToOutline(true);
        backdrop=new ImageView(activity);
        backdrop.setScaleType(ImageView.ScaleType.FIT_XY);
        if(Build.VERSION.SDK_INT>=31)backdrop.setRenderEffect(RenderEffect.createBlurEffect(dp(18),dp(18),Shader.TileMode.CLAMP));
        root.addView(backdrop,new FrameLayout.LayoutParams(-1,-1));
        tint=new View(activity);
        root.addView(tint,new FrameLayout.LayoutParams(-1,-1));

        card = new LinearLayout(activity); card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(0, dp(6), 0, dp(6));
        card.setShowDividers(LinearLayout.SHOW_DIVIDER_MIDDLE);
        card.setDividerDrawable(qmHairline());
        card.setDividerPadding(dp(12));
        header = createHeader();
        for (int i = 0; i < QuickMenuCategories.COUNT; i++) {
            categoryItems.add(new ArrayList<>());
            categoryHeaders.add(createCategoryHeader(i));
        }
        // Rows are made in entry-ID order (CUSTOMIZABLE), then placed by the saved order in arrange().
        row(MAP, "qm_entry_map", true, listener::onMap, 1);
        LinearLayout walkRow = (LinearLayout) row(WALK, "qm_row_walk", true, this::onWalk, 2); walkLabel = (TextView) walkRow.getChildAt(2);
        styleWalkBadge();
        row(AUTOWALK, "qm_entry_autowalk", true, listener::onAutoWalk, 4);
        row(ROUTES, "qm_entry_routes", true, listener::onGameRoutes, 8);
        row(FEEDS, "qm_entry_feeds", true, listener::onFeeds, 16);
        row(FAVORITES, "qm_entry_favorites", true, listener::onFavorites, 32);
        row(MenuIcon.HOTSPOTS, "qm_entry_hotspots", true, listener::onHotspots, 64);
        row(TELEPORT, "qm_entry_teleport", true, listener::onTeleport, 128);
        row(ACCOUNTS, "qm_entry_accounts", true, listener::onAccounts, 256);
        row(EVENTS, "qm_entry_events", true, () -> dev.pgrazor.events.EventPanel.showSelector(activity, Control.darkTheme()), 512);
        row(AUTOMATION, "qm_entry_automation", true, () -> AutomationPanel.show(activity), 1024);
        row(RESEARCH, "qm_entry_research", true, () -> ResearchSettings.show(activity), 2048);
        row(HIDE, "qm_entry_hide", true, listener::onHideOverlays, 4096);
        LinearLayout throwRow = (LinearLayout) row(MenuIcon.CATCH, "qm_entry_auto_throw", true, () -> {
            Control.setAutoThrow(!Control.autoThrow()); updateControls();
        }, AUTO_THROW_BIT);
        autoThrowLabel = (TextView) throwRow.getChildAt(1);
        autoThrowValue = addValueBadge(throwRow);
        LinearLayout tapRow = (LinearLayout) row(MenuIcon.MAP_TAP, "qm_entry_map_tap", true, () -> {
            Control.setMapTapMode((Control.mapTapMode()+1)%MAP_TAP_LABELS.length); updateControls();
        }, MAP_TAP_BIT);
        mapTapLabel = (TextView) tapRow.getChildAt(1);
        mapTapValue = addValueBadge(tapRow);
        row(MenuIcon.BOX, "qm_entry_gifts", true, () -> GiftBatchDialog.show(activity), GIFTS_BIT);
        // Autopilot's "Catch only shinies" option (no other catching reads it); it stays open like the other toggles.
        LinearLayout shinyRow = (LinearLayout) row(MenuIcon.SHINY, "qm_entry_shiny_only", true, () -> {
            SmartCatchSettings.setShinyOnly(!SmartCatchSettings.shinyOnly()); updateControls();
        }, SHINY_ONLY_BIT);
        shinyOnlyLabel = (TextView) shinyRow.getChildAt(1);
        shinyOnlyValue = addValueBadge(shinyRow);
        // The Pokémon & Transfer "Transfer new catches" switch (not item cleanup); it stays open like the other toggles.
        LinearLayout transferRow = (LinearLayout) row(MenuIcon.BAG, "qm_entry_transfer", true, () -> {
            Control.setAutoTransferEnabled(!Control.autoTransferEnabled()); updateControls();
        }, AUTO_TRANSFER_BIT);
        autoTransferLabel = (TextView) transferRow.getChildAt(1);
        autoTransferValue = addValueBadge(transferRow);
        // The game in Android's picture-in-picture window; its expand button brings it back.
        row(MenuIcon.PIP, "qm_entry_pip", true, () -> { hide(); PipMode.enter(activity); }, PIP_BIT);
        LinearLayout hudRow = (LinearLayout) row(MenuIcon.STATS, "qm_entry_hud", true, () -> {
            listener.onToggleHudStats();
            updateControls();
        }, HUD_STATS_BIT);
        hudStatsLabel = (TextView) hudRow.getChildAt(1);
        hudStatsValue = addValueBadge(hudRow);
        row(SETTINGS, "qm_row_settings", true, listener::onSettings, 0);
        hudOptionsPanel = createHudOptionsPanel();
        hudOptionsToggle = createHudOptionsToggle();
        arrange();
        viewport=new ScrollView(activity);viewport.setFillViewport(false);
        viewport.addView(card,new ScrollView.LayoutParams(-1,-2));
        root.addView(viewport,new FrameLayout.LayoutParams(-1,-1));
        root.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob)->{if(isShowing()&&(r-l!=or-ol||b-t!=ob-ot))position();});
        root.setOnApplyWindowInsetsListener((v,insets)->{if(isShowing())viewport.post(this::position);return insets;});
        parent.addOnLayoutChangeListener(parentLayoutListener);

        popup=new Dialog(activity,android.R.style.Theme_Material_Panel);
        popup.setContentView(root,new ViewGroup.LayoutParams(-1,-1));
        // Outside touches pass through to the game and the floating HUDs; they must never
        // dismiss this menu or steal the tap. Only the R toggle or the close row dismisses it.
        popup.setCancelable(true);popup.setCanceledOnTouchOutside(false);
        popup.setOnDismissListener(d->{
            shownX=shownY=shownWidth=shownHeight=-1;
            backdropGeneration++;
            copyingBackdrop=false;
            backdropHandler.removeCallbacks(nextBackdrop);
            backdrop.setImageDrawable(null);
        });
        Window popupWindow=popup.getWindow();
        if(popupWindow!=null){
            popupWindow.addFlags(android.view.WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                | android.view.WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL);
            popupWindow.clearFlags(android.view.WindowManager.LayoutParams.FLAG_DIM_BEHIND
                | android.view.WindowManager.LayoutParams.FLAG_WATCH_OUTSIDE_TOUCH);
            popupWindow.setDimAmount(0);popupWindow.setGravity(Gravity.TOP|Gravity.LEFT);popupWindow.setWindowAnimations(0);
            configureWindow(popupWindow);
        }
        applyTheme();
    }

    private LinearLayout createHudOptionsToggle() {
        LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(36));
        row.setPadding(dp(14), dp(2), dp(8), dp(2));
        row.setClickable(true);
        row.setFocusable(true);
        TextView label = SettingsUi.text(activity, I18n.t("qm_hud_options"), (int) Theme.TYPE_META, QM_MUTED);
        label.setTypeface(Theme.medium());
        label.setLetterSpacing(0.05f);
        hudOptionLabels.add(label);
        row.addView(label, new LinearLayout.LayoutParams(0, -2, 1f));
        hudOptionsArrow = SettingsUi.text(activity, "⌄", (int) Theme.TYPE_BODY, QM_ACCENT);
        hudOptionsArrow.setGravity(Gravity.CENTER);
        row.addView(hudOptionsArrow, new LinearLayout.LayoutParams(dp(28), dp(32)));
        row.setOnClickListener(v -> {
            hudOptionsExpanded = !hudOptionsExpanded;
            if (hudOptionsExpanded && hudOptionsPanel.getParent() == null) {
                int index = card.indexOfChild(hudOptionsToggle);
                if (index >= 0) card.addView(hudOptionsPanel, index + 1);
            } else if (!hudOptionsExpanded && hudOptionsPanel.getParent() != null) {
                card.removeView(hudOptionsPanel);
            }
            updateHudExpander();
            if (isShowing()) card.post(this::position);
        });
        row.setBackground(SettingsUi.ripple(SettingsUi.rounded(activity, QM_RAISED, 10)));
        updateHudExpander();
        return row;
    }

    private void updateHudExpander() {
        if (hudOptionsArrow != null) hudOptionsArrow.setText(hudOptionsExpanded ? "⌃" : "⌄");
        if (hudOptionsToggle != null) {
            hudOptionsToggle.setContentDescription(I18n.t("qm_hud_options") + (hudOptionsExpanded ? " ⌃" : " ⌄"));
        }
        if (hudOptionsPanel != null) {
            hudOptionsPanel.setVisibility(hudOptionsExpanded ? View.VISIBLE : View.GONE);
        }
    }

    private LinearLayout createHudOptionsPanel() {
        LinearLayout panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(dp(9), dp(6), dp(6), dp(6));
        panel.setBackground(SettingsUi.shape(activity, QM_RAISED, 10, QM_BORDER));

        TextView heading = SettingsUi.text(activity, I18n.t("qm_hud_options").toUpperCase(java.util.Locale.ROOT), (int) Theme.TYPE_MICRO, QM_ACCENT);
        heading.setTypeface(Theme.medium());
        heading.setLetterSpacing(0.06f);
        hudOptionLabels.add(heading);
        hudOptionHeadings.add(heading);
        panel.addView(heading);
        allOverlaysSwitch = optionSwitch(panel, I18n.t("qm_hud_show_overlays"));
        allOverlaysSwitch.setChecked(!listener.areOverlaysHidden());
        allOverlaysSwitch.setOnCheckedChangeListener((button, checked) -> {
            if (checked != !listener.areOverlaysHidden()) listener.onToggleAllOverlays();
        });

        TextView statsHeading = SettingsUi.text(activity, I18n.t("qm_hud_last_hour").toUpperCase(java.util.Locale.ROOT), (int) Theme.TYPE_MICRO, QM_ACCENT);
        statsHeading.setTypeface(Theme.medium());
        statsHeading.setLetterSpacing(0.06f);
        LinearLayout.LayoutParams statsHeadingParams = new LinearLayout.LayoutParams(-1, -2);
        statsHeadingParams.topMargin = dp(8);
        panel.addView(statsHeading, statsHeadingParams);
        hudOptionLabels.add(statsHeading);
        hudOptionHeadings.add(statsHeading);
        for (int i = 0; i < HUD_STAT_KEYS.length; i++) {
            final int metric = i;
            Switch stat = optionSwitch(panel, I18n.t(HUD_STAT_KEYS[i]));
            stat.setChecked((Control.hudStatsVisibleMask() & (1 << i)) != 0);
            stat.setOnCheckedChangeListener((button, checked) -> {
                int mask = Control.hudStatsVisibleMask();
                Control.setHudStatsVisibleMask(checked ? mask | (1 << metric) : mask & ~(1 << metric));
                listener.refresh();
            });
            hudStatSwitches.add(stat);
        }
        return panel;
    }

    private Switch optionSwitch(LinearLayout panel, String label) {
        LinearLayout row = new LinearLayout(activity);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(38));
        TextView text = SettingsUi.text(activity, label, (int) Theme.TYPE_META, QM_INK);
        text.setMaxLines(2);
        hudOptionLabels.add(text);
        row.addView(text, new LinearLayout.LayoutParams(0, -2, 1f));
        Switch toggle = new Switch(activity);
        toggle.setContentDescription(label);
        row.addView(toggle, new LinearLayout.LayoutParams(-2, -2));
        panel.addView(row);
        return toggle;
    }

    private LinearLayout createHeader() {
        LinearLayout banner = new LinearLayout(activity);
        banner.setOrientation(LinearLayout.HORIZONTAL);
        banner.setGravity(Gravity.CENTER_VERTICAL);
        banner.setPadding(dp(8), dp(6), dp(5), dp(6));
        banner.setMinimumHeight(dp(56));

        headerMark = SettingsUi.text(activity, "R", (int) Theme.TYPE_SECTION, QM_ACCENT_INK);
        headerMark.setTypeface(Theme.medium());
        headerMark.setGravity(Gravity.CENTER);
        banner.addView(headerMark, new LinearLayout.LayoutParams(dp(30), dp(30)));

        LinearLayout copy = new LinearLayout(activity);
        copy.setOrientation(LinearLayout.VERTICAL);
        copy.setPadding(dp(8), 0, 0, 0);
        headerTitle = SettingsUi.text(activity, "PGRazor", (int) Theme.TYPE_BODY, QM_INK);
        headerTitle.setTypeface(Theme.medium());
        headerCaption = SettingsUi.text(activity, "QUICK MENU", (int) Theme.TYPE_MICRO, QM_ACCENT);
        headerCaption.setLetterSpacing(0.1f);
        copy.addView(headerTitle);
        copy.addView(headerCaption);
        banner.addView(copy, new LinearLayout.LayoutParams(0, -2, 1f));

        headerClose = SettingsUi.text(activity, "×", (int) Theme.TYPE_SECTION, QM_MUTED);
        headerClose.setGravity(Gravity.CENTER);
        headerClose.setContentDescription("Close quick menu");
        headerClose.setBackground(SettingsUi.pressable(activity));
        headerClose.setClickable(true);
        headerClose.setFocusable(true);
        headerClose.setOnClickListener(v -> hide());
        banner.addView(headerClose, new LinearLayout.LayoutParams(dp(44), dp(44)));
        return banner;
    }

    private LinearLayout createCategoryHeader(int category) {
        LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(40));
        row.setPadding(dp(7), dp(3), dp(8), dp(3));
        row.setClickable(true);
        row.setFocusable(true);

        int iconKind = category == QuickMenuCategories.MOVEMENT ? MenuIcon.WALK
            : category == QuickMenuCategories.CATCHING ? MenuIcon.CATCH
            : category == QuickMenuCategories.AUTOMATION ? MenuIcon.AUTOMATION
            : category == QuickMenuCategories.EVENTS_GIFTING ? MenuIcon.EVENTS
            : category == QuickMenuCategories.OVERLAY_HUD ? MenuIcon.STATS : MenuIcon.SETTINGS;
        LinearLayout iconTile = new LinearLayout(activity);
        iconTile.setGravity(Gravity.CENTER);
        MenuIcon icon = new MenuIcon(activity, iconKind);
        iconTile.addView(icon, new LinearLayout.LayoutParams(dp(16), dp(16)));
        LinearLayout.LayoutParams iconParams = new LinearLayout.LayoutParams(dp(26), dp(26));
        iconParams.rightMargin = dp(6);
        row.addView(iconTile, iconParams);

        TextView label = SettingsUi.text(activity, I18n.t(QuickMenuCategories.labelKey(category)),
            (int) Theme.TYPE_META, QM_MUTED);
        label.setTypeface(Theme.medium());
        label.setLetterSpacing(0.06f);
        row.addView(label, new LinearLayout.LayoutParams(0, -2, 1f));

        TextView count = SettingsUi.text(activity, "0", (int) Theme.TYPE_MICRO, QM_ACCENT);
        count.setTypeface(Theme.medium());
        count.setGravity(Gravity.CENTER);
        count.setPadding(dp(7), dp(3), dp(7), dp(3));
        row.addView(count, new LinearLayout.LayoutParams(-2, -2));

        TextView arrow = SettingsUi.text(activity, "⌄", (int) Theme.TYPE_BODY, QM_ACCENT);
        arrow.setGravity(Gravity.CENTER);
        row.addView(arrow, new LinearLayout.LayoutParams(dp(26), dp(32)));
        row.setOnClickListener(v -> {
            expandedCategory = expandedCategory == category ? -1 : category;
            Control.setQuickMenuExpandedCategory(expandedCategory);
            if (arrange()) {
                if (isShowing()) card.post(this::position);
            }
        });

        categoryLabels.add(label);
        categoryCounts.add(count);
        categoryArrows.add(arrow);
        categoryIcons.add(icon);
        categoryIconTiles.add(iconTile);
        return row;
    }

    private View row(int kind, String label, boolean enabled, Runnable action, int visibilityBit) {
        LinearLayout r = new LinearLayout(activity); r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL); r.setMinimumHeight(dp(48)); r.setPadding(dp(6), dp(4), dp(7), dp(4));
        r.setClipChildren(true); r.setClipToPadding(true);
        LinearLayout iconTile = new LinearLayout(activity);
        iconTile.setGravity(Gravity.CENTER);
        MenuIcon icon = new MenuIcon(activity, kind); icon.disabled = !enabled; icon.accent = enabled;
        iconTile.addView(icon, new LinearLayout.LayoutParams(dp(20), dp(20)));
        r.addView(iconTile, new LinearLayout.LayoutParams(dp(30), dp(30)));
        TextView t = SettingsUi.text(activity, I18n.t(label), (int) Theme.TYPE_BODY, QM_INK);
        t.setTypeface(Theme.medium());
        t.setLineSpacing(0, 1.15f); t.setMaxLines(2); t.setEllipsize(android.text.TextUtils.TruncateAt.END); t.setPadding(dp(8), 0, dp(4), 0);
        r.addView(t, new LinearLayout.LayoutParams(0, -2, 1f));
        if (kind == WALK) {
            TextView speed = SettingsUi.text(activity, "", (int) Theme.TYPE_MICRO, QM_ACCENT);
            speed.setTypeface(Theme.mono()); speed.setSingleLine(true); speed.setGravity(Gravity.CENTER);
            speed.setPadding(dp(6), dp(4), dp(6), dp(4));
            r.addView(speed, new LinearLayout.LayoutParams(-2, -2));
        }
        if (enabled && action != null) {
            r.setClickable(true); r.setFocusable(true);
            r.setBackground(new RippleDrawable(ColorStateList.valueOf(QM_RIPPLE), null, SettingsUi.rounded(activity, 0x33ffffff, 8)));
            r.setOnClickListener(v -> {
                if(requiresSpoofing(visibilityBit)&&!Control.desiredEnabled()){
                    Toast.makeText(activity,"Turn on Location spoofing to use this.",Toast.LENGTH_SHORT).show();
                    return;
                }
                boolean closesMenu=kind!=WALK&&visibilityBit!=AUTO_THROW_BIT&&visibilityBit!=MAP_TAP_BIT&&visibilityBit!=SHINY_ONLY_BIT&&visibilityBit!=AUTO_TRANSFER_BIT&&visibilityBit!=HUD_STATS_BIT;
                // Dismiss synchronously, then invoke the action in this click. Deferring through
                // the popup's OnDismiss callback can race activity/dialog lifecycle transitions.
                if(closesMenu&&popup.isShowing())hide();
                action.run();
            });
        }
        rows.add(r); visibilityBits.add(visibilityBit);
        rowIcons.add(icon); rowLabels.add(t); rowEnabled.add(enabled); iconTiles.add(iconTile);
        return r;
    }

    // Match the live shortcut even when its row is hidden, especially Map vs. Game map tap.
    static void updateIconState(int bit, MenuIcon icon) {
        if (bit == AUTO_THROW_BIT) icon.setOff(!Control.autoThrow());
        else if (bit == MAP_TAP_BIT) {
            int mode = Control.mapTapMode();
            icon.setMode(mode);
            icon.setOff(mode == 0);
        } else if (bit == SHINY_ONLY_BIT) icon.setOff(!SmartCatchSettings.shinyOnly());
        else if (bit == AUTO_TRANSFER_BIT) icon.setOff(!Control.autoTransferEnabled());
    }

    private TextView addValueBadge(LinearLayout row) {
        TextView value = SettingsUi.text(activity, "OFF", (int) Theme.TYPE_MICRO, QM_MUTED);
        value.setTypeface(Theme.medium());
        value.setSingleLine(true);
        value.setGravity(Gravity.CENTER);
        value.setPadding(dp(6), dp(4), dp(6), dp(4));
        value.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        row.addView(value, new LinearLayout.LayoutParams(-2, -2));
        return value;
    }

    private void styleWalkBadge() {
        if (walkLabel == null) return;
        walkLabel.setBackground(SettingsUi.rounded(activity, QM_ACCENT_SOFT, 8));
        walkLabel.setTextColor(QM_ACCENT);
    }

    private boolean setState(TextView label, TextView value, String name, String state, boolean active, String description) {
        boolean changed = !name.contentEquals(label.getText()) || !state.contentEquals(value.getText())
            || !java.util.Objects.equals(value.getTag(), active);
        if (!name.contentEquals(label.getText())) label.setText(name);
        View row = (View) label.getParent();
        if (!description.equals(row.getContentDescription())) {
            row.setContentDescription(description);
        }
        if (!state.contentEquals(value.getText()) || !java.util.Objects.equals(value.getTag(), active)) {
            value.setText(state);
            value.setTextColor(active ? QM_ACCENT : QM_MUTED);
            value.setBackground(SettingsUi.shape(activity, active ? QM_ACCENT_SOFT : QM_RAISED,
                8, active ? QM_ACCENT : QM_BORDER));
            value.setTag(active);
        }
        return changed;
    }

    private static boolean requiresSpoofing(int bit) {
        return bit==1||bit==2||bit==4||bit==8||bit==16||bit==32||bit==64||bit==128||bit==MAP_TAP_BIT;
    }

    private void onWalk() {
        listener.onCycleWalkSpeed();
        updateWalk();
        // Keep the menu open so the user can keep cycling the speed quickly.
    }
    private void updateWalk() {
        if (walkLabel == null) return;
        String text = I18n.format("speed_kmh", Control.engine.speedKmh);
        if (!text.contentEquals(walkLabel.getText())) walkLabel.setText(text);
        ((View) walkLabel.getParent()).setContentDescription(I18n.t("qm_entry_walk_speed") + ": " + text);
    }

    private void updateControls() {
        boolean hudOn = listener.isHudStatsEnabled();
        boolean throwOn = Control.autoThrow();
        int tapMode = Control.mapTapMode();
        String tapLabel = MAP_TAP_LABELS[tapMode];
        String tapValue = tapMode == 0 ? "OFF" : tapMode == 1 ? "WALK" : tapMode == 2 ? "TELEPORT" : "WALK + TAP";
        boolean shinyOn = SmartCatchSettings.shinyOnly();
        boolean transferOn = Control.autoTransferEnabled();
        boolean changed = setState(hudStatsLabel, hudStatsValue, I18n.t("qm_entry_hud"), hudOn ? "ON" : "OFF", hudOn, I18n.t("qm_entry_hud") + ": " + (hudOn ? "On" : "Off"));
        changed |= setState(autoThrowLabel, autoThrowValue, I18n.t("qm_entry_auto_throw"), throwOn ? "ON" : "OFF", throwOn, I18n.format("qm_auto_throw_state", throwOn ? "On" : "Off"));
        changed |= setState(mapTapLabel, mapTapValue, I18n.t("qm_entry_map_tap"), tapValue, tapMode != 0, I18n.format("qm_map_tap_state", I18n.t(MAP_TAP_LABELS[tapMode])));
        changed |= setState(shinyOnlyLabel, shinyOnlyValue, I18n.t("qm_entry_shiny_only"), shinyOn ? "ON" : "OFF", shinyOn, I18n.format("qm_shinies_state", shinyOn ? "On" : "Off"));
        changed |= setState(autoTransferLabel, autoTransferValue, I18n.t("qm_entry_transfer"), transferOn ? "ON" : "OFF", transferOn, I18n.format("qm_transfer_state", transferOn ? "On" : "Off"));
        updateHudOptions();
        boolean spoofing=Control.desiredEnabled(),compact=Control.quickMenuIconsOnly();
        for(int i=0;i<rowIcons.size();i++){
            int bit=visibilityBits.get(i);
            boolean blocked=requiresSpoofing(bit)&&!spoofing;
            View row=rows.get(i);
            float alpha=blocked?.45f:1f;
            if(row.getAlpha()!=alpha)row.setAlpha(alpha);
            MenuIcon icon=rowIcons.get(i);
            if(icon.disabled!=blocked){icon.disabled=blocked;icon.invalidate();}
            int labelColor=blocked?QM_MUTED:QM_INK;
            if(rowLabels.get(i).getCurrentTextColor()!=labelColor)rowLabels.get(i).setTextColor(labelColor);
            if(bit==AUTO_THROW_BIT)icon.setOff(!Control.autoThrow());
            else if(bit==MAP_TAP_BIT){icon.setMode(Control.mapTapMode());icon.setOff(Control.mapTapMode()==0);}
            else if(bit==SHINY_ONLY_BIT)icon.setOff(!SmartCatchSettings.shinyOnly());
            else if(bit==AUTO_TRANSFER_BIT)icon.setOff(!Control.autoTransferEnabled());
            else if(bit==HUD_STATS_BIT)icon.setOff(!listener.isHudStatsEnabled());
            if(compact){
                String description=bit==MAP_TAP_BIT?"Map tap, "+MAP_TAP_LABELS[Control.mapTapMode()]
                    :bit==AUTO_THROW_BIT?"Auto throw, "+(Control.autoThrow()?"On":"Off")
                    :bit==SHINY_ONLY_BIT?"Autopilot shinies only, "+(SmartCatchSettings.shinyOnly()?"On":"Off")
                    :bit==AUTO_TRANSFER_BIT?"Transfer catches, "+(Control.autoTransferEnabled()?"On":"Off")
                    :bit==HUD_STATS_BIT?"HUD, "+(listener.isHudStatsEnabled()?"On":"Off")
                    :rowLabels.get(i).getText().toString();
                String spoken=blocked?description+". Turn on Location spoofing to use this.":description;
                if(!spoken.contentEquals(row.getContentDescription()))row.setContentDescription(spoken);
            }
        }
        if(changed && isShowing())card.post(this::position);
    }

    private void updateHudOptions() {
        if (allOverlaysSwitch != null) {
            boolean checked = !listener.areOverlaysHidden();
            if (allOverlaysSwitch.isChecked() != checked) allOverlaysSwitch.setChecked(checked);
        }
        int mask = Control.hudStatsVisibleMask();
        for (int i = 0; i < hudStatSwitches.size(); i++) {
            boolean checked = (mask & (1 << i)) != 0;
            if (hudStatSwitches.get(i).isChecked() != checked) hudStatSwitches.get(i).setChecked(checked);
        }
    }

    /** Places saved entries under their fixed category and keeps the saved order within each category. */
    private boolean arrange() {
        int[] order=Control.quickMenuOrder();
        if(java.util.Arrays.equals(order,appliedOrder)&&expandedCategory==appliedExpandedCategory)return false;
        appliedOrder=order;
        appliedExpandedCategory=expandedCategory;
        List<List<Integer>> grouped=QuickMenuCategories.grouped(order,CUSTOMIZABLE.length);
        for(int i=0;i<categoryItems.size();i++){
            categoryItems.get(i).clear();
            categoryItems.get(i).addAll(grouped.get(i));
        }
        card.removeAllViews();
        card.addView(header);
        for(int category=0;category<QuickMenuCategories.COUNT;category++){
            card.addView(categoryHeaders.get(category));
            if(category==expandedCategory){
                for(int id:categoryItems.get(category)){
                    card.addView(rows.get(id));
                    if(id==HUD_ENTRY_ID&&rows.get(id).getVisibility()==View.VISIBLE){
                        updateHudExpander();
                        card.addView(hudOptionsToggle);
                        if(hudOptionsExpanded)card.addView(hudOptionsPanel);
                    }
                }
            }
        }
        refreshCategoryHeaders();
        return true;
    }

    private void refreshCategoryHeaders() {
        for(int category=0;category<categoryHeaders.size();category++){
            int visible=0;
            for(int id:categoryItems.get(category))if(rows.get(id).getVisibility()!=View.GONE)visible++;
            LinearLayout header=categoryHeaders.get(category);
            header.setVisibility(visible==0?View.GONE:View.VISIBLE);
            categoryCounts.get(category).setText(String.valueOf(visible));
            boolean expanded=category==expandedCategory;
            categoryArrows.get(category).setText(expanded?"⌃":"⌄");
            header.setContentDescription(I18n.t(QuickMenuCategories.labelKey(category))+", "+visible+" entries, "
                +(expanded?"expanded":"collapsed"));
            header.setBackground(SettingsUi.ripple(SettingsUi.rounded(activity,
                expanded?QM_ACCENT_SOFT:android.graphics.Color.TRANSPARENT,10)));
            categoryLabels.get(category).setTextColor(expanded?QM_ACCENT:QM_MUTED);
            categoryCounts.get(category).setTextColor(expanded?QM_ACCENT:QM_MUTED);
            categoryCounts.get(category).setBackground(SettingsUi.rounded(activity,
                expanded?QM_ACCENT_SOFT:QM_SURFACE,8));
            categoryArrows.get(category).setTextColor(expanded?QM_ACCENT:QM_MUTED);
            MenuIcon icon=categoryIcons.get(category);
            icon.disabled=!expanded;icon.accent=expanded;icon.invalidate();
            categoryIconTiles.get(category).setBackground(SettingsUi.rounded(activity,
                expanded?QM_ACCENT_SOFT:QM_RAISED,8));
        }
    }

    private void refreshHudOptionsVisibility() {
        if (hudOptionsToggle == null) return;
        boolean visible = !Control.quickMenuIconsOnly() && rows.get(HUD_ENTRY_ID).getVisibility() == View.VISIBLE;
        if (hudOptionsToggle.getParent() != null) hudOptionsToggle.setVisibility(visible ? View.VISIBLE : View.GONE);
        if (hudOptionsPanel.getParent() != null) {
            hudOptionsPanel.setVisibility(visible && hudOptionsExpanded ? View.VISIBLE : View.GONE);
        }
    }

    private void updateVisibility() {
        if(arrange()&&isShowing())card.post(this::position);
        int hidden=Control.quickMenuHidden();
        if(hidden!=appliedHidden){
            appliedHidden=hidden;
            for(int i=0;i<rows.size();i++)rows.get(i).setVisibility((hidden&visibilityBits.get(i))==0?View.VISIBLE:View.GONE);
            refreshHudOptionsVisibility();
            refreshCategoryHeaders();
            if(isShowing())card.post(this::position);
        }
    }
    public void onRefresh() { updateIconMode(); if (isShowing()) {updateVisibility();updateWalk();updateControls();} }
    public void applyScale(float scale){
        float menuScale=scale*Control.quickMenuScalePercent()/100f;
        viewport.setPivotX(0);viewport.setPivotY(0);viewport.setScaleX(menuScale);viewport.setScaleY(menuScale);
        card.setAlpha(Control.quickMenuOpacityPercent()/100f);
        if(isShowing())card.post(this::position);
    }
    public boolean isShowing() { return popup.isShowing(); }
    public void toggle() { if (isShowing()) hide(); else show(); }
    public void hide() {
        // Cancel every pending menu callback before dismissing so no stale repost can
        // close or disturb the menu after it is reopened.
        backdropHandler.removeCallbacks(nextBackdrop);
        backdropGeneration++;
        copyingBackdrop=false;
        if(popup.isShowing())popup.dismiss();
    }
    public void show() {
        updateIconMode();
        updateVisibility();
        updateWalk();
        updateControls();
        viewport.scrollTo(0,0);
        position();
        if(!popup.isShowing())popup.show();
        position();
        configureWindow(popup.getWindow());
        backdropGeneration++;
        backdropHandler.removeCallbacks(nextBackdrop);
        backdropHandler.post(nextBackdrop);
    }
    private void updateIconMode() {
        boolean compact=Control.quickMenuIconsOnly();
        int mode=compact?1:0;
        int limit=Control.quickMenuRows();
        if(appliedIconMode==mode&&appliedRowLimit==limit)return;
        appliedIconMode=mode;
        appliedRowLimit=limit;
        int width=dp(compact?ICON_CARD_WIDTH:CARD_WIDTH);
        ViewGroup.LayoutParams params=viewport.getLayoutParams();
        if(params.width!=width){params.width=width;viewport.setLayoutParams(params);}
        for(int i=0;i<rows.size();i++){
            LinearLayout row=(LinearLayout)rows.get(i); boolean speed=i==1;
            row.setOrientation(compact&&speed?LinearLayout.VERTICAL:LinearLayout.HORIZONTAL);
            row.setGravity(compact?Gravity.CENTER:Gravity.CENTER_VERTICAL);
            row.setMinimumWidth(dp(compact?ICON_CARD_WIDTH:0));
            row.setMinimumHeight(dp(limit>Control.QUICK_MENU_DEFAULT_ROWS?48:56));
            row.setPadding(compact?0:dp(12),dp(4),compact?0:dp(14),dp(4));
            View icon=rowIcons.get(i);ViewGroup.LayoutParams ip=icon.getLayoutParams();ip.width=ip.height=dp(compact?24:20);icon.setLayoutParams(ip);
            for(int child=1;child<((ViewGroup)row).getChildCount();child++){
                boolean keepSpeed=compact&&speed&&child==2;
                ((ViewGroup)row).getChildAt(child).setVisibility(compact&&!keepSpeed?View.GONE:View.VISIBLE);
            }
            if(speed&&((ViewGroup)row).getChildCount()>2){TextView speedLabel=(TextView)((ViewGroup)row).getChildAt(2);speedLabel.setTextSize(compact?9:12);speedLabel.setIncludeFontPadding(false);speedLabel.setGravity(Gravity.CENTER);}
            row.setContentDescription(compact?rowLabels.get(i).getText():null);
            row.setClickable(true);row.setFocusable(true);
        }
        refreshHudOptionsVisibility();
        if(isShowing())card.post(this::position);
    }
    private void position() {
        android.graphics.Rect safe=UiViewport.bounds(parent);
        if(safe.width()<=0||safe.height()<=0)return;
        int margin=dp(8);safe.inset(Math.min(margin,safe.width()/4),Math.min(margin,safe.height()/4));
        float scale=Math.max(.01f,viewport.getScaleX());
        int[] anchorPos=new int[2],parentPos=new int[2];anchor.getLocationOnScreen(anchorPos);parent.getLocationOnScreen(parentPos);
        int ax=anchorPos[0]-parentPos[0],ay=anchorPos[1]-parentPos[1];
        android.graphics.Rect anchorRect=new android.graphics.Rect(ax,ay,ax+OverlayDrag.visualWidth(anchor),ay+OverlayDrag.visualHeight(anchor));
        int gap=dp(8),desiredWidth=dp(Control.quickMenuIconsOnly()?ICON_CARD_WIDTH:CARD_WIDTH);
        // Measure the enabled shortcuts in their saved order. Wrapped labels can take
        // more than one line, so a fixed pixel cap cannot reliably fit the requested rows.
        measureCard(desiredWidth);
        int desiredHeight=fullRowHeight(card.getMeasuredHeight());
        android.graphics.Rect[] spaces={
            new android.graphics.Rect(safe.left,Math.min(safe.bottom,anchorRect.bottom+gap),safe.right,safe.bottom),
            new android.graphics.Rect(safe.left,safe.top,safe.right,Math.max(safe.top,anchorRect.top-gap)),
            new android.graphics.Rect(Math.min(safe.right,anchorRect.right+gap),safe.top,safe.right,safe.bottom),
            new android.graphics.Rect(safe.left,safe.top,Math.max(safe.left,anchorRect.left-gap),safe.bottom)
        };
        int chosen=-1;long bestArea=-1;
        for(int i=0;i<spaces.length;i++){
            android.graphics.Rect space=spaces[i];int availW=Math.max(0,space.width()),availH=Math.max(0,space.height());long area=(long)availW*availH;
            if(availW>=Math.round(desiredWidth*scale)&&availH>=Math.round(desiredHeight*scale)){chosen=i;break;}
            if(availW>=Math.round(dp(ICON_CARD_WIDTH)*scale)&&availH>=Math.round(dp(120)*scale)&&area>bestArea){chosen=i;bestArea=area;}
        }
        if(chosen<0)for(int i=0;i<spaces.length;i++){long area=(long)Math.max(0,spaces[i].width())*Math.max(0,spaces[i].height());if(area>bestArea){chosen=i;bestArea=area;}}
        if(chosen<0)return;
        android.graphics.Rect space=spaces[chosen];
        int width=Math.max(1,Math.min(desiredWidth,UiViewportPolicy.menuExtent(desiredWidth,space.width(),scale)));
        if(width!=desiredWidth)measureCard(width);
        int wantedHeight=card.getMeasuredHeight();
        int maxHeight=UiViewportPolicy.menuExtent(wantedHeight,space.height(),scale);
        int height=fullRowHeight(maxHeight);
        if(chosen==0||chosen==1){
            int expandedMax=UiViewportPolicy.menuExtent(wantedHeight,safe.height(),scale);
            int expandedHeight=fullRowHeight(expandedMax);
            // When the launcher takes just enough space to hide another whole row,
            // use the full safe height and let the open menu cover the launcher.
            if(expandedHeight-height>=dp(48)){
                space=new android.graphics.Rect(space.left,safe.top,space.right,safe.bottom);
                height=expandedHeight;
            }
        }
        int viewportHeight=height;
        ViewGroup.LayoutParams vlp=viewport.getLayoutParams();
        if(vlp.width!=width||vlp.height!=viewportHeight){vlp.width=width;vlp.height=viewportHeight;viewport.setLayoutParams(vlp);}
        int cardWidth=Math.round(width*scale),cardHeight=Math.round(height*scale);float centerX=(anchorRect.left+anchorRect.right)/2f,centerY=(anchorRect.top+anchorRect.bottom)/2f;
        float rawX,rawY;
        if(chosen==0){rawX=centerX-cardWidth/2f;rawY=space.top;}
        else if(chosen==1){rawX=centerX-cardWidth/2f;rawY=space.bottom-cardHeight;}
        else if(chosen==2){rawX=space.left;rawY=centerY-cardHeight/2f;}
        else {rawX=space.right-cardWidth;rawY=centerY-cardHeight/2f;}
        int x=Math.round(Math.max(space.left,Math.min(Math.max(space.left,space.right-cardWidth),rawX)));
        int y=Math.round(Math.max(space.top,Math.min(Math.max(space.top,space.bottom-cardHeight),rawY)));
        Window w=popup.getWindow();
        int screenX=parentPos[0]+x,screenY=parentPos[1]+y;
        if(w!=null&&(screenX!=shownX||screenY!=shownY||cardWidth!=shownWidth||cardHeight!=shownHeight)){
            w.setLayout(cardWidth,cardHeight);android.view.WindowManager.LayoutParams a=w.getAttributes();
            a.gravity=Gravity.TOP|Gravity.LEFT;a.x=screenX;a.y=screenY;w.setAttributes(a);
        }
        shownX=screenX;shownY=screenY;shownWidth=cardWidth;shownHeight=cardHeight;
    }
    private void measureCard(int width){
        card.measure(View.MeasureSpec.makeMeasureSpec(width,View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(0,View.MeasureSpec.UNSPECIFIED));
    }
    private int fullRowHeight(int maxHeight){
        int used=card.getPaddingTop(),visible=0,total=0;
        int divider=card.getDividerDrawable()==null?0:Math.max(0,card.getDividerDrawable().getIntrinsicHeight());
        for(int i=0;i<card.getChildCount();i++){
            View row=card.getChildAt(i);
            if(row.getVisibility()==View.GONE)continue;
            total++;
            if(visible==appliedRowLimit)break;
            int next=used+row.getMeasuredHeight()+(visible>0?divider:0);
            if(next>maxHeight)break;
            used=next;visible++;
        }
        // End at the last complete row. Bottom padding would reveal the divider
        // belonging to the next row through the scroll viewport.
        return visible>0?Math.max(1,Math.min(maxHeight,used+(visible==total?card.getPaddingBottom():0))):maxHeight;
    }
    public void destroy() {
        hide();
        parent.removeOnLayoutChangeListener(parentLayoutListener);
    }

    /** Applies left-to-right or right-to-left direction for the active locale. */
    private void applyLayoutDirection() {
        boolean rtl = I18n.isRtl(I18n.activeTag());
        int dir = rtl ? View.LAYOUT_DIRECTION_RTL : View.LAYOUT_DIRECTION_LTR;
        int textDir = rtl ? View.TEXT_DIRECTION_RTL : View.TEXT_DIRECTION_LTR;
        root.setLayoutDirection(dir); root.setTextDirection(textDir);
        card.setLayoutDirection(dir); card.setTextDirection(textDir);
    }

    private android.graphics.drawable.Drawable qmHairline() {
        android.graphics.drawable.GradientDrawable d = new android.graphics.drawable.GradientDrawable();
        d.setColor(QM_BORDER);
        d.setSize(1, Math.max(1, dp(1)));
        return d;
    }

    public void applyTheme() {
        applyLayoutDirection();
        Window window=popup.getWindow();
        if(window!=null)window.setBackgroundDrawable(SettingsUi.rounded(activity,android.graphics.Color.TRANSPARENT,Theme.RADIUS_CARD));
        tint.setBackground(SettingsUi.rounded(activity,QM_SURFACE,Theme.RADIUS_CARD));
        backdrop.setVisibility(View.GONE);
        root.setForeground(SettingsUi.shape(activity,android.graphics.Color.TRANSPARENT,Theme.RADIUS_CARD,QM_BORDER));
        configureWindow(window);
        card.setDividerDrawable(qmHairline());
        header.setBackground(SettingsUi.shape(activity, QM_SURFACE, 12, QM_BORDER));
        headerMark.setTextColor(QM_ACCENT_INK);
        headerMark.setBackground(SettingsUi.rounded(activity, QM_ACCENT_FILL, 9));
        headerTitle.setTextColor(QM_INK);
        headerCaption.setTextColor(QM_ACCENT);
        headerClose.setTextColor(QM_MUTED);
        headerClose.setBackground(SettingsUi.pressable(activity));
        for (int i = 0; i < rowLabels.size(); i++) {
            rowLabels.get(i).setTextColor(rowEnabled.get(i) ? QM_INK : QM_MUTED);
            rowLabels.get(i).setTypeface(Theme.medium());
            rowIcons.get(i).invalidate();
            iconTiles.get(i).setBackground(SettingsUi.rounded(activity,
                rowEnabled.get(i) ? QM_ACCENT_SOFT : QM_RAISED, 9));
            if (rows.get(i).isClickable()) {
                rows.get(i).setBackground(SettingsUi.ripple(SettingsUi.rounded(activity, android.graphics.Color.TRANSPARENT, 8)));
            }
        }
        refreshCategoryHeaders();
        for (TextView label : hudOptionLabels) label.setTextColor(hudOptionHeadings.contains(label)
            ? QM_ACCENT : QM_INK);
        if (hudOptionsToggle != null) {
            hudOptionsToggle.setBackground(SettingsUi.ripple(SettingsUi.rounded(activity, QM_RAISED, 10)));
        }
        updateHudExpander();
        hudOptionsPanel.setBackground(SettingsUi.shape(activity, QM_RAISED, 10, QM_BORDER));
        applyScale(Control.uiScalePercent()/100f);
        updateHudOptions();
        for (TextView value : new TextView[]{hudStatsValue, autoThrowValue, mapTapValue, shinyOnlyValue, autoTransferValue}) {
            if (value != null) value.setTag(null);
        }
        styleWalkBadge();
        updateControls();
        if(isShowing()){
            backdropHandler.removeCallbacks(nextBackdrop);
            backdropHandler.post(nextBackdrop);
        }
    }

    private void configureWindow(Window window){
        if(window==null)return;
        // Non-modal outside touches go to the underlying game and overlays; no watch-outside
        // flag and no outside-touch dismissal.
        window.addFlags(android.view.WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL);
        window.clearFlags(android.view.WindowManager.LayoutParams.FLAG_DIM_BEHIND
            | android.view.WindowManager.LayoutParams.FLAG_WATCH_OUTSIDE_TOUCH);
        window.setClipToOutline(true);
        Theme.configureAcrylicWindow(window,activity);
        if(Build.VERSION.SDK_INT>=31)window.setBackgroundBlurRadius(0);
    }

    private SurfaceView gameSurface(View view){
        if(view instanceof SurfaceView&&view.isShown()&&view.getWidth()>0&&view.getHeight()>0)return (SurfaceView)view;
        if(view instanceof ViewGroup){
            ViewGroup group=(ViewGroup)view;
            for(int i=0;i<group.getChildCount();i++){
                SurfaceView found=gameSurface(group.getChildAt(i));
                if(found!=null)return found;
            }
        }
        return null;
    }

    private void captureBackdrop(){
        if(!popup.isShowing()||backdrop.getVisibility()!=View.VISIBLE||copyingBackdrop)return;
        final int generation=backdropGeneration;
        SurfaceView surface=gameSurface(parent);
        if(surface==null||shownWidth<1||shownHeight<1){
            backdropHandler.postDelayed(nextBackdrop,500);
            return;
        }
        int[] origin=new int[2];surface.getLocationOnScreen(origin);
        Rect area=new Rect(shownX-origin[0],shownY-origin[1],shownX-origin[0]+shownWidth,shownY-origin[1]+shownHeight);
        if(!area.intersect(0,0,surface.getWidth(),surface.getHeight())){
            backdropHandler.postDelayed(nextBackdrop,500);
            return;
        }
        Bitmap frame=Bitmap.createBitmap(Math.max(1,shownWidth/4),Math.max(1,shownHeight/4),Bitmap.Config.ARGB_8888);
        copyingBackdrop=true;
        try{
            PixelCopy.request(surface,area,frame,result->{
                copyingBackdrop=false;
                if(generation!=backdropGeneration){frame.recycle();return;}
                if(result==PixelCopy.SUCCESS&&popup.isShowing()&&backdrop.getVisibility()==View.VISIBLE)backdrop.setImageBitmap(frame);
                else frame.recycle();
                if(popup.isShowing())backdropHandler.postDelayed(nextBackdrop,250);
            },backdropHandler);
        }catch(RuntimeException unavailable){
            copyingBackdrop=false;frame.recycle();
            if(generation==backdropGeneration&&popup.isShowing())backdropHandler.postDelayed(nextBackdrop,1000);
        }
    }

    private int dp(float x) { return Math.round(x * activity.getResources().getDisplayMetrics().density); }
}
