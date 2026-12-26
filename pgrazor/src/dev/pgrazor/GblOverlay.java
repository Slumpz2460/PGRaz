package dev.pgrazor;

import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffColorFilter;
import android.graphics.Rect;
import android.graphics.RectF;
import android.os.Build;
import android.text.TextPaint;
import android.text.TextUtils;
import android.util.DisplayMetrics;
import android.util.LruCache;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowMetrics;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Compact floating GBL control box: session wins/losses plus live toggles for auto-battle,
 * shield policy, tanking, pause/resume, matchup card and hide. The hide button and the
 * Automation -> GBL settings switch share the same persisted preference through
 * {@link GblActionBridge}.
 *
 * <p>The header toggle collapses the box to a tight W/L chip (tap the chip to expand back).
 * While expanded and the matchup card is enabled, a small translucent PokeBattle-style card
 * shows the live active/opponent species, types, HP and move bars from the read-only native
 * telemetry. All lookups are offline (bundled assets); the card never changes combat,
 * shield or AutoWin decisions. The view sits inside the game's own window, has wrap-content
 * bounds and its card is not clickable, so touches outside the controls reach the battle.
 *
 * <p>No-bleed layout: the root clamps its measured width/height to the usable window
 * (system bars, cutouts and IME insets removed, minus safe outer margins), every wrapper and
 * row clips its children, all text is single-line and ellipsized, numbers use tabular
 * figures, and secondary telemetry (league summary, tanking, matchup card) sits behind the
 * compact details toggle next to the score. Labels use start gravity and wrap-safe weights
 * so long and RTL/non-Latin strings (Arabic, CJK, Cyrillic) cannot overlap the value pills.
 */
final class GblOverlay extends LinearLayout {
    private static final Bitmap MISSING = Bitmap.createBitmap(1, 1, Bitmap.Config.ALPHA_8);
    private static final int EXPANDED_WIDTH_DP = 196;
    private static final int COLLAPSED_MIN_WIDTH_DP = 88;
    private static final int OUTER_MARGIN_DP = 8;
    private static final int MIN_USABLE_WIDTH_DP = 120;
    private static final int VALUE_MAX_WIDTH_DP = 76;

    /** HoloPokemonType 1..18 (explicit enum/index mapping) with type colors and icon assets. */
    private enum PogoType {
        UNKNOWN(0, "unknown", 0xff5A6570),
        NORMAL(1, "normal", 0xffA8A878),
        FIGHTING(2, "fighting", 0xffC03028),
        FLYING(3, "flying", 0xffA890F0),
        POISON(4, "poison", 0xffA040A0),
        GROUND(5, "ground", 0xffE0C068),
        ROCK(6, "rock", 0xffB8A038),
        BUG(7, "bug", 0xffA8B820),
        GHOST(8, "ghost", 0xff705898),
        STEEL(9, "steel", 0xffB8B8D0),
        FIRE(10, "fire", 0xffF08030),
        WATER(11, "water", 0xff6890F0),
        GRASS(12, "grass", 0xff78C850),
        ELECTRIC(13, "electric", 0xffF8D030),
        PSYCHIC(14, "psychic", 0xffF85888),
        ICE(15, "ice", 0xff98D8D8),
        DRAGON(16, "dragon", 0xff7038F8),
        DARK(17, "dark", 0xff705848),
        FAIRY(18, "fairy", 0xffEE99AC);

        final int id;
        final String key;
        final int color;
        final ColorFilter filter;

        PogoType(int id, String key, int color) {
            this.id = id;
            this.key = key;
            this.color = color;
            this.filter = new PorterDuffColorFilter(color, PorterDuff.Mode.SRC_IN);
        }

        static PogoType of(int id) {
            for (PogoType t : values()) if (t.id == id) return t;
            return UNKNOWN;
        }

        boolean known() { return id >= 1 && id <= 18; }

        String badgeAsset() { return known() ? "type-" + id + ".png" : ""; }
    }

    private final Activity activity;
    private final LinearLayout header, scoreRow, bodyContainer;
    private final TextView title, detailsToggle, collapseToggle, close, score, leagues, collapsedChip;
    private final TextView autoValue, shieldValue, tankValue, pauseValue, matchupValue;
    private final LinearLayout autoRow, shieldRow, tankRow, pauseRow, matchupRow;
    private final List<TextView> bodyLabels = new ArrayList<>();
    private final MatchupCardView matchupCard;
    private final LruCache<String, Bitmap> iconCache = new LruCache<String, Bitmap>(2 * 1024 * 1024) {
        @Override protected int sizeOf(String key, Bitmap value) {
            return value == MISSING ? 1 : value.getAllocationByteCount();
        }
    };
    private boolean collapsed;
    private boolean detailsExpanded;
    private boolean battleWasActive;
    private boolean manualExpandThisBattle;
    private long lastMatchupPollMs;
    // Modular container binding: the expanded card and compact chip reuse the root, and a
    // later layout change only needs to supply a different host/layout params via bindHost.
    private ViewGroup hostLayer;
    private int hostLeftMargin;
    private int hostTopMargin;

    GblOverlay(Activity activity) {
        super(activity);
        this.activity = activity;
        setOrientation(VERTICAL);
        setElevation(SettingsUi.dp(activity, 8));
        setClipChildren(true);
        setClipToPadding(true);
        collapsed = GblActionBridge.overlayCollapsed();
        detailsExpanded = false;

        header = new LinearLayout(activity);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setClipChildren(true);
        header.setClipToPadding(true);
        title = SettingsUi.text(activity, "GBL W/L", (int) Theme.TYPE_MICRO, Theme.accent());
        title.setTypeface(Theme.medium());
        title.setLetterSpacing(0.04f);
        title.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
        singleLine(title);
        header.addView(title, new LayoutParams(0, -2, 1f));
        collapseToggle = SettingsUi.text(activity, "-", (int) Theme.TYPE_SECTION, Theme.muted());
        collapseToggle.setGravity(Gravity.CENTER);
        collapseToggle.setSingleLine(true);
        collapseToggle.setContentDescription("Collapse GBL overlay");
        collapseToggle.setBackground(SettingsUi.pressable(activity));
        collapseToggle.setClickable(true);
        collapseToggle.setFocusable(true);
        collapseToggle.setOnClickListener(v -> setCollapsedState(!collapsed, true));
        header.addView(collapseToggle, new LayoutParams(SettingsUi.dp(activity, 26), SettingsUi.dp(activity, 28)));
        close = SettingsUi.text(activity, "×", (int) Theme.TYPE_SECTION, Theme.muted());
        close.setGravity(Gravity.CENTER);
        close.setSingleLine(true);
        close.setContentDescription("Hide GBL overlay");
        close.setBackground(SettingsUi.pressable(activity));
        close.setClickable(true);
        close.setFocusable(true);
        close.setOnClickListener(v -> {
            GblActionBridge.setOverlayEnabled(false);
            setVisibility(View.GONE);
        });
        header.addView(close, new LayoutParams(SettingsUi.dp(activity, 28), SettingsUi.dp(activity, 28)));
        addView(header, new LayoutParams(-1, -2));

        bodyContainer = new LinearLayout(activity);
        bodyContainer.setOrientation(VERTICAL);
        bodyContainer.setClipChildren(true);
        bodyContainer.setClipToPadding(true);

        scoreRow = new LinearLayout(activity);
        scoreRow.setGravity(Gravity.CENTER_VERTICAL);
        scoreRow.setClipChildren(true);
        scoreRow.setClipToPadding(true);
        score = SettingsUi.text(activity, "W 0  ·  L 0", (int) Theme.TYPE_BODY, Theme.ink());
        score.setTypeface(Theme.mono());
        score.setLetterSpacing(0f);
        score.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
        singleLine(score);
        tabular(score);
        scoreRow.addView(score, new LayoutParams(0, -2, 1f));
        detailsToggle = SettingsUi.text(activity, "⋯", (int) Theme.TYPE_META, Theme.muted());
        detailsToggle.setGravity(Gravity.CENTER);
        detailsToggle.setSingleLine(true);
        detailsToggle.setContentDescription("Show GBL details");
        detailsToggle.setBackground(SettingsUi.pressable(activity));
        detailsToggle.setClickable(true);
        detailsToggle.setFocusable(true);
        detailsToggle.setOnClickListener(v -> setDetailsExpanded(!detailsExpanded));
        scoreRow.addView(detailsToggle, new LayoutParams(SettingsUi.dp(activity, 26), SettingsUi.dp(activity, 26)));
        bodyContainer.addView(scoreRow, new LayoutParams(-1, -2));

        leagues = SettingsUi.text(activity, "", (int) Theme.TYPE_MICRO, Theme.muted());
        leagues.setGravity(Gravity.START);
        singleLine(leagues);
        leagues.setPadding(0, 0, 0, SettingsUi.dp(activity, 2));
        bodyContainer.addView(leagues, new LayoutParams(-1, -2));

        autoRow = toggleRow(bodyContainer, "Auto-battle", () -> {
            GblActionBridge.setAutoBattle(!GblActionBridge.running());
            refreshState();
        });
        autoValue = (TextView) autoRow.getChildAt(1);
        shieldRow = toggleRow(bodyContainer, "Shield policy", () -> {
            GblActionBridge.setShieldPolicy(!GblActionBridge.shieldPolicy());
            refreshState();
        });
        shieldValue = (TextView) shieldRow.getChildAt(1);
        pauseRow = toggleRow(bodyContainer, "Pause", () -> {
            GblActionBridge.setPaused(!GblActionBridge.paused());
            refreshState();
        });
        pauseValue = (TextView) pauseRow.getChildAt(1);
        tankRow = toggleRow(bodyContainer, "Tanking", () -> {
            GblActionBridge.setTanking(!GblActionBridge.tanking());
            refreshState();
        });
        tankValue = (TextView) tankRow.getChildAt(1);
        matchupRow = toggleRow(bodyContainer, "Matchup card", () -> {
            GblActionBridge.setMatchupCardEnabled(!GblActionBridge.matchupCardEnabled());
            refreshState();
        });
        matchupValue = (TextView) matchupRow.getChildAt(1);

        matchupCard = new MatchupCardView(activity);
        matchupCard.setVisibility(View.GONE);
        bodyContainer.addView(matchupCard, new LayoutParams(-1, SettingsUi.dp(activity, 92)));
        addView(bodyContainer, new LayoutParams(-1, -2));

        collapsedChip = SettingsUi.text(activity, "W 0  ·  L 0", (int) Theme.TYPE_MICRO, Theme.ink());
        collapsedChip.setTypeface(Theme.mono());
        collapsedChip.setGravity(Gravity.CENTER);
        singleLine(collapsedChip);
        tabular(collapsedChip);
        collapsedChip.setContentDescription("Expand GBL overlay");
        collapsedChip.setClickable(true);
        collapsedChip.setFocusable(true);
        collapsedChip.setPadding(SettingsUi.dp(activity, 8), SettingsUi.dp(activity, 3),
            SettingsUi.dp(activity, 8), SettingsUi.dp(activity, 3));
        collapsedChip.setOnClickListener(v -> setCollapsedState(false, true));
        collapsedChip.setVisibility(View.GONE);
        addView(collapsedChip, new LayoutParams(-2, -2));

        applyCollapsedState();
        applyDetailsState();
    }

    private static void singleLine(TextView view) {
        if (view == null) return;
        view.setSingleLine(true);
        view.setMaxLines(1);
        view.setEllipsize(TextUtils.TruncateAt.END);
        view.setHorizontallyScrolling(false);
    }

    private static void tabular(TextView view) {
        if (view == null) return;
        if (Build.VERSION.SDK_INT >= 21) view.setFontFeatureSettings("tnum");
    }

    private LinearLayout toggleRow(LinearLayout parent, String label, Runnable action) {
        LinearLayout row = new LinearLayout(activity);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setClipChildren(true);
        row.setClipToPadding(true);
        row.setMinimumHeight(SettingsUi.dp(activity, 30));
        int padH = SettingsUi.dp(activity, 6);
        row.setPadding(padH, SettingsUi.dp(activity, 2), padH, SettingsUi.dp(activity, 2));
        TextView name = SettingsUi.text(activity, label, (int) Theme.TYPE_META, Theme.ink());
        name.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
        name.setTextAlignment(View.TEXT_ALIGNMENT_VIEW_START);
        singleLine(name);
        bodyLabels.add(name);
        row.addView(name, new LayoutParams(0, -2, 1f));
        TextView value = SettingsUi.text(activity, "OFF", (int) Theme.TYPE_MICRO, Theme.muted());
        value.setTypeface(Theme.medium());
        value.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        value.setTextAlignment(View.TEXT_ALIGNMENT_VIEW_END);
        singleLine(value);
        tabular(value);
        value.setMaxWidth(SettingsUi.dp(activity, VALUE_MAX_WIDTH_DP));
        value.setPadding(SettingsUi.dp(activity, 5), SettingsUi.dp(activity, 2),
            SettingsUi.dp(activity, 5), SettingsUi.dp(activity, 2));
        row.addView(value, new LayoutParams(-2, -2));
        row.setBackground(SettingsUi.ripple(SettingsUi.rounded(activity, Theme.raised(), 8)));
        row.setClickable(true);
        row.setFocusable(true);
        row.setOnClickListener(v -> action.run());
        parent.addView(row, new LayoutParams(-1, -2));
        return row;
    }

    private void setCollapsedState(boolean want, boolean manual) {
        if (manual) {
            GblActionBridge.setOverlayCollapsed(want);
            if (!want && battleWasActive) manualExpandThisBattle = true;
            if (want) manualExpandThisBattle = false;
        }
        collapsed = want;
        lastMatchupPollMs = 0;
        applyCollapsedState();
        applyDetailsState();
    }

    private void setDetailsExpanded(boolean want) {
        detailsExpanded = want;
        lastMatchupPollMs = 0;
        applyDetailsState();
        refreshState();
    }

    /** Shows or hides the secondary telemetry group behind the compact details toggle. */
    private void applyDetailsState() {
        boolean showDetails = !collapsed && detailsExpanded;
        int detailsVisibility = showDetails ? View.VISIBLE : View.GONE;
        if (leagues.getVisibility() != detailsVisibility) leagues.setVisibility(detailsVisibility);
        if (tankRow.getVisibility() != detailsVisibility) tankRow.setVisibility(detailsVisibility);
        if (matchupRow.getVisibility() != detailsVisibility) matchupRow.setVisibility(detailsVisibility);
        if (!showDetails && matchupCard.getVisibility() != View.GONE) matchupCard.setVisibility(View.GONE);
        detailsToggle.setText(detailsExpanded ? "▾" : "⋯");
        detailsToggle.setContentDescription(detailsExpanded ? "Hide GBL details" : "Show GBL details");
    }

    /** Applies the collapsed/expanded layout, tight root width and themed chrome. */
    /**
     * Binds the overlay to its host container with modular margins/layout params. A later
     * layout redesign can re-host the same view without touching combat/state hooks.
     */
    void bindHost(ViewGroup host, FrameLayout.LayoutParams initial, int leftMarginPx, int topMarginPx) {
        hostLayer = host;
        hostLeftMargin = Math.max(0, leftMarginPx);
        hostTopMargin = Math.max(0, topMarginPx);
        if (initial != null && getLayoutParams() != initial) setLayoutParams(initial);
    }

    private FrameLayout.LayoutParams hostLayoutParams() {
        ViewGroup.LayoutParams current = getLayoutParams();
        FrameLayout.LayoutParams lp;
        if (current instanceof FrameLayout.LayoutParams) {
            lp = (FrameLayout.LayoutParams) current;
        } else {
            lp = new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.LEFT);
            lp.leftMargin = hostLeftMargin;
            lp.topMargin = hostTopMargin;
        }
        lp.width = collapsed ? -2 : SettingsUi.dp(activity, EXPANDED_WIDTH_DP);
        lp.height = -2;
        return lp;
    }

    /** Re-attaches a detached/mis-parented overlay once; never adds duplicate children. */
    void ensureAttached() {
        if (hostLayer == null) return;
        ViewGroup parent = getParent() instanceof ViewGroup ? (ViewGroup) getParent() : null;
        if (parent == hostLayer && hostLayer.indexOfChild(this) >= 0) return;
        if (parent != null && parent != hostLayer) parent.removeView(this);
        if (hostLayer.indexOfChild(this) < 0) hostLayer.addView(this, hostLayoutParams());
    }

    private void applyCollapsedState() {
        // Decouple the expanded card (header + body) from the compact chip: collapsing hides
        // the entire expanded chrome, including the header, so no grey bar can remain under
        // the battle banner. Only the self-styled compact chip is shown.
        int expandedVisibility = collapsed ? View.GONE : View.VISIBLE;
        if (header.getVisibility() != expandedVisibility) header.setVisibility(expandedVisibility);
        if (title.getVisibility() != (collapsed ? View.GONE : View.VISIBLE))
            title.setVisibility(collapsed ? View.GONE : View.VISIBLE);
        if (bodyContainer.getVisibility() != expandedVisibility)
            bodyContainer.setVisibility(expandedVisibility);
        collapsedChip.setVisibility(collapsed ? View.VISIBLE : View.GONE);
        collapseToggle.setText(collapsed ? "v" : "-");
        collapseToggle.setContentDescription(collapsed ? "Expand GBL overlay" : "Collapse GBL overlay");
        if (hostLayer != null) {
            ensureAttached();
            int wantWidth = collapsed ? -2 : SettingsUi.dp(activity, EXPANDED_WIDTH_DP);
            ViewGroup.LayoutParams cur = getLayoutParams();
            if (!(cur instanceof FrameLayout.LayoutParams) || cur.width != wantWidth || cur.height != -2) {
                setLayoutParams(hostLayoutParams());
            }
        } else {
            ViewGroup.LayoutParams lp = getLayoutParams();
            if (lp instanceof FrameLayout.LayoutParams) {
                int wantWidth = collapsed ? -2 : SettingsUi.dp(activity, EXPANDED_WIDTH_DP);
                if (lp.width != wantWidth) {
                    lp.width = wantWidth;
                    setLayoutParams(lp);
                }
            }
        }
        applyTheme();
    }

    private void refreshState() {
        int[] winsLosses = GblActionBridge.winsLosses();
        String scoreText = String.format(Locale.US, "W %d  ·  L %d", winsLosses[0], winsLosses[1]);
        if (!scoreText.contentEquals(score.getText())) score.setText(scoreText);
        String chipText = String.format(Locale.US, "W %d · L %d", winsLosses[0], winsLosses[1]);
        if (!chipText.contentEquals(collapsedChip.getText())) collapsedChip.setText(chipText);
        // Decoupled polling: during a full-charge / charged-move window only the cached score
        // and card update; league discovery polling is paused for that combat window.
        boolean charged = GblActionBridge.chargedReady();
        if (!charged) {
            String leagueText = GblActionBridge.leagueSummary();
            String tabText = GblActionBridge.leagueTabLabel();
            if (!tabText.isEmpty()) {
                leagueText = "Tab: " + tabText + (leagueText.isEmpty() ? "" : " · " + leagueText);
            }
            if (!leagueText.contentEquals(leagues.getText())) leagues.setText(leagueText);
        }

        boolean running = GblActionBridge.running();
        boolean paused = GblActionBridge.paused();
        boolean shield = GblActionBridge.shieldPolicy();
        boolean tank = GblActionBridge.tanking();
        boolean card = GblActionBridge.matchupCardEnabled();
        setPill(autoValue, running && !paused ? "ON" : "OFF", running && !paused);
        setPill(shieldValue, shield ? "ON" : "OFF", shield);
        setPill(tankValue, tank ? "ON" : "OFF", tank);
        setPill(pauseValue, paused ? "PAUSED" : "RUNNING", paused);
        setPill(matchupValue, card ? "ON" : "OFF", card);
        title.setContentDescription("GBL overlay. Session wins " + winsLosses[0]
            + ", losses " + winsLosses[1] + ".");
        refreshMatchupCard();
    }

    private void setPill(TextView value, String text, boolean active) {
        if (!text.contentEquals(value.getText())) value.setText(text);
        value.setTextColor(active ? Theme.accent() : Theme.muted());
        value.setBackground(SettingsUi.shape(activity, active ? Theme.accentSoft() : Theme.surface(),
            8, active ? Theme.accent() : Theme.border()));
    }

    /** Shows the box only when enabled and a GBL session/battle context is active. */
    void refresh(boolean gate) {
        boolean show = gate && GblActionBridge.overlayEnabled() && GblActionBridge.running();
        int wanted = show ? View.VISIBLE : View.GONE;
        if (getVisibility() != wanted) setVisibility(wanted);
        if (!show) {
            // Session stopped/hidden: clear stale collapsed flags and restore the expanded
            // card for the next start. Clear only once per transition.
            boolean hadStale = collapsed || manualExpandThisBattle || battleWasActive;
            battleWasActive = false;
            manualExpandThisBattle = false;
            if (hadStale) {
                collapsed = false;
                applyCollapsedState();
                applyDetailsState();
                GblActionBridge.clearOverlayCollapsedState();
            }
            return;
        }
        ensureAttached();
        // Auto-collapse once when entering a live battle gate; a manual expand during the
        // same battle is never overridden until the battle ends.
        boolean battle = GblActionBridge.inBattle();
        if (battle && !battleWasActive) {
            // Clear any stale persisted flag at battle start, then auto-collapse in memory.
            GblActionBridge.clearOverlayCollapsedState();
            if (!manualExpandThisBattle && !collapsed) setCollapsedState(true, false);
        }
        if (!battle && battleWasActive) {
            // Battle ended: clear the collapsed flag and restore the expanded card.
            manualExpandThisBattle = false;
            if (collapsed) setCollapsedState(false, false);
            GblActionBridge.clearOverlayCollapsedState();
        }
        if (!battle) manualExpandThisBattle = false;
        battleWasActive = battle;
        refreshState();
    }

    private void refreshMatchupCard() {
        boolean showCard = !collapsed && detailsExpanded && GblActionBridge.matchupCardEnabled();
        if (!showCard) {
            if (matchupCard.getVisibility() != View.GONE) matchupCard.setVisibility(View.GONE);
            return;
        }
        long now = System.currentTimeMillis();
        if (now - lastMatchupPollMs < 250 && matchupCard.hasData()) {
            if (matchupCard.getVisibility() != View.VISIBLE) matchupCard.setVisibility(View.VISIBLE);
            return;
        }
        lastMatchupPollMs = now;
        boolean shown = matchupCard.update(GblActionBridge.cachedMatchupJson());
        matchupCard.setVisibility(shown ? View.VISIBLE : View.GONE);
    }

    Bitmap icon(String name) {
        if (name == null || name.isEmpty() || activity == null) return null;
        String path = "pgrazor/map-icons/" + name;
        Bitmap cached = iconCache.get(path);
        if (cached != null) return cached == MISSING ? null : cached;
        Bitmap bitmap = null;
        try (InputStream in = PgAssets.open(activity, path)) {
            BitmapFactory.Options opts = new BitmapFactory.Options();
            opts.inScaled = false;
            opts.inPreferredConfig = Bitmap.Config.ARGB_8888;
            bitmap = BitmapFactory.decodeStream(in, null, opts);
        } catch (Throwable ignored) {
            bitmap = null;
        }
        iconCache.put(path, bitmap != null ? bitmap : MISSING);
        return bitmap;
    }

    void applyTheme() {
        // Collapsed: no root card background/padding at all; only the compact chip draws chrome,
        // so no leftover grey bar can remain under the battle banner.
        if (collapsed) {
            setBackground(null);
            setPadding(0, 0, 0, 0);
        } else {
            setBackground(SettingsUi.shape(activity, Theme.surface(), 12, Theme.border()));
            int padH = SettingsUi.dp(activity, 7);
            int padTop = SettingsUi.dp(activity, 5);
            int padBottom = SettingsUi.dp(activity, 6);
            // Expanded HUD: reserve the top-left corner used by the floating R launcher so the
            // badge never covers "GBL W/L", win/loss counts, "-" or the close button.
            int badgeClear = SettingsUi.dp(activity, 46);
            setPadding(padH + badgeClear, padTop + badgeClear, padH, padBottom);
        }
        title.setTextColor(Theme.accent());
        close.setTextColor(Theme.muted());
        close.setBackground(SettingsUi.pressable(activity));
        collapseToggle.setTextColor(collapsed ? Theme.accent() : Theme.muted());
        collapseToggle.setBackground(SettingsUi.pressable(activity));
        detailsToggle.setTextColor(detailsExpanded ? Theme.accent() : Theme.muted());
        detailsToggle.setBackground(SettingsUi.pressable(activity));
        score.setTextColor(Theme.ink());
        leagues.setTextColor(Theme.muted());
        collapsedChip.setTextColor(Theme.ink());
        collapsedChip.setBackground(SettingsUi.ripple(
            SettingsUi.shape(activity, Theme.accentSoft(), 8, Theme.accent())));
        for (TextView label : bodyLabels) label.setTextColor(Theme.ink());
        for (LinearLayout row : new LinearLayout[]{autoRow, shieldRow, tankRow, pauseRow, matchupRow}) {
            row.setBackground(SettingsUi.ripple(SettingsUi.rounded(activity, Theme.raised(), 8)));
        }
        matchupCard.invalidate();
        refreshState();
    }

    /**
     * Usable window extent in pixels: display bounds minus system bars, cutouts and IME,
     * further bounded by the parent's safe viewport when it is already laid out.
     */
    private int[] usableExtent() {
        DisplayMetrics dm = getResources().getDisplayMetrics();
        int width = dm.widthPixels;
        int height = dm.heightPixels;
        try {
            if (Build.VERSION.SDK_INT >= 30 && activity != null && activity.getWindowManager() != null) {
                WindowMetrics metrics = activity.getWindowManager().getCurrentWindowMetrics();
                Rect bounds = metrics.getBounds();
                android.graphics.Insets bars = metrics.getWindowInsets().getInsetsIgnoringVisibility(
                    WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                width = Math.max(1, bounds.width());
                height = Math.max(1, bounds.height());
                width = Math.max(1, width - bars.left - bars.right);
                height = Math.max(1, height - bars.top - bars.bottom);
            } else if (Build.VERSION.SDK_INT >= 23) {
                WindowInsets insets = getRootWindowInsets();
                if (insets != null) {
                    width = Math.max(1, width - insets.getSystemWindowInsetLeft()
                        - insets.getSystemWindowInsetRight());
                    height = Math.max(1, height - insets.getSystemWindowInsetTop()
                        - insets.getSystemWindowInsetBottom());
                }
            }
        } catch (Throwable ignored) {
        }
        try {
            Rect safe = UiViewport.bounds(this);
            if (safe.width() > 0 && safe.height() > 0 && getWidth() > 0 && getHeight() > 0) {
                width = Math.min(width, safe.width());
                height = Math.min(height, safe.height());
            }
        } catch (Throwable ignored) {
        }
        return new int[]{Math.max(1, width), Math.max(1, height)};
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        int margin = SettingsUi.dp(activity, OUTER_MARGIN_DP);
        int[] usable = usableExtent();
        int maxWidth = Math.max(SettingsUi.dp(activity, MIN_USABLE_WIDTH_DP), usable[0] - margin * 2);
        int maxHeight = Math.max(SettingsUi.dp(activity, 64), usable[1] - margin * 2);
        int preferred = collapsed ? SettingsUi.dp(activity, COLLAPSED_MIN_WIDTH_DP)
            : SettingsUi.dp(activity, EXPANDED_WIDTH_DP);
        int mode = MeasureSpec.getMode(widthSpec);
        int specSize = MeasureSpec.getSize(widthSpec);
        int wantWidth = preferred;
        if (mode == MeasureSpec.EXACTLY && specSize > 0) wantWidth = specSize;
        else if (mode == MeasureSpec.AT_MOST && specSize > 0) wantWidth = Math.min(wantWidth, specSize);
        wantWidth = Math.max(1, Math.min(wantWidth, maxWidth));
        int childWidth = Math.max(1, wantWidth - getPaddingLeft() - getPaddingRight());
        int childHeight = Math.max(1, maxHeight - getPaddingTop() - getPaddingBottom());
        super.onMeasure(MeasureSpec.makeMeasureSpec(wantWidth, MeasureSpec.EXACTLY),
            MeasureSpec.makeMeasureSpec(childHeight, MeasureSpec.AT_MOST));
        int measuredWidth = Math.min(getMeasuredWidth(), maxWidth);
        int measuredHeight = Math.min(getMeasuredHeight(), maxHeight);
        setMeasuredDimension(Math.max(1, measuredWidth), Math.max(1, measuredHeight));
    }

    /**
     * Compact translucent PokeBattle-style matchup card drawn from the read-only telemetry JSON.
     * It is non-clickable so combat taps pass through to the game.
     */
    private final class MatchupCardView extends View {
        private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final TextPaint textPaint = new TextPaint(Paint.ANTI_ALIAS_FLAG);
        private final TextPaint subPaint = new TextPaint(Paint.ANTI_ALIAS_FLAG);
        private final Paint barPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint badgePaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
        private final RectF rect = new RectF();
        private final Rect src = new Rect();
        private final TextPaint measurePaint = new TextPaint();
        private boolean valid;
        private String activeName = "", foeName = "";
        private int activeType0, activeType1, foeType0, foeType1;
        private int activeHp, activeMaxHp, foeHp, foeMaxHp;
        private final int[][] activeMoves = new int[3][3];
        private final int[][] foeMoves = new int[3][3];
        private int moveCount, headroom, catchState;
        private String lastLoggedKey = "";
        private long lastLogMs;

        MatchupCardView(Activity context) {
            super(context);
            textPaint.setTypeface(Theme.medium());
            textPaint.setTextSize(SettingsUi.dp(context, 10));
            subPaint.setTypeface(Theme.mono());
            subPaint.setTextSize(SettingsUi.dp(context, 8.5f));
            measurePaint.set(textPaint);
            strokePaint.setStyle(Paint.Style.STROKE);
            strokePaint.setStrokeWidth(Math.max(1, SettingsUi.dp(context, 1)));
            barPaint.setStyle(Paint.Style.FILL);
            setClickable(false);
            setFocusable(false);
        }

        boolean hasData() { return valid; }

        boolean update(String json) {
            boolean ok = false;
            try {
                JSONObject o = new JSONObject(json == null ? "{}" : json);
                ok = o.optInt("valid", 0) != 0 && o.optInt("inBattle", 0) != 0;
                JSONObject a = o.optJSONObject("active");
                JSONObject f = o.optJSONObject("foe");
                if (ok && a != null && f != null) {
                    activeName = a.optString("name", "");
                    foeName = f.optString("name", "");
                    int[] at = typesOf(a.optJSONArray("types"));
                    int[] ft = typesOf(f.optJSONArray("types"));
                    activeType0 = at[0]; activeType1 = at[1];
                    foeType0 = ft[0]; foeType1 = ft[1];
                    activeHp = a.optInt("hp", 0); activeMaxHp = a.optInt("maxHp", 0);
                    foeHp = f.optInt("hp", 0); foeMaxHp = f.optInt("maxHp", 0);
                    readMoves(a, activeMoves);
                    readMoves(f, foeMoves);
                    moveCount = o.optInt("moveCount", 0);
                    headroom = o.optInt("headroom", 0);
                    catchState = o.optInt("catchState", 0);
                }
            } catch (Throwable ignored) {
                ok = false;
            }
            valid = ok;
            if (valid) {
                setContentDescription("Matchup card. " + activeName + " against " + foeName + ".");
                String key = activeName + "|" + foeName + "|" + moveCount + "|" + catchState;
                long now = System.currentTimeMillis();
                if (!key.equals(lastLoggedKey) && now - lastLogMs >= 1000) {
                    lastLoggedKey = key;
                    lastLogMs = now;
                    android.util.Log.i("PGRazorGBL", "op=MatchupCard active=" + activeName
                        + " foe=" + foeName + " moves=" + moveCount + " catchState=" + catchState);
                }
                invalidate();
            } else {
                setContentDescription("Matchup card unavailable");
            }
            return valid;
        }

        private int[] typesOf(JSONArray array) {
            int[] out = {0, 0};
            if (array == null) return out;
            out[0] = array.optInt(0, 0);
            out[1] = array.optInt(1, 0);
            return out;
        }

        private void readMoves(JSONObject side, int[][] out) {
            for (int i = 0; i < 3; ++i) out[i] = new int[]{0, 0, 0};
            JSONObject fast = side.optJSONObject("fast");
            if (fast != null) out[0] = new int[]{fast.optInt("type", 0), fast.optInt("power", 0), fast.optInt("energy", 0)};
            JSONArray charged = side.optJSONArray("charged");
            if (charged != null) {
                for (int i = 0; i < 2 && i < charged.length(); ++i) {
                    JSONObject m = charged.optJSONObject(i);
                    if (m == null) continue;
                    out[i + 1] = new int[]{m.optInt("type", 0), m.optInt("power", 0), m.optInt("energy", 0)};
                }
            }
        }

        private int preferredHeight() {
            return SettingsUi.dp(activity, 92);
        }

        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            int w = MeasureSpec.getSize(widthSpec);
            if (w <= 0) w = SettingsUi.dp(activity, EXPANDED_WIDTH_DP - 18);
            int h = preferredHeight();
            int mode = MeasureSpec.getMode(heightSpec);
            int hSize = MeasureSpec.getSize(heightSpec);
            if (mode == MeasureSpec.EXACTLY && hSize > 0) h = hSize;
            else if (mode == MeasureSpec.AT_MOST && hSize > 0) h = Math.min(h, hSize);
            h = Math.max(1, Math.min(h, Math.max(1, usableExtent()[1])));
            setMeasuredDimension(Math.max(1, w), h);
        }

        @Override protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            if (!valid) return;
            canvas.save();
            canvas.clipRect(0, 0, getWidth(), getHeight());
            try {
                drawCard(canvas);
            } finally {
                canvas.restore();
            }
        }

        private void drawCard(Canvas canvas) {
            float w = Math.max(1f, getWidth()), h = Math.max(1f, getHeight());
            float pad = SettingsUi.dp(activity, 7);
            float radius = SettingsUi.dp(activity, 10);
            // Translucent rounded background in the PokeBattle card style.
            int surface = Theme.surface();
            fillPaint.setColor((surface & 0x00ffffff) | 0xB8000000);
            rect.set(0, 0, w, h);
            canvas.drawRoundRect(rect, radius, radius, fillPaint);
            strokePaint.setColor(Theme.border());
            canvas.drawRoundRect(rect, radius, radius, strokePaint);

            textPaint.setColor(Theme.ink());
            subPaint.setColor(Theme.muted());
            float y = pad;
            float line = SettingsUi.dp(activity, 7);
            float sideStep = SettingsUi.dp(activity, 26);
            y = drawSide(canvas, "FOE", foeName, foeType0, foeType1, foeHp, foeMaxHp, y, w, pad);
            if (y + line <= h - pad) drawMoveSegments(canvas, foeMoves, y, pad, w - pad, line);
            y += line + SettingsUi.dp(activity, 5);
            if (y + sideStep <= h) {
                y = drawSide(canvas, "YOU", activeName, activeType0, activeType1, activeHp, activeMaxHp, y, w, pad);
                if (y + line <= h - pad) drawMoveSegments(canvas, activeMoves, y, pad, w - pad, line);
                y += line + SettingsUi.dp(activity, 3);
            }

            String hint = "mv " + moveCount + "  +" + headroom;
            if (catchState == 3) hint += "  foe charge ready";
            else if (catchState == 2) hint += "  catch swap next fast";
            else if (catchState == 1) hint += "  foe charging";
            float baseline = y + SettingsUi.dp(activity, 7);
            if (baseline > h - SettingsUi.dp(activity, 2)) return;
            CharSequence clipped = TextUtils.ellipsize(hint, subPaint, Math.max(0, w - 2 * pad), TextUtils.TruncateAt.END);
            canvas.drawText(clipped, 0, clipped.length(), pad, baseline, subPaint);
        }

        private float drawSide(Canvas canvas, String tag, String name, int type0, int type1,
                               int hp, int maxHp, float y, float w, float pad) {
            float baseline = y + SettingsUi.dp(activity, 9);
            float x = pad;
            String label = tag + " ";
            canvas.drawText(label, x, baseline, subPaint);
            x += subPaint.measureText(label);
            float right = w - pad;
            String hpText = maxHp > 0 ? hp + "/" + maxHp : "?";
            float hpWidth = subPaint.measureText(hpText);
            float badgesWidth = SettingsUi.dp(activity, 11) + SettingsUi.dp(activity, 2);
            int badgeCount = (PogoType.of(type0).known() ? 1 : 0) + (PogoType.of(type1).known() ? 1 : 0);
            float maxName = right - x - hpWidth - SettingsUi.dp(activity, 4) - badgesWidth * badgeCount;
            CharSequence shown = maxName > 0
                ? TextUtils.ellipsize(name == null ? "" : name, textPaint, maxName, TextUtils.TruncateAt.END)
                : "";
            canvas.drawText(shown, 0, shown.length(), x, baseline, textPaint);
            x += textPaint.measureText(shown, 0, shown.length()) + SettingsUi.dp(activity, 2);
            x = drawBadge(canvas, type0, x, y, maxName);
            if (x + badgesWidth <= right - hpWidth) drawBadge(canvas, type1, x, y, maxName);
            canvas.drawText(hpText, Math.max(pad, right - hpWidth), baseline, subPaint);
            float barTop = y + SettingsUi.dp(activity, 12);
            drawHpBar(canvas, hp, maxHp, pad, right, barTop, SettingsUi.dp(activity, 4));
            return barTop + SettingsUi.dp(activity, 4) + SettingsUi.dp(activity, 4);
        }

        private float drawBadge(Canvas canvas, int typeId, float x, float y, float maxName) {
            PogoType type = PogoType.of(typeId);
            if (!type.known()) return x;
            float size = SettingsUi.dp(activity, 11);
            if (x + size > getWidth() - SettingsUi.dp(activity, 7)) return x;
            Bitmap badge = icon(type.badgeAsset());
            if (badge != null) {
                src.set(0, 0, badge.getWidth(), badge.getHeight());
                rect.set(x, y, x + size, y + size);
                canvas.drawBitmap(badge, src, rect, badgePaint);
            } else {
                fillPaint.setColor(type.color);
                rect.set(x, y + SettingsUi.dp(activity, 1), x + size, y + size - SettingsUi.dp(activity, 1));
                canvas.drawRoundRect(rect, SettingsUi.dp(activity, 2), SettingsUi.dp(activity, 2), fillPaint);
            }
            return x + size + SettingsUi.dp(activity, 2);
        }

        private void drawHpBar(Canvas canvas, int hp, int maxHp, float left, float right, float top, float height) {
            float radius = height / 2f;
            fillPaint.setColor(Theme.raised());
            rect.set(left, top, right, top + height);
            canvas.drawRoundRect(rect, radius, radius, fillPaint);
            float ratio = maxHp > 0 ? Math.max(0f, Math.min(1f, (float) hp / (float) maxHp)) : 0f;
            if (ratio <= 0f) return;
            fillPaint.setColor(ratio > 0.5f ? Theme.success() : ratio > 0.25f ? Theme.warn() : Theme.danger());
            rect.set(left, top, left + (right - left) * ratio, top + height);
            canvas.drawRoundRect(rect, radius, radius, fillPaint);
        }

        private void drawMoveSegments(Canvas canvas, int[][] moves, float top, float left, float right, float height) {
            int count = 3;
            float gap = SettingsUi.dp(activity, 3);
            float width = (right - left - gap * (count - 1)) / count;
            if (width <= 0f) return;
            for (int i = 0; i < count; ++i) {
                PogoType type = PogoType.of(moves[i][0]);
                float l = left + i * (width + gap);
                rect.set(l, top, l + width, top + height);
                Bitmap segment = icon("bar_seg_" + (i + 1) + ".png");
                if (segment != null) {
                    src.set(0, 0, segment.getWidth(), segment.getHeight());
                    barPaint.setColorFilter(type.filter);
                    barPaint.setAlpha(type.known() ? 235 : 90);
                    canvas.drawBitmap(segment, src, rect, barPaint);
                    barPaint.setColorFilter(null);
                    barPaint.setAlpha(255);
                } else {
                    // Safe fallback when the bar segment asset is missing.
                    fillPaint.setColor(type.known() ? type.color : 0xff3A444E);
                    canvas.drawRoundRect(rect, height / 2f, height / 2f, fillPaint);
                }
            }
        }
    }
}
