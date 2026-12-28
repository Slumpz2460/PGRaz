package dev.pgrazor;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Shader;
import java.util.List;
import org.json.JSONObject;

/**
 * Renders the catch webhook PNG card: background -> sprite -> title and badges.  With no
 * background pack image the card uses an opaque Theme.java gradient instead of leaving a blank
 * surface.  All colours come from Theme so the card follows the app palette.
 */
final class CatchWebhookCardRenderer {
    static final int WIDTH = 720, HEIGHT = 480;

    private CatchWebhookCardRenderer() {}

    private static int opaque(int color) { return 0xff000000 | (color & 0x00ffffff); }

    private static int textOn(int fill) {
        int r = (fill >> 16) & 0xff, g = (fill >> 8) & 0xff, b = fill & 0xff;
        double luminance = (0.299 * r + 0.587 * g + 0.114 * b) / 255.0;
        return luminance > 0.6 ? 0xff101820 : 0xffffffff;
    }

    private static int badgeFill(String badge) {
        if (CatchEventNormalizer.BADGE_SHUNDO.equals(badge)) return opaque(Theme.warn());
        if (CatchEventNormalizer.BADGE_HUNDO.equals(badge)) return 0xffd94f70;
        if (CatchEventNormalizer.BADGE_SHINY.equals(badge)) return opaque(Theme.accentFill());
        if (CatchEventNormalizer.BADGE_COSTUME.equals(badge)) return 0xff7c5cff;
        if (CatchEventNormalizer.BADGE_BG.equals(badge)) return 0xff3f7fe0;
        return opaque(Theme.accentFill());
    }

    private static void drawCover(Canvas canvas, Bitmap background, Paint paint) {
        float scale = Math.max((float) WIDTH / background.getWidth(), (float) HEIGHT / background.getHeight());
        float width = background.getWidth() * scale, height = background.getHeight() * scale;
        float left = (WIDTH - width) / 2f, top = (HEIGHT - height) / 2f;
        canvas.drawBitmap(background, null, new RectF(left, top, left + width, top + height), paint);
    }

    private static String titleOf(JSONObject event) {
        String species = event.optString("species_name", "").trim();
        int dex = event.optInt("dex", 0);
        if (species.isEmpty()) species = dex > 0 ? "Pokémon #" + dex : "Pokémon";
        return species;
    }

    /**
     * Draws the card from prepared bitmaps.  background and sprite may be null: a Theme gradient
     * background is drawn and the sprite area is left as an empty accent disc.
     */
    static Bitmap render(JSONObject event, Bitmap background, Bitmap sprite) {
        JSONObject safe = event == null ? new JSONObject() : event;
        Bitmap out = Bitmap.createBitmap(WIDTH, HEIGHT, Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(out);
        Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);

        // Layer 1: background image, or the Theme gradient fallback.
        if (background != null) {
            drawCover(canvas, background, paint);
            paint.setShader(null);
            paint.setColor(0x55000000);
            canvas.drawRect(0, 0, WIDTH, HEIGHT, paint);
        } else {
            paint.setShader(new LinearGradient(0, 0, WIDTH, HEIGHT,
                    new int[]{opaque(Theme.bg()), opaque(Theme.surface()), opaque(Theme.raised())},
                    null, Shader.TileMode.CLAMP));
            canvas.drawRect(0, 0, WIDTH, HEIGHT, paint);
            paint.setShader(null);
            paint.setColor(opaque(Theme.accent()));
            canvas.drawRect(0, 0, WIDTH, 8, paint);
            // A soft accent glow behind the sprite keeps the fallback from looking empty.
            paint.setColor((Theme.accent() & 0x00ffffff) | 0x22000000);
            canvas.drawCircle(WIDTH / 2f, HEIGHT * 0.47f, 190, paint);
        }

        // Layer 2: sprite on a translucent platform disc.
        float cx = WIDTH / 2f, cy = HEIGHT * 0.47f;
        paint.setColor(0x33000000);
        canvas.drawCircle(cx, cy, 150, paint);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(4);
        paint.setColor(opaque(Theme.accent()));
        canvas.drawCircle(cx, cy, 150, paint);
        paint.setStyle(Paint.Style.FILL);
        if (sprite != null) {
            float ratio = Math.min(260f / sprite.getWidth(), 260f / sprite.getHeight());
            float sw = sprite.getWidth() * ratio, sh = sprite.getHeight() * ratio;
            canvas.drawBitmap(sprite, null, new RectF(cx - sw / 2f, cy - sh / 2f, cx + sw / 2f, cy + sh / 2f), paint);
        }

        // Title (and a small background name line when present).
        paint.setTypeface(Theme.medium());
        paint.setTextSize(36f);
        paint.setColor(opaque(Theme.ink()));
        canvas.drawText(titleOf(safe), 36, 58, paint);
        String backgroundName = CatchEventNormalizer.cleanName(safe.opt("background_name"));
        if (backgroundName != null) {
            paint.setTextSize(20f);
            paint.setColor(opaque(Theme.muted()));
            canvas.drawText(backgroundName, 36, 88, paint);
        }

        // Layer 3: badges as compact pills along the bottom edge.
        List<String> badges = CatchEventNormalizer.badgeList(safe);
        float x = 36, y = HEIGHT - 78;
        paint.setTextSize(24f);
        paint.setTypeface(Theme.medium());
        for (String badge : badges) {
            float textWidth = paint.measureText(badge);
            float pillWidth = textWidth + 44;
            if (x + pillWidth > WIDTH - 24) break;
            paint.setColor(badgeFill(badge));
            canvas.drawRoundRect(new RectF(x, y, x + pillWidth, y + 48), 24, 24, paint);
            paint.setColor(textOn(badgeFill(badge)));
            canvas.drawText(badge, x + 22, y + 33, paint);
            x += pillWidth + 14;
        }
        return out;
    }

    /** Small self-contained card for the Send Test Webhook check (no pack needed). */
    static Bitmap renderTestCard() {
        JSONObject event = new JSONObject();
        try {
            event.put("species_name", "PGRazor webhook test");
            event.put("dex", 25);
            event.put("cp", 500);
            event.put("badges", new org.json.JSONArray().put("TEST"));
        } catch (org.json.JSONException ignored) {}
        return render(event, null, null);
    }

    /** Loads the cached/override background image and sprite, then draws the card. */
    static Bitmap renderEvent(JSONObject event, CatchSpriteResolver sprites, CatchBackgroundResolver backgrounds) {
        Bitmap background = null, sprite = null;
        JSONObject safe = event == null ? new JSONObject() : event;
        String backgroundId = CatchEventNormalizer.cleanToken(safe.opt("background_id"));
        if (backgrounds != null && backgroundId != null) {
            try {
                byte[] image = backgrounds.image(backgroundId);
                if (image != null) background = BitmapFactory.decodeByteArray(image, 0, image.length);
            } catch (RuntimeException ignored) {}
        }
        if (sprites != null) {
            try {
                CatchSpriteResolver.Sprite found = sprites.resolve(safe.optInt("dex", 0),
                        safe.isNull("form") ? null : safe.optString("form", null),
                        safe.isNull("costume_id") ? null : String.valueOf(safe.opt("costume_id")),
                        safe.optBoolean("female", false), safe.optBoolean("shiny", false));
                if (found != null) {
                    byte[] data = sprites.readSprite(found);
                    sprite = BitmapFactory.decodeByteArray(data, 0, data.length);
                }
            } catch (Exception ignored) {}
        }
        return render(safe, background, sprite);
    }
}
