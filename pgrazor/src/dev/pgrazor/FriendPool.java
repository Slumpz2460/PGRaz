package dev.pgrazor;

import android.content.Context;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.function.BiConsumer;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * The PGRazor friend code pool on the PGRazor Live server. Every call uses the Shiny Sniper Discord sign-in
 * ({@link SniperAccess}); there is no second sign-in. The server never lists the whole pool: a batch is a few
 * codes this Discord account has not been given before, and only for accounts that share their own code.
 * Network calls run on their own thread and report back through the callback on that thread.
 */
final class FriendPool {
    private FriendPool() {}

    /** The batch error when this Discord account has no code in the pool. Compared by identity. */
    static final String SHARE_FIRST = new String(I18n.t("friends_pool_share_first"));

    static void share(Context context, String code, Consumer<Boolean> done) {
        run("pgrazor-friend-share", () -> {
            boolean ok;
            try { SniperAccess.call(context, "/v1/friends/share", new JSONObject().put("code", code).toString()); ok = true; }
            catch (Exception e) { ok = false; }
            done.accept(ok);
        });
    }

    static void unshare(Context context, List<String> codes, Consumer<Boolean> done) {
        run("pgrazor-friend-unshare", () -> {
            boolean ok;
            try { SniperAccess.call(context, "/v1/friends/unshare", new JSONObject().put("codes", new JSONArray(codes)).toString()); ok = true; }
            catch (Exception e) { ok = false; }
            done.accept(ok);
        });
    }

    /** Up to count codes from the pool (never this account's own, never ones it was given before). */
    static void batch(Context context, int count, List<String> exclude, BiConsumer<List<String>, String> done) {
        run("pgrazor-friend-batch", () -> {
            List<String> codes = new ArrayList<>();
            String error = null;
            try {
                String body = new JSONObject().put("count", count).put("exclude", new JSONArray(exclude)).toString();
                codes = Friends.codesFrom(new JSONObject(SniperAccess.call(context, "/v1/friends/batch", body)).optJSONArray("codes"));
            } catch (SniperAccess.Denied d) {
                error = d.notMember ? I18n.t("friends_pool_join_discord") : I18n.t("friends_pool_sign_in_again");
            } catch (SniperAccess.Status s) {
                error = s.code == 409 ? SHARE_FIRST : s.code == 429 ? I18n.t("friends_pool_daily_limit")
                    : s.code == 404 ? I18n.t("friends_pool_unavailable") : I18n.format("friends_pool_error", s.code);
            } catch (IOException e) {
                error = I18n.t("friends_pool_unreachable");
            } catch (Exception e) {
                error = I18n.t("friends_pool_bad_answer");
            }
            done.accept(codes, error);
        });
    }

    /** Tells the pool this code's friend list is full, so it is handed out less for a while. */
    static void reportFull(Context context, String code) {
        if (!Friends.validCode(code)) return;
        run("pgrazor-friend-full", () -> {
            try { SniperAccess.call(context, "/v1/friends/full", new JSONObject().put("code", code).toString()); }
            catch (Exception ignored) { }
        });
    }

    private static void run(String name, Runnable task) {
        Thread t = new Thread(task, name);
        t.setDaemon(true);
        t.start();
    }
}
