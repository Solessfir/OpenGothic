package org.opengothic.app;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.View;

import androidx.core.content.ContextCompat;

import org.opengothic.launcher.R;

/**
 * Vector mockup of the landscape touch screen layout, drawn in the launcher's palette
 * so every label localizes cleanly and stays sharp at any screen density.
 */
final class TouchDiagramView extends View {
    private static final float VW = 980f;
    private static final float VH = 415f;

    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint dash = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();
    private final Path path = new Path();

    private final int cGround, cSurface, cSelected, cBorder, cBorderSoft, cText, cSoft, cMuted, cDim, cAccent;
    private final int cBlue = 0xFF5EA9E6;

    TouchDiagramView(Context context) {
        super(context);
        cGround = ContextCompat.getColor(context, R.color.og_ground);
        cSurface = ContextCompat.getColor(context, R.color.og_surface);
        cSelected = ContextCompat.getColor(context, R.color.og_selected);
        cBorder = ContextCompat.getColor(context, R.color.og_border);
        cBorderSoft = ContextCompat.getColor(context, R.color.og_border_soft);
        cText = ContextCompat.getColor(context, R.color.og_text);
        cSoft = ContextCompat.getColor(context, R.color.og_soft);
        cMuted = ContextCompat.getColor(context, R.color.og_muted);
        cDim = ContextCompat.getColor(context, R.color.og_dim);
        cAccent = ContextCompat.getColor(context, R.color.og_accent);

        fill.setStyle(Paint.Style.FILL);
        stroke.setStyle(Paint.Style.STROKE);
        stroke.setStrokeJoin(Paint.Join.ROUND);
        stroke.setStrokeCap(Paint.Cap.ROUND);
        dash.setStyle(Paint.Style.STROKE);
        dash.setPathEffect(new DashPathEffect(new float[]{6f, 5f}, 0f));
    }

    @Override
    protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
        int w = MeasureSpec.getSize(widthMeasureSpec);
        if (w <= 0) w = Math.round(640 * getResources().getDisplayMetrics().density);
        int desiredH = Math.round(w * (VH / VW));
        int h = resolveSize(desiredH, heightMeasureSpec);
        setMeasuredDimension(w, h);
    }

    @Override
    protected void onDraw(Canvas c) {
        super.onDraw(c);
        int w = getWidth(), h = getHeight();
        if (w <= 0 || h <= 0) return;

        // Card background
        fill.setColor(cGround);
        rect.set(0, 0, w, h);
        float cr = Math.min(w, h) * 0.025f;
        c.drawRoundRect(rect, cr, cr, fill);
        stroke.setColor(cBorderSoft);
        stroke.setStrokeWidth(Math.max(1f, getResources().getDisplayMetrics().density));
        c.drawRoundRect(rect, cr, cr, stroke);

        float scale = Math.min(w / VW, h / VH);
        float ox = (w - VW * scale) * 0.5f;
        float oy = (h - VH * scale) * 0.5f;
        c.save();
        c.translate(ox, oy);
        c.scale(scale, scale);

        Context ctx = getContext();

        // Phone outer & inner silhouette
        fill.setColor(0xFF141210);
        rect.set(200, 26, 780, 342);
        c.drawRoundRect(rect, 28, 28, fill);
        stroke.setColor(cMuted);
        stroke.setStrokeWidth(2.4f);
        c.drawRoundRect(rect, 28, 28, stroke);

        fill.setColor(cGround);
        rect.set(214, 38, 766, 330);
        c.drawRoundRect(rect, 18, 18, fill);
        stroke.setColor(cBorderSoft);
        stroke.setStrokeWidth(1.5f);
        c.drawRoundRect(rect, 18, 18, stroke);

        // Camera dot on left bezel
        fill.setColor(0xFF1F1C19);
        c.drawCircle(228, 184, 5, fill);
        stroke.setColor(cBorder);
        stroke.setStrokeWidth(1.2f);
        c.drawCircle(228, 184, 5, stroke);

        // Left half: movement stick zone
        fill.setColor(0x0DE07A3F);
        rect.set(218, 42, 488, 326);
        c.drawRoundRect(rect, 14, 14, fill);
        dash.setColor(cBorder);
        dash.setStrokeWidth(1.2f);
        c.drawRoundRect(rect, 14, 14, dash);

        dash.setColor(cAccent);
        dash.setStrokeWidth(1.6f);
        c.drawCircle(348, 214, 50, dash);
        fill.setColor(cSelected);
        c.drawCircle(348, 214, 18, fill);
        stroke.setColor(cAccent);
        stroke.setStrokeWidth(2f);
        c.drawCircle(348, 214, 18, stroke);

        // Stick directional arrows
        fill.setColor(cAccent);
        drawTriangle(c, 348, 152, 343, 161, 353, 161);
        drawTriangle(c, 348, 276, 343, 267, 353, 267);
        drawTriangle(c, 286, 214, 295, 209, 295, 219);
        drawTriangle(c, 410, 214, 401, 209, 401, 219);

        drawFitText(c, ctx.getString(R.string.og_touch_diag_left_title), 348, 82, 246, 13.5f, cText, true, Paint.Align.CENTER);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_left_sub1), 348, 100, 246, 11f, cMuted, false, Paint.Align.CENTER);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_left_sub2), 348, 116, 246, 11f, cMuted, false, Paint.Align.CENTER);

        // Right half: look & steer zone
        fill.setColor(0x0B5EA9E6);
        rect.set(494, 42, 762, 326);
        c.drawRoundRect(rect, 14, 14, fill);
        dash.setColor(cBorderSoft);
        dash.setStrokeWidth(1.2f);
        c.drawRoundRect(rect, 14, 14, dash);

        stroke.setColor(cBlue);
        stroke.setStrokeWidth(1.8f);
        c.drawLine(556, 148, 620, 148, stroke);
        c.drawLine(556, 148, 564, 143, stroke);
        c.drawLine(556, 148, 564, 153, stroke);
        c.drawLine(620, 148, 612, 143, stroke);
        c.drawLine(620, 148, 612, 153, stroke);
        c.drawLine(588, 120, 588, 176, stroke);
        c.drawLine(588, 120, 583, 128, stroke);
        c.drawLine(588, 120, 593, 128, stroke);
        c.drawLine(588, 176, 583, 168, stroke);
        c.drawLine(588, 176, 593, 168, stroke);

        drawFitText(c, ctx.getString(R.string.og_touch_diag_right_title), 588, 82, 175, 13.5f, cText, true, Paint.Align.CENTER);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_right_sub), 588, 100, 175, 11f, cMuted, false, Paint.Align.CENTER);

        // Upper-right buttons: Menu & Inventory
        fill.setColor(cSelected);
        stroke.setColor(cSoft);
        stroke.setStrokeWidth(1.6f);
        rect.set(722, 56, 750, 84);
        c.drawRoundRect(rect, 6, 6, fill);
        c.drawRoundRect(rect, 6, 6, stroke);
        stroke.setColor(cText);
        c.drawLine(729, 65, 743, 65, stroke);
        c.drawLine(729, 70, 743, 70, stroke);
        c.drawLine(729, 75, 743, 75, stroke);

        stroke.setColor(cSoft);
        rect.set(722, 96, 750, 124);
        c.drawRoundRect(rect, 6, 6, fill);
        c.drawRoundRect(rect, 6, 6, stroke);
        stroke.setColor(cText);
        c.drawCircle(736, 112, 6, stroke);
        c.drawLine(733, 105, 739, 105, stroke);

        // Lower-right arc: Use/Attack, Draw, Jump, Block
        fill.setColor(cSelected);
        stroke.setColor(cAccent);
        stroke.setStrokeWidth(2f);
        c.drawCircle(722, 278, 32, fill);
        c.drawCircle(722, 278, 32, stroke);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_use), 722, 276, 54, 10.5f, cText, true, Paint.Align.CENTER);
        drawFitText(c, ctx.getString(R.string.og_pad_attack), 722, 289, 54, 9.5f, cAccent, false, Paint.Align.CENTER);

        stroke.setColor(cSoft);
        stroke.setStrokeWidth(1.6f);
        c.drawCircle(704, 188, 18, fill);
        c.drawCircle(704, 188, 18, stroke);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_draw_short), 704, 192, 32, 9f, cText, true, Paint.Align.CENTER);

        c.drawCircle(654, 218, 18, fill);
        c.drawCircle(654, 218, 18, stroke);
        drawFitText(c, ctx.getString(R.string.og_pad_jump), 654, 222, 32, 9f, cText, true, Paint.Align.CENTER);

        fill.setColor(cSurface);
        c.drawCircle(628, 278, 18, fill);
        dash.setColor(cMuted);
        dash.setStrokeWidth(1.5f);
        c.drawCircle(628, 278, 18, dash);
        drawFitText(c, ctx.getString(R.string.og_pad_block), 628, 282, 32, 8.5f, cSoft, true, Paint.Align.CENTER);

        // Right external callouts
        stroke.setStrokeWidth(1.4f);
        stroke.setColor(cDim);
        c.drawLine(752, 70, 798, 70, stroke);
        drawFitText(c, ctx.getString(R.string.og_pad_pause), 806, 67, 166, 12.5f, cText, true, Paint.Align.LEFT);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_menu_hold), 806, 82, 166, 11f, cAccent, false, Paint.Align.LEFT);

        c.drawLine(752, 110, 798, 110, stroke);
        drawFitText(c, ctx.getString(R.string.og_pad_inventory), 806, 107, 166, 12.5f, cText, true, Paint.Align.LEFT);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_inv_hold), 806, 122, 166, 11f, cAccent, false, Paint.Align.LEFT);

        c.drawLine(724, 188, 798, 188, stroke);
        drawFitText(c, ctx.getString(R.string.og_pad_draw), 806, 185, 166, 12.5f, cText, true, Paint.Align.LEFT);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_draw_hold), 806, 200, 166, 11f, cAccent, false, Paint.Align.LEFT);

        stroke.setColor(cAccent);
        c.drawLine(756, 278, 798, 278, stroke);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_use_attack), 806, 272, 166, 12.5f, cText, true, Paint.Align.LEFT);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_use_sub1), 806, 287, 166, 11f, cMuted, false, Paint.Align.LEFT);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_use_sub2), 806, 302, 166, 11f, cMuted, false, Paint.Align.LEFT);

        // Bottom callouts for Block & Jump
        stroke.setColor(cDim);
        c.drawLine(628, 298, 628, 376, stroke);
        c.drawLine(628, 376, 604, 376, stroke);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_block_sub), 596, 380, 320, 12f, cSoft, false, Paint.Align.RIGHT);

        c.drawLine(654, 238, 654, 358, stroke);
        c.drawLine(654, 358, 676, 358, stroke);
        drawFitText(c, ctx.getString(R.string.og_pad_jump), 684, 362, 260, 12f, cText, true, Paint.Align.LEFT);

        // Left external callout: multi-finger gestures
        drawFitText(c, ctx.getString(R.string.og_controls_gestures_title), 184, 84, 174, 12.5f, cAccent, true, Paint.Align.RIGHT);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_g1), 184, 108, 174, 11f, cSoft, false, Paint.Align.RIGHT);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_g2), 184, 128, 174, 11f, cSoft, false, Paint.Align.RIGHT);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_g3), 184, 148, 174, 11f, cSoft, false, Paint.Align.RIGHT);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_g4), 184, 168, 174, 11f, cSoft, false, Paint.Align.RIGHT);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_g5), 184, 194, 174, 11f, cMuted, false, Paint.Align.RIGHT);
        drawFitText(c, ctx.getString(R.string.og_touch_diag_g6), 184, 214, 174, 11f, cMuted, false, Paint.Align.RIGHT);

        c.restore();
    }

    private void drawTriangle(Canvas c, float x1, float y1, float x2, float y2, float x3, float y3) {
        path.reset();
        path.moveTo(x1, y1);
        path.lineTo(x2, y2);
        path.lineTo(x3, y3);
        path.close();
        c.drawPath(path, fill);
    }

    private void drawFitText(Canvas c, String s, float x, float y, float maxW, float size, int color, boolean bold, Paint.Align align) {
        if (s == null || s.isEmpty()) return;
        text.setColor(color);
        text.setTypeface(bold ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        text.setTextAlign(align);
        text.setTextSize(size);
        float measured = text.measureText(s);
        if (measured > maxW && measured > 0f) {
            float scaled = Math.max(8.5f, size * (maxW / measured));
            text.setTextSize(scaled);
            if (text.measureText(s) > maxW) {
                int count = text.breakText(s, true, maxW - text.measureText("…"), null);
                s = count > 0 ? s.substring(0, count).trim() + "…" : s;
            }
        }
        c.drawText(s, x, y, text);
    }
}
