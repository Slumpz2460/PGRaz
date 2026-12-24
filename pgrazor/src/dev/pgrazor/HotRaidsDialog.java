package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.TextView;
import android.widget.Toast;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Feeds > Hot raids: raids with the most players, from the PGRazor Live server, which combines the public
 * hot raids feed with raids PGRazor users report while sharing on the live map. Needs the Shiny Sniper
 * Discord sign-in (the same members-only access). Quick filters pick a tier group and near/worldwide;
 * tap a raid to walk or teleport there.
 */
final class HotRaidsDialog {
    private HotRaidsDialog() {}

    static final double NEAR_KM = 50;
    private static final long REFRESH_MS = 60_000;
    private static final long SOON_MS = 5 * 60_000;

    // Tier groups for the quick filters; index 0 is everything.
    static final int ALL = 0, LOW = 1, FIVE = 2, MEGA = 3, SHADOW = 4, MAX = 5;
    private static final String[] GROUP_KEYS = {"hotraids_group_all", "hotraids_group_low", "hotraids_group_five", "hotraids_group_mega", "hotraids_group_shadow", "hotraids_group_max"};
    static String groupLabel(int g) { return I18n.t(GROUP_KEYS[Math.max(0, Math.min(GROUP_KEYS.length - 1, g))]); }

    private static boolean near;   // "Near me" (within NEAR_KM) instead of worldwide; main thread
    private static int group;      // the chosen tier group; main thread

    static final class Raid {
        final double lat, lon, distanceKm;
        final int dex, level, players, reports;
        final String name, kind;
        final boolean hot, ours;
        final long startsAt, endsAt;
        Raid(JSONObject o) {
            lat = o.optDouble("lat", Double.NaN); lon = o.optDouble("lon", Double.NaN);
            distanceKm = o.optDouble("distance_km", Double.NaN);
            dex = o.optInt("dex", 0); level = o.optInt("level", 0);
            players = o.isNull("players") ? 0 : o.optInt("players", 0); reports = o.optInt("reports", 0);
            String species = o.optString("species", "");
            name = !species.isEmpty() && !"null".equals(species) ? species : dex > 0 ? ShundoSniper.speciesName(dex, "#" + dex) : I18n.t("hotraids_egg");
            kind = o.optString("kind", "raid");
            JSONArray s = o.optJSONArray("sources");
            boolean h = false, p = false;
            for (int i = 0; s != null && i < s.length(); i++) { String v = s.optString(i); h |= "raisel".equals(v); p |= "pgrazor".equals(v); }
            hot = h || !p; ours = p;
            startsAt = millis(o.optLong("starts_at", 0)); endsAt = millis(o.optLong("ends_at", 0));
        }
        boolean valid(long now) { return CooldownState.valid(lat, lon) && endsAt > now; }
        String sources() { return ours && hot ? I18n.t("hotraids_sources_both") : ours ? "PGRazor" : I18n.t("hotraids_sources_hot"); }
    }

    // The server's times are epoch seconds or milliseconds; both become milliseconds.
    static long millis(long t) { return t > 0 && t < 100_000_000_000L ? t * 1000 : t; }

    /** The raid tier from the game's RaidLevel number (as the server sends it); Max Battles are star counts. */
    static String tier(String kind, int level) {
        if ("max".equals(kind)) return level > 0 ? I18n.format("hotraids_tier_max_level", level) : I18n.t("hotraids_tier_max");
        switch (level) {
            case 1: case 2: case 3: case 4: case 5: return level + "★";
            case 6: return I18n.t("hotraids_tier_mega");
            case 7: return I18n.t("hotraids_tier_mega_legendary");
            case 8: return I18n.t("hotraids_tier_ultra_beast");
            case 9: return I18n.t("hotraids_tier_elite");
            case 10: return I18n.t("hotraids_tier_primal");
            case 11: case 12: case 13: case 14: case 15: return I18n.format("hotraids_tier_shadow", level - 10);
            default: return I18n.t("hotraids_tier_raid");
        }
    }

    /** The quick-filter group a raid belongs to; -1 (only under All) when the tier is unknown. */
    static int group(String kind, int level) {
        if ("max".equals(kind)) return MAX;
        if (level >= 1 && level <= 4) return LOW;
        if (level == 5 || level == 8 || level == 9) return FIVE;
        if (level == 6 || level == 7 || level == 10) return MEGA;
        if (level >= 11 && level <= 15) return SHADOW;
        return -1;
    }

    static boolean shows(Raid r, int g) { return g == ALL || group(r.kind, r.level) == g; }

    private static int tierColor(String kind, int level) {
        if ("max".equals(kind)) return Theme.MARK_MAX;
        if (level == 8) return 0xff2f80ed;
        if (level == 9) return 0xffb03a2e;
        if (level == 10) return 0xffd98324;
        switch (group(kind, level)) {
            case LOW: return 0xffd9558f;
            case FIVE: return 0xff6b5bd6;
            case MEGA: return 0xffe4572e;
            case SHADOW: return 0xff7e3fa6;
            default: return 0xff708090;
        }
    }

    /** The egg (or, failing a sprite, the hatched-raid) icon for a tier. */
    private static String tierIcon(String kind, int level, boolean egg) {
        if ("max".equals(kind)) return "auto-max.png";
        if (level == 8) return "raid-ultra.png";
        if (level == 10) return egg ? "raid-primal.png" : "raid-primal-active.png";
        switch (group(kind, level)) {
            case LOW: return egg ? (level >= 3 ? "raid-rare.png" : "raid-normal.png") : "raid-active.png";
            case FIVE: return egg ? "raid-legendary.png" : "raid-active.png";
            case MEGA: return "raid-mega-active.png";
            case SHADOW: return egg ? "raid-shadow.png" : "raid-shadow-active.png";
            default: return egg ? "raid-normal.png" : "raid-active.png";
        }
    }

    static String when(Raid r, long now) {
        if (r.startsAt > now) return I18n.format("hotraids_starts_in", minutes(r.startsAt - now));
        return I18n.format("hotraids_ends_in", minutes(r.endsAt - now));
    }
    private static String minutes(long ms) { long m = Math.max(1, (ms + 59_999) / 60_000); return I18n.format("vgp_minutes", m); }

    static String distance(double km) {
        if (!Double.isFinite(km)) return null;
        return km < 10 ? String.format(Locale.US, "%.1f km", km) : String.format(Locale.US, "%,.0f km", km);
    }

    /** How long a straight walk takes ("8 min", "3 h"); null when it can't be told. */
    static String walkTime(double km, double speedKmh) {
        double minutes = km / speedKmh * 60;
        if (!Double.isFinite(minutes) || minutes < 0) return null;
        if (minutes < 90) return I18n.format("vgp_minutes", Math.max(1, (long) Math.ceil(minutes)));
        return I18n.format("vgp_hours", Math.round(minutes / 60));
    }

    static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        if (!SniperAccess.signedIn(activity)) {
            AlertDialog ask = Theme.builder(Theme.wrap(activity)).setTitle(I18n.t("hotraids_title"))
                .setMessage(I18n.t("hotraids_signin_message"))
                .setNegativeButton(I18n.t("cancel"), null).setPositiveButton(I18n.t("hotraids_signin_button"), (d, w) -> SniperAccess.signIn(activity)).create();
            DialogLifecycle.bind(activity, ask, null);
            ask.setOnShowListener(d -> Theme.chrome(ask));
            ask.show();
            return;
        }
        Context ui = Theme.wrap(activity);
        LinearLayout root = new LinearLayout(ui); root.setOrientation(LinearLayout.VERTICAL);
        AlertDialog dialog = Theme.builder(ui).setTitle(I18n.t("hotraids_title")).setView(root)
            .setNegativeButton(I18n.t("close"), null).setPositiveButton(I18n.t("hotraids_refresh"), null).create();
        Screen screen = new Screen(activity, ui, dialog, root);
        DialogLifecycle.bind(activity, dialog, screen::close);
        dialog.setOnShowListener(d -> screen.attach());
        dialog.show();
    }

    private static final class Screen {
        private final Activity activity;
        private final Context ui;
        private final AlertDialog dialog;
        private final LinearLayout root;
        private final Handler main = new Handler(Looper.getMainLooper());
        private final LiveFeedIcons icons;
        private final Adapter adapter = new Adapter();
        private final Runnable load = this::load;
        private List<Raid> all = new ArrayList<>(), shown = new ArrayList<>();
        private boolean closed, loading, again, loaded;
        private String failure;
        private TextView status, empty;
        private Button[] groupButtons, whereButtons;

        Screen(Activity activity, Context ui, AlertDialog dialog, LinearLayout root) {
            this.activity = activity; this.ui = ui; this.dialog = dialog; this.root = root;
            icons = new LiveFeedIcons(activity);
        }

        void attach() {
            Theme.fullScreen(dialog);
            build();
            Theme.style(root);
            Theme.chrome(dialog);
            highlight();
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> load());
            load();
        }

        private void build() {
            root.setPadding(dp(12), dp(2), dp(12), 0);
            groupButtons = new Button[GROUP_KEYS.length];
            for (int i = 0; i < groupButtons.length; i++) {
                final int g = i;
                groupButtons[i] = button(groupLabel(i));
                groupButtons[i].setOnClickListener(v -> { if (closed) return; group = g; highlight(); render(); });
            }
            root.addView(row(groupButtons));
            whereButtons = new Button[]{button(I18n.t("hotraids_worldwide")), button(I18n.t("hotraids_near_me"))};
            for (int i = 0; i < 2; i++) {
                final boolean n = i == 1;
                whereButtons[i].setOnClickListener(v -> { if (closed || near == n) return; near = n; highlight(); load(); });
            }
            root.addView(row(whereButtons));
            status = new TextView(ui); status.setTextSize(12); status.setPadding(dp(2), dp(6), 0, dp(4));
            status.setText(I18n.t("hotraids_loading"));
            root.addView(status);

            ListView list = new ListView(ui);
            list.setAdapter(adapter);
            list.setDivider(null); list.setDividerHeight(0);
            list.setSelector(new android.graphics.drawable.ColorDrawable(Color.TRANSPARENT));
            list.setClipToPadding(false); list.setPadding(0, 0, 0, dp(8));
            empty = new TextView(ui); empty.setTextSize(14); empty.setGravity(Gravity.CENTER); empty.setPadding(0, dp(32), 0, dp(32));
            FrameLayout holder = new FrameLayout(ui);
            holder.addView(list, new FrameLayout.LayoutParams(-1, -1));
            holder.addView(empty, new FrameLayout.LayoutParams(-1, -2));
            list.setEmptyView(empty);
            list.setOnItemClickListener((parent, view, position, id) -> { if (position >= 0 && position < shown.size()) choose(shown.get(position)); });
            root.addView(holder, new LinearLayout.LayoutParams(-1, 0, 1));
        }

        private LinearLayout row(Button[] buttons) {
            LinearLayout r = new LinearLayout(ui);
            r.setOrientation(LinearLayout.HORIZONTAL);
            for (Button b : buttons) r.addView(b, new LinearLayout.LayoutParams(0, dp(40), 1));
            return r;
        }

        private void highlight() {
            for (int i = 0; i < groupButtons.length; i++) mark(groupButtons[i], i == group);
            mark(whereButtons[0], !near); mark(whereButtons[1], near);
        }

        private static void mark(Button b, boolean on) {
            Theme.selected(b, on);
        }

        private void load() {
            main.removeCallbacks(load);
            if (closed) return;
            if (loading) { again = true; return; }
            loading = true;
            if (!loaded) status.setText(I18n.t("hotraids_loading"));
            double lat = Control.engine.latitude, lon = Control.engine.longitude;
            boolean nearNow = near;
            Context app = activity.getApplicationContext();
            Thread t = new Thread(() -> {
                List<Raid> raids = new ArrayList<>(); String error = null;
                try {
                    JSONObject body = new JSONObject().put("limit", 300);
                    if (CooldownState.valid(lat, lon)) { body.put("lat", lat).put("lon", lon); if (nearNow) body.put("radius_km", NEAR_KM); }
                    JSONArray list = new JSONObject(SniperAccess.call(app, "/v1/raids", body.toString())).optJSONArray("raids");
                    long now = System.currentTimeMillis();
                    for (int i = 0; list != null && i < list.length(); i++) {
                        JSONObject o = list.optJSONObject(i);
                        if (o == null) continue;
                        Raid r = new Raid(o);
                        if (r.valid(now)) raids.add(r);
                    }
                } catch (SniperAccess.Denied d) { error = d.notMember ? I18n.t("hotraids_discord_left") : I18n.t("hotraids_discord_again"); }
                catch (SniperAccess.Status s) { error = s.code == 404 ? I18n.t("hotraids_unavailable") : s.code == 429 ? I18n.t("hotraids_too_many") : I18n.format("hotraids_server_error", s.code); }
                catch (Exception e) { error = I18n.t("hotraids_no_connection"); }
                String err = error;
                main.post(() -> {
                    loading = false;
                    if (closed) return;
                    if (again || nearNow != near) { again = false; load(); return; }   // stale: load the current choice
                    failure = err;
                    if (err == null) { all = raids; loaded = true; }
                    render();
                    main.postDelayed(load, REFRESH_MS);
                });
            }, "pgrazor-hot-raids");
            t.setDaemon(true); t.start();
        }

        private void render() {
            if (closed || status == null) return;
            List<Raid> next = new ArrayList<>();
            for (Raid r : all) if (shows(r, group)) next.add(r);
            shown = next;
            adapter.notifyDataSetChanged();
            String where = near ? I18n.format("hotraids_within_km", (int) NEAR_KM) : "";
            boolean one = shown.size() == 1;
            String what = group == ALL ? I18n.t(one ? "hotraids_what_one_all" : "hotraids_what_all")
                : I18n.format(one ? "hotraids_what_one_group" : "hotraids_what_group", groupLabel(group));
            if (failure != null) status.setText(failure);
            else if (!loaded) status.setText(I18n.t("hotraids_loading"));
            else status.setText(I18n.format("hotraids_status_count", shown.size(), what, where));
            empty.setText(failure != null || !loaded ? "" : I18n.format("hotraids_empty", what, where));
        }

        /** A tapped raid: walk or teleport there. */
        private void choose(Raid r) {
            if (!open(r)) return;
            long now = System.currentTimeMillis();
            double km = CooldownState.distance(Control.engine.latitude, Control.engine.longitude, r.lat, r.lon);
            String walk = walkTime(km, Control.engine.speedKmh), away = distance(km);
            String detail = I18n.format("hotraids_raid_when", when(r, now))
                + (away == null ? "" : I18n.format("hotraids_away", away) + (walk == null ? "" : I18n.format("hotraids_walk_suffix", walk)));
            AlertDialog ask = Theme.builder(ui).setTitle(r.name + " · " + tier(r.kind, r.level))
                .setMessage(detail)
                .setNegativeButton(I18n.t("cancel"), null).setNeutralButton(I18n.t("hotraids_walk_here"), (d, w) -> go(r, false))
                .setPositiveButton(I18n.t("worldmap_teleport"), (d, w) -> {
                    if (open(r)) TeleportDialog.confirm(activity, r.lat, r.lon, (lat, lon) -> go(r, true));
                }).create();
            DialogLifecycle.bind(activity, ask, null);
            ask.setOnShowListener(d -> Theme.chrome(ask));
            ask.show();
        }

        private boolean open(Raid r) {
            if (r.valid(System.currentTimeMillis())) return true;
            toast(I18n.t("hotraids_raid_ended")); return false;
        }

        private boolean go(Raid r, boolean teleport) {
            if (!open(r)) return false;
            if (!Control.canEnable()) { toast(I18n.t("feed_location_not_ready")); return false; }
            if (teleport) Control.teleport(r.lat, r.lon); else { Control.walkTo(r.lat, r.lon); toast(I18n.format("hotraids_walking_to", r.name)); }
            dialog.dismiss(); return true;
        }

        private void toast(String text) { Toast.makeText(activity, text, Toast.LENGTH_SHORT).show(); }

        void close() {
            if (closed) return;
            closed = true;
            main.removeCallbacksAndMessages(null);
        }

        // ------------------------------------------------------------------ rows

        private final class Adapter extends BaseAdapter {
            public int getCount() { return shown.size(); }
            public Object getItem(int position) { return shown.get(position); }
            public long getItemId(int position) { return position; }
            public View getView(int position, View convertView, ViewGroup parent) {
                Holder h = convertView == null ? buildRow(parent.getContext()) : (Holder) convertView.getTag();
                bind(h, shown.get(position), System.currentTimeMillis());
                return h.view;
            }
        }

        private void bind(Holder h, Raid r, long now) {
            boolean egg = r.dex <= 0;
            Bitmap icon = egg ? null : icons.pokemon(r.dex);
            if (icon == null) icon = icons.mapIcon(tierIcon(r.kind, r.level, egg));
            h.icon.setImageBitmap(icon);
            h.icon.setContentDescription(r.name);
            h.name.setText(r.name);
            h.tier.setText(tier(r.kind, r.level));
            h.tierShape.setColor(tierColor(r.kind, r.level));
            if (r.players > 0) { h.players.setText(String.valueOf(r.players)); h.players.setVisibility(View.VISIBLE); }
            else h.players.setVisibility(View.GONE);
            boolean upcoming = r.startsAt > now;
            h.time.setText(when(r, now));
            h.time.setTextColor(upcoming ? Theme.accent() : r.endsAt - now <= SOON_MS ? Theme.danger() : Theme.ink());
            String km = distance(r.distanceKm);
            h.place.setText((km != null ? km + " · " : "") + r.sources());
            h.place.setTextColor(r.ours ? Theme.accent() : Theme.muted());
        }

        private Holder buildRow(Context context) {
            Holder h = new Holder();
            FrameLayout outer = new FrameLayout(context);
            outer.setPadding(0, dp(3), 0, dp(3));
            LinearLayout card = new LinearLayout(context);
            card.setOrientation(LinearLayout.HORIZONTAL); card.setGravity(Gravity.CENTER_VERTICAL);
            card.setBackground(SettingsUi.rowBackground(context));
            card.setPadding(dp(10), dp(8), dp(12), dp(8));
            card.setDuplicateParentStateEnabled(true);
            outer.addView(card, new FrameLayout.LayoutParams(-1, -2));

            h.icon = new ImageView(context); h.icon.setScaleType(ImageView.ScaleType.FIT_CENTER);
            LinearLayout.LayoutParams iconLp = new LinearLayout.LayoutParams(dp(52), dp(52)); iconLp.rightMargin = dp(12);
            card.addView(h.icon, iconLp);

            LinearLayout text = new LinearLayout(context); text.setOrientation(LinearLayout.VERTICAL);
            LinearLayout top = new LinearLayout(context); top.setOrientation(LinearLayout.HORIZONTAL); top.setGravity(Gravity.CENTER_VERTICAL);
            h.name = new TextView(context); h.name.setTextSize(16); h.name.setTypeface(null, Typeface.BOLD); h.name.setTextColor(Theme.ink());
            h.name.setSingleLine(true); h.name.setEllipsize(android.text.TextUtils.TruncateAt.END);
            top.addView(h.name, new LinearLayout.LayoutParams(-2, -2, 0));
            h.tier = new TextView(context); h.tier.setTextSize(11); h.tier.setTypeface(null, Typeface.BOLD); h.tier.setTextColor(Color.WHITE);
            h.tier.setSingleLine(true);
            h.tierShape = new GradientDrawable(); h.tierShape.setCornerRadius(dp(9));
            h.tier.setBackground(h.tierShape); h.tier.setPadding(dp(7), dp(1), dp(7), dp(2));
            LinearLayout.LayoutParams tierLp = new LinearLayout.LayoutParams(-2, -2); tierLp.leftMargin = dp(8);
            top.addView(h.tier, tierLp);
            text.addView(top);
            h.time = new TextView(context); h.time.setTextSize(13); h.time.setPadding(0, dp(2), 0, 0);
            text.addView(h.time);
            h.place = new TextView(context); h.place.setTextSize(12);
            text.addView(h.place);
            card.addView(text, new LinearLayout.LayoutParams(0, -2, 1));

            h.players = new TextView(context); h.players.setTextSize(14); h.players.setTypeface(null, Typeface.BOLD); h.players.setTextColor(Color.WHITE);
            h.players.setGravity(Gravity.CENTER_VERTICAL);
            GradientDrawable pill = new GradientDrawable(); pill.setCornerRadius(dp(8)); pill.setColor(0xffe53950);
            h.players.setBackground(pill);
            Drawable person = new PersonGlyph(Color.WHITE); person.setBounds(0, 0, dp(14), dp(14));
            h.players.setCompoundDrawables(person, null, null, null); h.players.setCompoundDrawablePadding(dp(4));
            h.players.setPadding(dp(7), dp(3), dp(8), dp(3));
            LinearLayout.LayoutParams playersLp = new LinearLayout.LayoutParams(-2, -2); playersLp.leftMargin = dp(8);
            card.addView(h.players, playersLp);

            outer.setTag(h); h.view = outer;
            return h;
        }

        private static final class Holder { View view; ImageView icon; TextView name, tier, time, place, players; GradientDrawable tierShape; }

        private int dp(float v) { return Theme.dp(ui, v); }
        private Button button(String text) {
            Button b = new Button(ui); b.setText(text); b.setAllCaps(false); b.setTextSize(12.5f);
            b.setMinWidth(0); b.setMinimumWidth(0); b.setMinHeight(0); b.setMinimumHeight(0); b.setPadding(dp(2), 0, dp(2), 0);
            b.setSingleLine(true);
            return b;
        }
    }

    /** A small trainer silhouette (head and shoulders), like the game's lobby-count badge. */
    private static final class PersonGlyph extends Drawable {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        PersonGlyph(int color) { paint.setColor(color); }
        @Override public void draw(Canvas c) {
            android.graphics.Rect b = getBounds();
            float w = b.width(), h = b.height(), cx = b.left + w / 2f;
            c.drawCircle(cx, b.top + h * 0.28f, h * 0.24f, paint);
            int saved = c.save();
            c.clipRect(b);
            c.drawRoundRect(new RectF(b.left + w * 0.1f, b.top + h * 0.58f, b.right - w * 0.1f, b.bottom + h * 0.3f), w * 0.35f, w * 0.35f, paint);
            c.restoreToCount(saved);
        }
        @Override public void setAlpha(int alpha) { paint.setAlpha(alpha); }
        @Override public void setColorFilter(ColorFilter cf) { paint.setColorFilter(cf); }
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }
}
