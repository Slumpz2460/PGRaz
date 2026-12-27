package dev.pgrazor;

import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffColorFilter;
import android.graphics.Rect;
import android.graphics.RectF;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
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
    private static final int MATCHUP_CARD_HEIGHT_DP = 132;
    private static final long MATCHUP_GRACE_MS = 1600;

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
    private long lastInBattleMs;
    private final Handler hudHandler = new Handler(Looper.getMainLooper());
    private final Runnable hideAfterBattle = new Runnable() {
        @Override public void run() {
            if (!GblActionBridge.inBattle()) hideGblHud();
        }
    };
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
        title = SettingsUi.text(activity, I18n.t("gbl_overlay_title"), (int) Theme.TYPE_MICRO, Theme.accent());
        title.setTypeface(Theme.medium());
        title.setLetterSpacing(0.04f);
        title.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
        singleLine(title);
        header.addView(title, new LayoutParams(0, -2, 1f));
        collapseToggle = SettingsUi.text(activity, "-", (int) Theme.TYPE_SECTION, Theme.muted());
        collapseToggle.setGravity(Gravity.CENTER);
        collapseToggle.setSingleLine(true);
        collapseToggle.setContentDescription(I18n.t("gbl_collapse_overlay"));
        collapseToggle.setBackground(SettingsUi.pressable(activity));
        collapseToggle.setClickable(true);
        collapseToggle.setFocusable(true);
        collapseToggle.setOnClickListener(v -> setCollapsedState(!collapsed, true));
        header.addView(collapseToggle, new LayoutParams(SettingsUi.dp(activity, 26), SettingsUi.dp(activity, 28)));
        close = SettingsUi.text(activity, "×", (int) Theme.TYPE_SECTION, Theme.muted());
        close.setGravity(Gravity.CENTER);
        close.setSingleLine(true);
        close.setContentDescription(I18n.t("gbl_hide_overlay"));
        close.setBackground(SettingsUi.pressable(activity));
        close.setClickable(true);
        close.setFocusable(true);
        close.setOnClickListener(v -> {
            GblActionBridge.setOverlayEnabled(false);
            hideGblHud();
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
        score = SettingsUi.text(activity, "W 0 · L 0", (int) Theme.TYPE_BODY, Theme.ink());
        score.setTypeface(Theme.mono());
        score.setLetterSpacing(0f);
        score.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
        singleLine(score);
        tabular(score);
        scoreRow.addView(score, new LayoutParams(0, -2, 1f));
        detailsToggle = SettingsUi.text(activity, "⋯", (int) Theme.TYPE_META, Theme.muted());
        detailsToggle.setGravity(Gravity.CENTER);
        detailsToggle.setSingleLine(true);
        detailsToggle.setContentDescription(I18n.t("gbl_show_details"));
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

        autoRow = toggleRow(bodyContainer, I18n.t("gbl_auto_battle"), () -> {
            GblActionBridge.setAutoBattle(!GblActionBridge.running());
            refreshState();
        });
        autoValue = (TextView) autoRow.getChildAt(1);
        shieldRow = toggleRow(bodyContainer, I18n.t("gbl_shield_policy"), () -> {
            GblActionBridge.setShieldPolicy(!GblActionBridge.shieldPolicy());
            refreshState();
        });
        shieldValue = (TextView) shieldRow.getChildAt(1);
        pauseRow = toggleRow(bodyContainer, I18n.t("gbl_pause"), () -> {
            GblActionBridge.setPaused(!GblActionBridge.paused());
            refreshState();
        });
        pauseValue = (TextView) pauseRow.getChildAt(1);
        tankRow = toggleRow(bodyContainer, I18n.t("gbl_tanking"), () -> {
            GblActionBridge.setTanking(!GblActionBridge.tanking());
            refreshState();
        });
        tankValue = (TextView) tankRow.getChildAt(1);
        matchupRow = toggleRow(bodyContainer, I18n.t("gbl_matchup_card"), () -> {
            GblActionBridge.setMatchupCardEnabled(!GblActionBridge.matchupCardEnabled());
            refreshState();
        });
        matchupValue = (TextView) matchupRow.getChildAt(1);

        matchupCard = new MatchupCardView(activity);
        matchupCard.setVisibility(View.GONE);
        bodyContainer.addView(matchupCard, new LayoutParams(-1, SettingsUi.dp(activity, MATCHUP_CARD_HEIGHT_DP)));
        addView(bodyContainer, new LayoutParams(-1, -2));

        collapsedChip = SettingsUi.text(activity, "W 0  ·  L 0", (int) Theme.TYPE_MICRO, Theme.ink());
        collapsedChip.setTypeface(Theme.mono());
        collapsedChip.setGravity(Gravity.CENTER);
        singleLine(collapsedChip);
        tabular(collapsedChip);
        collapsedChip.setContentDescription(I18n.t("gbl_expand_overlay"));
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
        if (!showDetails) setMatchupCardVisible(false);
        detailsToggle.setText(detailsExpanded ? "▾" : "⋯");
        detailsToggle.setContentDescription(I18n.t(detailsExpanded ? "gbl_hide_details" : "gbl_show_details"));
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
        lp.width = ViewGroup.LayoutParams.WRAP_CONTENT;
        lp.height = ViewGroup.LayoutParams.WRAP_CONTENT;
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
        collapseToggle.setContentDescription(I18n.t(collapsed ? "gbl_expand_overlay" : "gbl_collapse_overlay"));
        if (hostLayer != null) {
            // Strict wrap-content host bounds: the root never takes MATCH_PARENT width/height.
            // Attachment is controlled by refresh(); collapsing never re-adds a hidden view.
            ViewGroup.LayoutParams cur = getLayoutParams();
            if (!(cur instanceof FrameLayout.LayoutParams)
                || cur.width != ViewGroup.LayoutParams.WRAP_CONTENT
                || cur.height != ViewGroup.LayoutParams.WRAP_CONTENT) {
                setLayoutParams(hostLayoutParams());
            }
        }
        applyTheme();
    }

    private void refreshState() {
        int[] winsLosses = GblActionBridge.winsLosses();
        String scoreText = String.format(Locale.US, "W %d · L %d", winsLosses[0], winsLosses[1]);
        if (!scoreText.contentEquals(score.getText())) score.setText(scoreText);
        String chipText = String.format(Locale.US, "W %d · L %d", winsLosses[0], winsLosses[1]);
        if (!chipText.contentEquals(collapsedChip.getText())) collapsedChip.setText(chipText);
        // Decoupled polling: during a full-charge / charged-move window only the cached score
        // and card update; league discovery polling is paused for that combat window.
        boolean charged = GblActionBridge.chargedReady();
        if (!charged) {
            String leagueText = GblActionBridge.leagueStatusLine();
            String tabText = GblActionBridge.leagueTabLabel();
            if (!tabText.isEmpty()) {
                leagueText = String.format(Locale.US, I18n.t("gbl_tab_prefix"), tabText)
                    + (leagueText.isEmpty() ? "" : " · " + leagueText);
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
        title.setContentDescription(String.format(Locale.US, I18n.t("gbl_overlay_desc"),
            winsLosses[0], winsLosses[1]));
        refreshMatchupCard();
    }

    private void setPill(TextView value, String text, boolean active) {
        if (!text.contentEquals(value.getText())) value.setText(text);
        value.setTextColor(active ? Theme.accent() : Theme.muted());
        value.setBackground(SettingsUi.shape(activity, active ? Theme.accentSoft() : Theme.surface(),
            8, active ? Theme.accent() : Theme.border()));
    }

    /**
     * Shows the box only during a live GBL battle (plus the 1.6 s grace hold after battle).
     * Teardown is independent of the R menu: closing the HUD never dismisses the R popup,
     * and opening/closing the R popup never hides or re-attaches the HUD.
     */
    void refresh(boolean gate) {
        boolean running = GblActionBridge.running();
        boolean battle = running && GblActionBridge.inBattle();
        long now = System.currentTimeMillis();
        if (battle) lastInBattleMs = now;
        boolean hold = battle || (lastInBattleMs != 0 && now - lastInBattleMs <= MATCHUP_GRACE_MS);
        boolean show = gate && running && GblActionBridge.overlayEnabled() && hold;
        if (!show) {
            // Session stopped, overlay hidden or battle ended: clear stale collapsed flags and
            // remove both the W/L card and the matchup host from the overlay parent.
            boolean hadStale = collapsed || manualExpandThisBattle || battleWasActive;
            battleWasActive = false;
            manualExpandThisBattle = false;
            if (hadStale) {
                collapsed = false;
                applyCollapsedState();
                applyDetailsState();
                GblActionBridge.clearOverlayCollapsedState();
            }
            hideGblHud();
            return;
        }
        hudHandler.removeCallbacks(hideAfterBattle);
        if (getVisibility() != View.VISIBLE) setVisibility(View.VISIBLE);
        ensureAttached();
        // Auto-collapse once when entering a live battle gate only when the matchup card is
        // disabled. With the card enabled the HUD stays expanded so combat taps never turn it
        // into a grey chip/bar and the live matchup card remains visible.
        boolean card = GblActionBridge.matchupCardEnabled();
        if (battle && !battleWasActive) {
            GblActionBridge.clearOverlayCollapsedState();
            if (card) {
                if (collapsed) setCollapsedState(false, false);
            } else if (!manualExpandThisBattle && !collapsed) {
                setCollapsedState(true, false);
            }
        }
        if (!battle && battleWasActive) {
            // Battle ended: keep the last card for the grace window, then tear down.
            manualExpandThisBattle = false;
            if (collapsed) setCollapsedState(false, false);
            GblActionBridge.clearOverlayCollapsedState();
            hudHandler.removeCallbacks(hideAfterBattle);
            hudHandler.postDelayed(hideAfterBattle, MATCHUP_GRACE_MS);
        }
        if (!battle) manualExpandThisBattle = false;
        battleWasActive = battle;
        refreshState();
    }

    /**
     * Tears down the GBL HUD: cancels pending HUD runnables, hides the matchup card and removes
     * the W/L card (with its matchup host) from the overlay parent so no pill or dark bar stays
     * pinned over the map. It never touches the R menu.
     */
    void hideGblHud() {
        hudHandler.removeCallbacks(hideAfterBattle);
        lastInBattleMs = 0;
        lastMatchupPollMs = 0;
        battleWasActive = false;
        manualExpandThisBattle = false;
        if (matchupCard.hasData() || matchupCard.isMatchActive()) matchupCard.reset();
        setMatchupCardVisibleRaw(false);
        if (getVisibility() != View.GONE) setVisibility(View.GONE);
        ViewGroup current = getParent() instanceof ViewGroup ? (ViewGroup) getParent() : null;
        if (current != null) current.removeView(this);
    }

    @Override protected void onDetachedFromWindow() {
        hudHandler.removeCallbacks(hideAfterBattle);
        super.onDetachedFromWindow();
    }

    private void refreshMatchupCard() {
        long now = System.currentTimeMillis();
        boolean battleHold = isBattleHold(now);
        // In battle the card occupies its dedicated slot even when the details row is closed.
        boolean showCard = GblActionBridge.matchupCardEnabled()
            && !collapsed && (detailsExpanded || battleHold);
        if (!showCard) {
            setMatchupCardVisible(false);
            return;
        }
        if (now - lastMatchupPollMs < 250 && matchupCard.hasData()) {
            setMatchupCardVisible(true);
            return;
        }
        lastMatchupPollMs = now;
        boolean shown = matchupCard.update(GblActionBridge.cachedMatchupJson());
        // Keep the valid card visible and measured through in-battle gaps; hide/zero-height
        // only outside battle with no valid cached matchup.
        setMatchupCardVisible(shown || (battleHold && matchupCard.hasData()));
    }

    private boolean isBattleHold(long now) {
        return GblActionBridge.inBattle()
            || (lastInBattleMs != 0 && now - lastInBattleMs <= MATCHUP_GRACE_MS)
            || matchupCard.isMatchActive();
    }

    /** Shows the matchup card or collapses it to GONE with a 0dp height (no grey host bar). */
    private void setMatchupCardVisible(boolean show) {
        long now = System.currentTimeMillis();
        // During battle with valid cached telemetry the card is never zero-sized or left as an
        // empty bar; GONE + 0dp is used only outside battle with no valid cached matchup.
        boolean stayInBattle = isBattleHold(now) && matchupCard.hasData()
            && GblActionBridge.matchupCardEnabled();
        boolean visible = show || stayInBattle;
        int vis = visible ? View.VISIBLE : View.GONE;
        if (matchupCard.getVisibility() != vis) matchupCard.setVisibility(vis);
        ViewGroup.LayoutParams lp = matchupCard.getLayoutParams();
        int height = visible ? SettingsUi.dp(activity, MATCHUP_CARD_HEIGHT_DP) : 0;
        if (lp != null && lp.height != height) {
            lp.height = height;
            matchupCard.setLayoutParams(lp);
        }
    }

    private void setMatchupCardVisibleRaw(boolean show) {
        int vis = show ? View.VISIBLE : View.GONE;
        if (matchupCard.getVisibility() != vis) matchupCard.setVisibility(vis);
        ViewGroup.LayoutParams lp = matchupCard.getLayoutParams();
        int height = show ? SettingsUi.dp(activity, MATCHUP_CARD_HEIGHT_DP) : 0;
        if (lp != null && lp.height != height) {
            lp.height = height;
            matchupCard.setLayoutParams(lp);
        }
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
            // Edge-docked card with explicit safe margins; the content spans the full card
            // width so "W 0 · L 0" and the ON/RUNNING pills never clip against the corner.
            setPadding(padH, padTop, padH, padBottom);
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
    private static final class MoveInfo {
        int type, power, energy, id, turns, fastMoves, turnsToCharge, buffMask;
        String name = "", buffTags = "";
    }

    private final class MatchupCardView extends View {
        private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final TextPaint textPaint = new TextPaint(Paint.ANTI_ALIAS_FLAG);
        private final TextPaint subPaint = new TextPaint(Paint.ANTI_ALIAS_FLAG);
        private final Paint barPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint badgePaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
        private final RectF rect = new RectF();
        private final Rect src = new Rect();
        private final RectF cardRect = new RectF();
        private final Path cardPath = new Path();
        private boolean valid;
        private long lastValidMs;
        private long lastInBattleMs;
        private boolean matchActive;
        private String activeName = "", foeName = "";
        private int activeType0, activeType1, foeType0, foeType1;
        private int activeHp, activeMaxHp, foeHp, foeMaxHp;
        private int activeEnergy, foeEnergy;
        private final MoveInfo activeFast = new MoveInfo();
        private final MoveInfo[] activeCharged = {new MoveInfo(), new MoveInfo()};
        private final MoveInfo[] foeCharged = {new MoveInfo(), new MoveInfo()};
        private final MoveInfo[] activePredicted = {new MoveInfo(), new MoveInfo()};
        private final MoveInfo[] foePredicted = {new MoveInfo(), new MoveInfo()};
        private int activePredictedCount, foePredictedCount;
        private int activeMoveCount, foeMoveCount;
        private boolean activeMoveCountCertain, foeMoveCountCertain;
        private final MoveInfo foeFast = new MoveInfo();
        private int fastCount, headroom, catchState, catchFastToCharge, shieldChoice;
        private String shieldPolicy = "";
        private String lastLoggedKey = "";
        private long lastLogMs;

        MatchupCardView(Activity context) {
            super(context);
            textPaint.setTypeface(Theme.medium());
            textPaint.setTextSize(SettingsUi.dp(context, 10));
            subPaint.setTypeface(Theme.mono());
            subPaint.setTextSize(SettingsUi.dp(context, 8.5f));
            strokePaint.setStyle(Paint.Style.STROKE);
            strokePaint.setStrokeWidth(Math.max(1, SettingsUi.dp(context, 1)));
            barPaint.setStyle(Paint.Style.FILL);
            setClickable(false);
            setFocusable(false);
            // No stray host background: the card draws its own rounded translucent surface.
            setBackground(null);
        }

        boolean hasData() { return valid; }
        boolean isMatchActive() { return matchActive; }

        boolean update(String json) {
            long now = System.currentTimeMillis();
            try {
                JSONObject o = new JSONObject(json == null ? "{}" : json);
                boolean inBattleNow = o.optInt("inBattle", 0) != 0;
                if (inBattleNow) {
                    lastInBattleMs = now;
                    matchActive = true;
                } else if (matchActive && (lastInBattleMs == 0 || now - lastInBattleMs > MATCHUP_GRACE_MS)) {
                    matchActive = false;
                }
                boolean ok = o.optInt("valid", 0) != 0 && inBattleNow;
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
                    activeEnergy = a.optInt("energy", 0);
                    foeEnergy = f.optInt("energy", 0);
                    activeMoveCount = a.optInt("moveCount", 0);
                    activeMoveCountCertain = a.optInt("moveCountCertain", 0) != 0;
                    foeMoveCount = f.optInt("moveCount", 0);
                    foeMoveCountCertain = f.optInt("moveCountCertain", 0) != 0;
                    readMoves(a, activeFast, activeCharged);
                    activePredictedCount = readPredicted(a, activePredicted, activeCharged);
                    readMoves(f, foeFast, foeCharged);
                    foePredictedCount = readPredicted(f, foePredicted, foeCharged);
                    fastCount = o.optInt("foeFastCount", o.optInt("moveCount", 0));
                    headroom = o.optInt("overfarmHeadroom", o.optInt("headroom", 0));
                    catchState = o.optInt("catchState", 0);
                    catchFastToCharge = o.optInt("catchFastToCharge", o.optInt("fastToCharge", -1));
                    shieldPolicy = o.optString("shieldPolicy", "");
                    shieldChoice = o.optInt("shieldChoice", -1);
                    valid = true;
                    lastValidMs = now;
                    setContentDescription(String.format(Locale.US, I18n.t("gbl_matchup_desc"),
                        activeName, foeName));
                    String key = activeName + "|" + foeName + "|" + fastCount + "|" + catchState
                        + "|" + foeMoveCount + "|" + foeMoveCountCertain;
                    if (!key.equals(lastLoggedKey) && now - lastLogMs >= 1000) {
                        lastLoggedKey = key;
                        lastLogMs = now;
                        android.util.Log.i("PGRazorGBL", "op=MatchupCard active=" + activeName
                            + " foe=" + foeName + " moves=" + fastCount + " catchState=" + catchState
                            + " foeMoves=" + foeMoveCount + " fastToCharge=" + catchFastToCharge);
                    }
                    invalidate();
                    return true;
                }
                // Transient gap (switch/charge/KO frame) or cache refresh: hold the last valid
                // card only inside the 1.6 s grace window, and never wipe valid telemetry on a
                // HUD tap. A stale matchActive flag must not pin the card over the map.
                if (valid) {
                    if (now - lastValidMs <= MATCHUP_GRACE_MS) return true;
                    valid = false;
                    matchActive = false;
                    setContentDescription(I18n.t("gbl_matchup_unavailable"));
                    invalidate();
                }
                return false;
            } catch (Throwable ignored) {
                if (valid && now - lastValidMs <= MATCHUP_GRACE_MS) return true;
            }
            if (valid) {
                valid = false;
                matchActive = false;
                setContentDescription(I18n.t("gbl_matchup_unavailable"));
                invalidate();
            }
            return false;
        }

        /** Clears the last match telemetry so a torn-down card cannot re-show stale data. */
        void reset() {
            valid = false;
            matchActive = false;
            lastValidMs = 0;
            lastInBattleMs = 0;
            setContentDescription(I18n.t("gbl_matchup_unavailable"));
            invalidate();
        }

        private int[] typesOf(JSONArray array) {
            int[] out = {0, 0};
            if (array == null) return out;
            out[0] = array.optInt(0, 0);
            out[1] = array.optInt(1, 0);
            return out;
        }

        private MoveInfo parseMove(JSONObject m) {
            MoveInfo out = new MoveInfo();
            if (m == null) return out;
            out.type = m.optInt("type", 0);
            out.power = m.optInt("power", 0);
            out.energy = m.optInt("energy", 0);
            out.id = m.optInt("id", 0);
            out.name = m.optString("name", "");
            out.turns = m.optInt("turns", 1);
            out.fastMoves = m.optInt("fastMoves", -1);
            out.turnsToCharge = m.optInt("turnsToCharge", -1);
            out.buffMask = m.optInt("buffMask", 0);
            out.buffTags = m.optString("buffTags", "");
            if (out.name.isEmpty() && out.id > 0) out.name = "#" + out.id;
            return out;
        }

        private void copyMove(MoveInfo dst, MoveInfo src) {
            dst.type = src.type;
            dst.power = src.power;
            dst.energy = src.energy;
            dst.id = src.id;
            dst.name = src.name;
            dst.turns = src.turns;
            dst.fastMoves = src.fastMoves;
            dst.turnsToCharge = src.turnsToCharge;
            dst.buffMask = src.buffMask;
            dst.buffTags = src.buffTags;
        }

        private void readMoves(JSONObject side, MoveInfo fastOut, MoveInfo[] chargedOut) {
            copyMove(fastOut, parseMove(side.optJSONObject("fast")));
            JSONArray charged = side.optJSONArray("charged");
            for (int i = 0; i < 2; ++i) {
                JSONObject m = charged != null && i < charged.length() ? charged.optJSONObject(i) : null;
                copyMove(chargedOut[i], parseMove(m));
            }
        }

        private int readPredicted(JSONObject side, MoveInfo[] predictedOut, MoveInfo[] fallback) {
            JSONArray arr = side.optJSONArray("predicted");
            int count = 0;
            for (int i = 0; i < 2; ++i) {
                JSONObject m = arr != null && i < arr.length() ? arr.optJSONObject(i) : null;
                MoveInfo info = parseMove(m);
                if (arr == null && fallback != null) copyMove(info, fallback[i]);
                copyMove(predictedOut[i], info);
                if (info.type > 0 || info.id > 0 || !info.name.isEmpty()) ++count;
            }
            return count;
        }

        private int preferredHeight() {
            return SettingsUi.dp(activity, MATCHUP_CARD_HEIGHT_DP);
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
            if (!valid || getWidth() <= 0 || getHeight() <= 0) return;
            float w = getWidth(), h = getHeight();
            float radius = SettingsUi.dp(activity, 10);
            // Clip drawing to the rounded card bounds so no text or background bleeds out
            // through the corners or into the host overlay container.
            cardRect.set(0, 0, w, h);
            cardPath.reset();
            cardPath.addRoundRect(cardRect, radius, radius, Path.Direction.CW);
            int save = canvas.save();
            canvas.clipPath(cardPath);
            canvas.clipRect(0, 0, w, h);
            try {
                drawCard(canvas, w, h, radius);
            } finally {
                canvas.restoreToCount(save);
            }
        }

        private void drawCard(Canvas canvas, float w, float h, float radius) {
            float pad = SettingsUi.dp(activity, 6);
            // Translucent rounded background in the PokeBattle card style.
            int surface = Theme.surface();
            fillPaint.setColor((surface & 0x00ffffff) | 0xB8000000);
            rect.set(0.5f, 0.5f, w - 0.5f, h - 0.5f);
            canvas.drawRoundRect(rect, radius, radius, fillPaint);
            strokePaint.setColor(Theme.border());
            canvas.drawRoundRect(rect, radius, radius, strokePaint);

            textPaint.setColor(Theme.ink());
            subPaint.setColor(Theme.muted());
            float y = pad;
            float segH = SettingsUi.dp(activity, 6);
            y = drawSide(canvas, I18n.t("gbl_card_foe"), foeName, foeType0, foeType1,
                foeHp, foeMaxHp, y, w, pad);
            y = drawPrediction(canvas, foeFast, foeEnergy, foePredicted, foePredictedCount,
                foeMoveCount, foeMoveCountCertain, y, w, pad);
            if (y + segH <= h - pad) {
                drawMoveSegments(canvas, foeFast, foeCharged, y, pad, w - pad, segH);
                y += segH;
            }
            y += SettingsUi.dp(activity, 4);
            y = drawSide(canvas, I18n.t("gbl_card_you"), activeName, activeType0, activeType1,
                activeHp, activeMaxHp, y, w, pad);
            y = drawPrediction(canvas, activeFast, activeEnergy, activePredicted, activePredictedCount,
                activeMoveCount, activeMoveCountCertain, y, w, pad);
            if (y + segH <= h - pad) {
                drawMoveSegments(canvas, activeFast, activeCharged, y, pad, w - pad, segH);
                y += segH;
            }
            y += SettingsUi.dp(activity, 2);

            String hint = String.format(Locale.US, I18n.t("gbl_card_hint"), fastCount, headroom);
            if (catchState == 3) hint += " " + I18n.t("gbl_card_charge_ready");
            else if (catchState == 2) hint += " " + I18n.t("gbl_card_catch_swap");
            else if (catchState == 1) hint += " " + I18n.t("gbl_card_building");
            if (catchState == 2 && catchFastToCharge >= 0) hint += " " + catchFastToCharge;
            float baseline = y + SettingsUi.dp(activity, 8);
            if (baseline > h - SettingsUi.dp(activity, 2)) return;
            drawClippedLine(canvas, hint, pad, baseline, Math.max(0f, w - 2 * pad), subPaint);
        }

        private String moveLabel(MoveInfo m) {
            if (m == null) return "?";
            if (!m.name.isEmpty()) return m.name;
            PogoType type = PogoType.of(m.type);
            if (type.known()) return type.key.toUpperCase(Locale.US);
            return m.id > 0 ? "#" + m.id : "?";
        }

        private String moveIndicator(int count, boolean certain) {
            if (count >= 2) return "2";
            if (count == 1) return certain ? "1" : "1/2?";
            return "?";
        }

        /** Fast move name + energy/turn and predicted charged moves above the type bar. */
        private float drawPrediction(Canvas canvas, MoveInfo fast, int energyNow, MoveInfo[] predicted,
                                     int predictedCount, int moveCount, boolean moveCountCertain,
                                     float y, float w, float pad) {
            float lineH = SettingsUi.dp(activity, 10);
            float maxW = Math.max(0f, w - 2 * pad);
            boolean haveFast = fast != null && (fast.type > 0 || fast.id > 0 || !fast.name.isEmpty());
            if (haveFast) {
                StringBuilder sb = new StringBuilder();
                sb.append(I18n.t("gbl_card_fast")).append(' ').append(moveLabel(fast));
                if (fast.energy > 0) {
                    int turns = Math.max(1, fast.turns);
                    sb.append(" +").append(fast.energy).append("E/").append(turns).append('t');
                }
                drawClippedLine(canvas, sb.toString(), pad, y + SettingsUi.dp(activity, 8), maxW, subPaint);
                y += lineH;
            }
            if (predictedCount > 0 || moveCount > 0) {
                StringBuilder pb = new StringBuilder();
                pb.append(I18n.t("gbl_card_pred")).append(' ')
                    .append(moveIndicator(moveCount, moveCountCertain));
                for (int i = 0; i < predictedCount && i < 2; ++i) {
                    MoveInfo m = predicted[i];
                    if (m == null) continue;
                    pb.append(" · ").append(moveLabel(m)).append(' ').append(m.energy).append('E');
                    if (m.fastMoves >= 0) pb.append(' ').append(m.fastMoves).append('f');
                    if (m.turnsToCharge >= 0) pb.append('/').append(m.turnsToCharge).append('t');
                    if (m.buffTags != null && !m.buffTags.isEmpty()) pb.append(' ').append(m.buffTags);
                }
                drawClippedLine(canvas, pb.toString(), pad, y + SettingsUi.dp(activity, 8), maxW, subPaint);
                y += lineH;
            }
            return y;
        }

        private void drawClippedLine(Canvas canvas, String text, float left, float baseline,
                                     float maxWidth, TextPaint paint) {
            if (text == null || text.isEmpty() || maxWidth <= 0f) return;
            // Measure with the exact Paint used to draw the line.
            CharSequence shown = TextUtils.ellipsize(text, paint, maxWidth, TextUtils.TruncateAt.END);
            canvas.drawText(shown, 0, shown.length(), left, baseline, paint);
        }

        private float drawSide(Canvas canvas, String tag, String name, int type0, int type1,
                               int hp, int maxHp, float y, float w, float pad) {
            float baseline = y + SettingsUi.dp(activity, 9);
            float x = pad;
            String label = tag + " ";
            drawClippedLine(canvas, label, x, baseline, w - 2 * pad, subPaint);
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
            if (x + size > getWidth() - SettingsUi.dp(activity, 6)) return x;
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

        private void drawMoveSegments(Canvas canvas, MoveInfo fast, MoveInfo[] charged, float top,
                                      float left, float right, float height) {
            int count = 3;
            float gap = SettingsUi.dp(activity, 3);
            float width = (right - left - gap * (count - 1)) / count;
            if (width <= 0f) return;
            for (int i = 0; i < count; ++i) {
                int typeId = i == 0 ? (fast == null ? 0 : fast.type)
                    : (charged != null && charged[i - 1] != null ? charged[i - 1].type : 0);
                PogoType type = PogoType.of(typeId);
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
