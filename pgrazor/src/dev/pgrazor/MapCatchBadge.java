package dev.pgrazor;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.view.View;

/** Small, touch-through map-catching badge, styled like the VGP overlays. */
final class MapCatchBadge extends View {
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private String label = "";
    private String display = "";
    MapCatchBadge(Context context) {
        super(context);
        setClickable(false); setFocusable(false);
    }
    /** Control's catch status stays a stable English token (tests read it); the badge shows it localized. */
    private static String localized(String raw) {
        if (raw == null || raw.isEmpty() || raw.startsWith("×")) return raw == null ? "" : raw;
        switch (raw) {
            case "WAIT": return I18n.t("mapbadge_wait");
            case "CATCH": return I18n.t("mapbadge_catch");
            case "CAUGHT": return I18n.t("mapbadge_caught");
            case "FLED": return I18n.t("mapbadge_fled");
            case "RETRY": return I18n.t("mapbadge_retry");
            case "STOPPED": return I18n.t("mapbadge_stopped");
            case "NO BALLS": return I18n.t("mapbadge_no_balls");
            default: return raw;
        }
    }
    void refresh(boolean visible) {
        label = visible ? Control.mapCatchLabel() : "";
        display = localized(label);
        setVisibility(label.isEmpty() ? GONE : VISIBLE);
        setContentDescription(I18n.format("mapbadge_desc", display));
        if (!label.isEmpty()) invalidate();
    }
    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        canvas.save(); canvas.scale(getWidth()/54f, getHeight()/54f);
        paint.setStyle(Paint.Style.FILL); paint.setColor(Theme.surface());
        canvas.drawRoundRect(1,1,53,53,14,14,paint);
        boolean count = label.startsWith("×");
        int tint = count || "CAUGHT".equals(label) ? Color.rgb(33,188,125)
            : "FLED".equals(label) || "STOPPED".equals(label) ? Color.rgb(235,126,85) : Theme.accent();
        paint.setColor(tint); canvas.drawCircle(27,21,13,paint);
        paint.setColor(Color.WHITE); paint.setStrokeWidth(2.5f);
        canvas.drawLine(14,21,40,21,paint); canvas.drawCircle(27,21,4.5f,paint);
        paint.setColor(Theme.surface()); canvas.drawCircle(27,21,2.2f,paint);
        if ("CATCH".equals(label) || "RETRY".equals(label)) {
            paint.setStyle(Paint.Style.STROKE); paint.setColor(tint); paint.setStrokeWidth(2);
            float rotation = (android.os.SystemClock.uptimeMillis()%1200)*.3f;
            canvas.drawArc(10,4,44,38,rotation,110,false,paint);
        }
        paint.setStyle(Paint.Style.FILL); paint.setColor(tint); paint.setTextSize(count ? 13 : 9);
        paint.setTypeface(Typeface.DEFAULT_BOLD); paint.setTextAlign(Paint.Align.CENTER);
        if (!count) { float textWidth = paint.measureText(display); if (textWidth > 50f) paint.setTextSize(Math.max(6f, 9f * 50f / textWidth)); }
        canvas.drawText(display,27,count ? 49 : 48,paint);
        canvas.restore();
    }
}
