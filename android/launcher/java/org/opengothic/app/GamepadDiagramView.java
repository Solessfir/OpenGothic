package org.opengothic.app;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.View;

import androidx.core.content.ContextCompat;

import org.opengothic.launcher.R;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * Single-view 3/4-angled vector gamepad diagram that reflects the player's actual Gamepad.ini
 * bindings (including custom remaps, hold actions, chords, swapped sticks, and PlayStation glyphs).
 */
final class GamepadDiagramView extends View {
    private static final float VW = 980f;
    private static final float VH = 425f;

    interface LabelLookup {
        String labelForAction(String action);
    }

    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();
    private final Path path = new Path();

    private final int cGround, cSurface, cSelected, cBorder, cBorderSoft, cText, cSoft, cMuted, cDim, cAccent;
    private final int cY = 0xFFE8B949, cX = 0xFF5EA9E6, cB = 0xFFE06C65, cA = 0xFF78C27A;

    private Map<String, Map<String, String>> sections = Collections.emptyMap();
    private String contextSection = "Gameplay";
    private boolean playStation;
    private LabelLookup lookup;

    GamepadDiagramView(Context context) {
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
    }

    void setData(Map<String, Map<String, String>> bindings, String context, boolean isPlayStation, LabelLookup labels) {
        this.sections = bindings != null ? bindings : Collections.emptyMap();
        this.contextSection = context != null ? context : "Gameplay";
        this.playStation = isPlayStation;
        this.lookup = labels;
        invalidate();
    }

    @Override
    protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
        int w = MeasureSpec.getSize(widthMeasureSpec);
        if (w <= 0) w = Math.round(640 * getResources().getDisplayMetrics().density);
        int desiredH = Math.round(w * (VH / VW));
        int h = resolveSize(desiredH, heightMeasureSpec);
        setMeasuredDimension(w, h);
    }

    // ---- Dynamic binding resolution (mirrors GamepadBindings::bindings) ----

    private static final class Entry {
        final String action;
        final boolean hold;
        final List<String> tokens;
        final String maskKey;

        Entry(String action, boolean hold, List<String> tokens) {
            this.action = action;
            this.hold = hold;
            this.tokens = tokens;
            List<String> sorted = new ArrayList<>(tokens);
            Collections.sort(sorted);
            StringBuilder sb = new StringBuilder();
            for (String t : sorted) {
                if (sb.length() > 0) sb.append('+');
                sb.append(t);
            }
            this.maskKey = sb.toString();
        }
    }

    private List<Entry> effectiveEntries() {
        List<Entry> out = parseSection(sections.get("Gameplay"));
        if (!"Gameplay".equals(contextSection)) {
            List<Entry> over = parseSection(sections.get(contextSection));
            List<Entry> kept = new ArrayList<>();
            for (Entry a : out) {
                boolean shadowed = false;
                for (Entry b : over) {
                    if (a.maskKey.equals(b.maskKey) && (a.hold == b.hold || !b.hold)) {
                        shadowed = true;
                        break;
                    }
                }
                if (!shadowed) kept.add(a);
            }
            kept.addAll(over);
            out = kept;
        }
        return out;
    }

    private static List<Entry> parseSection(Map<String, String> sec) {
        List<Entry> out = new ArrayList<>();
        if (sec == null) return out;
        for (Map.Entry<String, String> e : sec.entrySet()) {
            String val = e.getValue();
            if (val == null || val.isEmpty() || "None".equals(val)) continue;
            for (String rawChoice : val.split(",")) {
                String choice = rawChoice.trim();
                if (choice.isEmpty()) continue;
                boolean hold = choice.startsWith("Hold:");
                if (hold) choice = choice.substring(5).trim();
                List<String> tokens = new ArrayList<>();
                for (String tok : choice.split("\\+")) {
                    String t = tok.trim();
                    if ("Start".equals(t)) t = "Menu";
                    if ("Select".equals(t)) t = "View";
                    if (!t.isEmpty()) tokens.add(t);
                }
                if (!tokens.isEmpty()) out.add(new Entry(e.getKey(), hold, tokens));
            }
        }
        return out;
    }

    private String opt(String section, String key, String fallback) {
        Map<String, String> sec = sections.get(section);
        String v = sec == null ? null : sec.get(key);
        return (v == null || v.isEmpty()) ? fallback : v;
    }

    private String actionName(String action) {
        if (lookup != null) {
            String s = lookup.labelForAction(action);
            if (s != null && !s.isEmpty()) return s;
        }
        return action;
    }

    private String glyph(String button) {
        if (!playStation) return button;
        switch (button) {
            case "A": return "✕";
            case "B": return "○";
            case "X": return "□";
            case "Y": return "△";
            case "LB": return "L1";
            case "RB": return "R1";
            case "LT": return "L2";
            case "RT": return "R2";
            case "Menu": return "Options";
            case "View": return "Share";
            default: return button;
        }
    }

    private String singleTap(List<Entry> entries, String btn) {
        for (Entry e : entries)
            if (!e.hold && e.tokens.size() == 1 && btn.equals(e.tokens.get(0)))
                return actionName(e.action);
        return null;
    }

    private String singleHold(List<Entry> entries, String btn) {
        for (Entry e : entries)
            if (e.hold && e.tokens.size() == 1 && btn.equals(e.tokens.get(0)))
                return actionName(e.action);
        return null;
    }

    private String modChord(List<Entry> entries, String mod, String btn) {
        for (Entry e : entries)
            if (!e.hold && e.tokens.size() == 2 && mod.equals(e.tokens.get(0)) && btn.equals(e.tokens.get(1)))
                return actionName(e.action);
        return null;
    }

    private String buttonPrimary(List<Entry> entries, String btn, String mod) {
        String tap = singleTap(entries, btn);
        if (tap != null) return glyph(btn) + " · " + tap;
        if (btn.equals(mod)) return glyph(btn) + " · " + getContext().getString(R.string.og_pad_diag_modifier);
        String hold = singleHold(entries, btn);
        if (hold != null) return getContext().getString(R.string.og_pad_hold, glyph(btn)) + " · " + hold;
        return glyph(btn) + " · —";
    }

    private String buttonSecondary(List<Entry> entries, String btn, String mod) {
        List<String> parts = new ArrayList<>();
        String tap = singleTap(entries, btn);
        String hold = singleHold(entries, btn);
        if (tap != null && hold != null)
            parts.add(getContext().getString(R.string.og_pad_diag_hold_short, hold));
        String chord = modChord(entries, mod, btn);
        if (chord != null)
            parts.add(glyph(mod) + "+: " + chord);
        if (parts.isEmpty() && btn.equals(mod)) {
            Set<String> targets = new LinkedHashSet<>();
            for (Entry e : entries) {
                if (!e.hold && e.tokens.size() == 2 && mod.equals(e.tokens.get(0))) {
                    String t = e.tokens.get(1);
                    if (t.startsWith("Dpad")) targets.add("D-pad");
                    else targets.add(glyph(t));
                }
            }
            if (!targets.isEmpty()) {
                StringBuilder sb = new StringBuilder();
                for (String t : targets) {
                    if (sb.length() > 0) sb.append(", ");
                    sb.append(t);
                }
                parts.add("+ " + sb);
            }
        }
        if (parts.isEmpty() && "A".equals(btn) && !"Gameplay".equals(contextSection)) {
            parts.add(glyph(mod) + "+" + glyph(btn) + ": " + getContext().getString(R.string.og_pad_diag_sheathe_use));
        }
        StringBuilder out = new StringBuilder();
        for (String p : parts) {
            if (out.length() > 0) out.append(" · ");
            out.append(p);
        }
        return out.toString();
    }

    private String stickChordSummary(List<Entry> entries, String stickPrefix) {
        Map<String, List<String>> byMod = new LinkedHashMap<>();
        for (Entry e : entries) {
            if (e.hold || e.tokens.size() != 2) continue;
            String trigger = e.tokens.get(1);
            if (!trigger.startsWith(stickPrefix)) continue;
            String mod = e.tokens.get(0);
            List<String> list = byMod.get(mod);
            if (list == null) {
                list = new ArrayList<>();
                byMod.put(mod, list);
            }
            list.add(actionName(e.action));
        }
        if (byMod.isEmpty()) return null;
        Map.Entry<String, List<String>> first = byMod.entrySet().iterator().next();
        return glyph(first.getKey()) + " + " + getContext().getString(R.string.og_pad_diag_stick_attacks);
    }

    private String[] dpadLines(List<Entry> entries, String mod) {
        String[] dirs = {"DpadUp", "DpadDown", "DpadLeft", "DpadRight"};
        boolean allQuick = true, allWheel = true;
        List<String> tapLabels = new ArrayList<>();
        List<String> modLabels = new ArrayList<>();
        for (String d : dirs) {
            String tap = singleTap(entries, d);
            String hold = singleHold(entries, d);
            if (tap == null || !hasActionOn(entries, d, false, "Quick")) allQuick = false;
            if (hold == null || !hasActionOn(entries, d, true, "Wheel")) allWheel = false;
            if (tap != null && !tapLabels.contains(tap)) tapLabels.add(tap);
            String m = modChord(entries, mod, d);
            if (m != null && !modLabels.contains(m)) modLabels.add(m);
        }
        Context ctx = getContext();
        String l1 = allQuick ? "D-Pad · " + ctx.getString(R.string.og_pad_diag_quick_slots)
                : (tapLabels.isEmpty() ? "D-Pad · —" : "D-Pad · " + join(tapLabels, " / "));
        String l2 = allWheel ? ctx.getString(R.string.og_pad_diag_hold_short, ctx.getString(R.string.og_pad_diag_slot_wheels)) : "";
        String l3 = modLabels.isEmpty() ? "" : glyph(mod) + "+: " + join(modLabels, " / ");
        return new String[]{l1, l2, l3};
    }

    private static boolean hasActionOn(List<Entry> entries, String btn, boolean hold, String actionPrefix) {
        for (Entry e : entries)
            if (e.hold == hold && e.tokens.size() == 1 && btn.equals(e.tokens.get(0)) && e.action.startsWith(actionPrefix))
                return true;
        return false;
    }

    private static String join(List<String> items, String sep) {
        StringBuilder sb = new StringBuilder();
        for (String s : items) {
            if (sb.length() > 0) sb.append(sep);
            sb.append(s);
        }
        return sb.toString();
    }

    // ---- Drawing ----

    @Override
    protected void onDraw(Canvas c) {
        super.onDraw(c);
        int w = getWidth(), h = getHeight();
        if (w <= 0 || h <= 0) return;

        // Card container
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

        List<Entry> entries = effectiveEntries();
        String mod = opt("Controller", "ExplorationModifier", "LB");
        boolean swapped = "RightStick".equals(opt("Axes", "MovementStick", "LeftStick"));
        Context ctx = getContext();

        // ================= SINGLE-VIEW 3/4 CONTROLLER SILHOUETTE =================
        // Triggers LT / RT
        drawTrigger(c, true, glyph("LT"));
        drawTrigger(c, false, glyph("RT"));

        // Bumpers LB / RB
        drawBumper(c, true, glyph("LB"));
        drawBumper(c, false, glyph("RB"));

        // Main controller body
        path.reset();
        path.moveTo(340, 142);
        path.cubicTo(376, 134, 428, 132, 490, 132);
        path.cubicTo(552, 132, 604, 134, 640, 142);
        path.cubicTo(668, 148, 686, 178, 698, 240);
        path.cubicTo(708, 294, 696, 330, 668, 332);
        path.cubicTo(644, 334, 622, 304, 600, 274);
        path.cubicTo(584, 260, 562, 258, 490, 258);
        path.cubicTo(418, 258, 396, 260, 380, 274);
        path.cubicTo(358, 304, 336, 334, 312, 332);
        path.cubicTo(284, 330, 272, 294, 282, 240);
        path.cubicTo(294, 178, 312, 148, 340, 142);
        path.close();
        fill.setColor(cSurface);
        c.drawPath(path, fill);
        stroke.setColor(cMuted);
        stroke.setStrokeWidth(2.5f);
        c.drawPath(path, stroke);

        // Top notch & center circle
        fill.setColor(cBorder);
        rect.set(478, 139, 502, 143);
        c.drawRoundRect(rect, 2, 2, fill);
        stroke.setColor(cBorder);
        stroke.setStrokeWidth(1.5f);
        c.drawCircle(490, 158, 7, stroke);

        // View & Menu buttons
        fill.setColor(cBorderSoft);
        stroke.setColor(cSoft);
        stroke.setStrokeWidth(1.6f);
        rect.set(448, 176, 470, 186);
        c.drawRoundRect(rect, 5, 5, fill);
        c.drawRoundRect(rect, 5, 5, stroke);
        rect.set(510, 176, 532, 186);
        c.drawRoundRect(rect, 5, 5, fill);
        c.drawRoundRect(rect, 5, 5, stroke);

        // Left Stick
        drawStick(c, 364, 194, "L");
        // Right Stick
        drawStick(c, 556, 236, "R");

        // D-Pad
        path.reset();
        path.moveTo(412, 216);
        path.lineTo(426, 216); path.lineTo(426, 230);
        path.lineTo(440, 230); path.lineTo(440, 244);
        path.lineTo(426, 244); path.lineTo(426, 258);
        path.lineTo(412, 258); path.lineTo(412, 244);
        path.lineTo(398, 244); path.lineTo(398, 230);
        path.lineTo(412, 230);
        path.close();
        fill.setColor(cSelected);
        c.drawPath(path, fill);
        stroke.setColor(cSoft);
        stroke.setStrokeWidth(1.8f);
        c.drawPath(path, stroke);

        // Face buttons: Y, X, B, A
        drawFace(c, 614, 166, cY, glyph("Y"));
        drawFace(c, 586, 192, cX, glyph("X"));
        drawFace(c, 642, 192, cB, glyph("B"));
        drawFace(c, 614, 218, cA, glyph("A"));

        // ================= CALLOUT LINES & LIVE LABELS =================
        stroke.setStrokeWidth(1.4f);

        // Top Center: View & Menu
        stroke.setColor(cDim);
        c.drawLine(459, 174, 459, 44, stroke);
        c.drawLine(459, 44, 430, 44, stroke);
        drawFitText(c, buttonPrimary(entries, "View", mod), 422, 39, 404, 13f, cText, true, Paint.Align.RIGHT);
        drawFitText(c, buttonSecondary(entries, "View", mod), 422, 56, 404, 11.5f, cMuted, false, Paint.Align.RIGHT);

        c.drawLine(521, 174, 521, 44, stroke);
        c.drawLine(521, 44, 550, 44, stroke);
        drawFitText(c, buttonPrimary(entries, "Menu", mod), 558, 39, 404, 13f, cText, true, Paint.Align.LEFT);
        drawFitText(c, buttonSecondary(entries, "Menu", mod), 558, 56, 404, 11.5f, cMuted, false, Paint.Align.LEFT);

        // Left Column: LT, LB, Left Stick / L3, D-Pad
        stroke.setColor(cAccent);
        c.drawLine(366, 102, 282, 102, stroke);
        drawFitText(c, buttonPrimary(entries, "LT", mod), 274, 104, 262, 13f, cText, true, Paint.Align.RIGHT);
        drawFitText(c, buttonSecondary(entries, "LT", mod), 274, 120, 262, 11f, cMuted, false, Paint.Align.RIGHT);

        stroke.setColor(cDim);
        c.drawLine(348, 134, 306, 134, stroke);
        c.drawLine(306, 134, 306, 150, stroke);
        c.drawLine(306, 150, 282, 150, stroke);
        drawFitText(c, buttonPrimary(entries, "LB", mod), 274, 148, 262, 13f, cText, true, Paint.Align.RIGHT);
        drawFitText(c, buttonSecondary(entries, "LB", mod), 274, 164, 262, 11.5f, cMuted, false, Paint.Align.RIGHT);

        // Left Stick + L3
        c.drawLine(341, 194, 292, 194, stroke);
        c.drawLine(292, 194, 292, 238, stroke);
        c.drawLine(292, 238, 282, 238, stroke);
        drawBracket(c, 278, 284, 212, 266);
        String lsRole = swapped ? ctx.getString(R.string.og_pad_diag_camera_stick) : ctx.getString(R.string.og_pad_diag_move_stick);
        String lsSub = swapped ? ctx.getString(R.string.og_pad_diag_camera_sub) : stickChordSummary(entries, "LeftStick");
        if (lsSub == null) lsSub = ctx.getString(R.string.og_pad_diag_move_sub);
        drawFitText(c, lsRole, 272, 222, 260, 13f, cText, true, Paint.Align.RIGHT);
        drawFitText(c, lsSub, 272, 240, 260, 11.5f, cMuted, false, Paint.Align.RIGHT);
        drawFitText(c, stickClickLine(entries, "L3", mod), 272, 259, 260, 11.5f, cAccent, false, Paint.Align.RIGHT);

        // D-Pad (bottom-left)
        c.drawLine(419, 260, 419, 366, stroke);
        c.drawLine(419, 366, 382, 366, stroke);
        String[] dpad = dpadLines(entries, mod);
        drawFitText(c, dpad[0], 374, 362, 360, 13f, cText, true, Paint.Align.RIGHT);
        if (!dpad[1].isEmpty())
            drawFitText(c, dpad[1], 374, 379, 360, 11.5f, cMuted, false, Paint.Align.RIGHT);
        if (!dpad[2].isEmpty())
            drawFitText(c, dpad[2], 374, dpad[1].isEmpty() ? 379 : 396, 360, 11.5f, cMuted, false, Paint.Align.RIGHT);

        // Right Column: RT, RB, Bracketed Face Buttons, Right Stick / R3
        stroke.setColor(cAccent);
        c.drawLine(614, 102, 698, 102, stroke);
        drawFitText(c, buttonPrimary(entries, "RT", mod), 706, 104, 262, 13f, cText, true, Paint.Align.LEFT);
        drawFitText(c, buttonSecondary(entries, "RT", mod), 706, 120, 262, 11f, cMuted, false, Paint.Align.LEFT);

        stroke.setColor(cDim);
        c.drawLine(632, 134, 674, 134, stroke);
        c.drawLine(674, 134, 674, 150, stroke);
        c.drawLine(674, 150, 698, 150, stroke);
        drawFitText(c, buttonPrimary(entries, "RB", mod), 706, 148, 262, 13f, cText, true, Paint.Align.LEFT);
        drawFitText(c, buttonSecondary(entries, "RB", mod), 706, 164, 262, 11.5f, cAccent, false, Paint.Align.LEFT);

        // Bracketed Face Buttons (Y, X, B, A)
        c.drawLine(656, 192, 686, 192, stroke);
        c.drawLine(686, 192, 686, 250, stroke);
        c.drawLine(686, 250, 694, 250, stroke);
        drawBracket(c, 700, 694, 196, 312);

        drawFaceRow(c, 206, cY, "Y", entries, mod);
        drawFaceRow(c, 232, cX, "X", entries, mod);
        drawFaceRow(c, 258, cB, "B", entries, mod);
        drawFaceRow(c, 284, cA, "A", entries, mod);
        String aSub = buttonSecondary(entries, "A", mod);
        if (!aSub.isEmpty())
            drawFitText(c, aSub, 724, 303, 244, 11f, cMuted, false, Paint.Align.LEFT);

        // Right Stick + R3 (bottom-right)
        stroke.setColor(cDim);
        c.drawLine(556, 259, 556, 366, stroke);
        c.drawLine(556, 366, 598, 366, stroke);
        String rsRole = swapped ? ctx.getString(R.string.og_pad_diag_move_stick) : ctx.getString(R.string.og_pad_diag_camera_stick);
        String rsSub = swapped ? stickChordSummary(entries, "RightStick") : ctx.getString(R.string.og_pad_diag_camera_sub);
        if (rsSub == null) rsSub = ctx.getString(R.string.og_pad_diag_move_sub);
        drawFitText(c, rsRole, 606, 362, 360, 13f, cText, true, Paint.Align.LEFT);
        drawFitText(c, rsSub, 606, 379, 360, 11.5f, cMuted, false, Paint.Align.LEFT);
        drawFitText(c, stickClickLine(entries, "R3", mod), 606, 396, 360, 11.5f, cAccent, false, Paint.Align.LEFT);

        c.restore();
    }

    private String stickClickLine(List<Entry> entries, String btn, String mod) {
        String p = buttonPrimary(entries, btn, mod);
        String s = buttonSecondary(entries, btn, mod);
        return s.isEmpty() ? p : p + " · " + s;
    }

    private void drawFaceRow(Canvas c, float y, int dotColor, String btn, List<Entry> entries, String mod) {
        fill.setColor(dotColor);
        c.drawCircle(712, y - 4, 5, fill);
        String p = buttonPrimary(entries, btn, mod);
        String s = !"A".equals(btn) ? buttonSecondary(entries, btn, mod) : "";
        String line = s.isEmpty() ? p : p + " / " + s;
        drawFitText(c, line, 724, y, 244, 12.5f, cText, true, Paint.Align.LEFT);
    }

    private void drawTrigger(Canvas c, boolean left, String label) {
        path.reset();
        if (left) {
            path.moveTo(358, 120);
            path.cubicTo(366, 97, 396, 92, 412, 102);
            path.lineTo(418, 116);
            path.lineTo(352, 124);
        } else {
            path.moveTo(622, 120);
            path.cubicTo(614, 97, 584, 92, 568, 102);
            path.lineTo(562, 116);
            path.lineTo(628, 124);
        }
        path.close();
        fill.setColor(cSelected);
        c.drawPath(path, fill);
        stroke.setColor(cAccent);
        stroke.setStrokeWidth(2f);
        c.drawPath(path, stroke);
        drawFitText(c, label, left ? 387 : 593, 112, 44, 10.5f, cAccent, true, Paint.Align.CENTER);
    }

    private void drawBumper(Canvas c, boolean left, String label) {
        path.reset();
        if (left) {
            path.moveTo(332, 143);
            path.cubicTo(340, 122, 386, 114, 422, 120);
            path.lineTo(424, 136);
            path.cubicTo(388, 132, 354, 138, 336, 151);
        } else {
            path.moveTo(648, 143);
            path.cubicTo(640, 122, 594, 114, 558, 120);
            path.lineTo(556, 136);
            path.cubicTo(592, 132, 626, 138, 644, 151);
        }
        path.close();
        fill.setColor(cBorderSoft);
        c.drawPath(path, fill);
        stroke.setColor(cSoft);
        stroke.setStrokeWidth(2f);
        c.drawPath(path, stroke);
        drawFitText(c, label, left ? 380 : 600, 133, 56, 10.5f, cText, true, Paint.Align.CENTER);
    }

    private void drawStick(Canvas c, float cx, float cy, String label) {
        fill.setColor(0xFF12110F);
        c.drawCircle(cx, cy, 22, fill);
        stroke.setColor(cSoft);
        stroke.setStrokeWidth(2f);
        c.drawCircle(cx, cy, 22, stroke);

        fill.setColor(cSelected);
        c.drawCircle(cx, cy, 13, fill);
        stroke.setColor(cAccent);
        stroke.setStrokeWidth(1.8f);
        c.drawCircle(cx, cy, 13, stroke);

        drawFitText(c, label, cx, cy + 4, 22, 10f, cText, true, Paint.Align.CENTER);
    }

    private void drawFace(Canvas c, float cx, float cy, int ringColor, String label) {
        fill.setColor(cSelected);
        c.drawCircle(cx, cy, 12, fill);
        stroke.setColor(ringColor);
        stroke.setStrokeWidth(2f);
        c.drawCircle(cx, cy, 12, stroke);
        drawFitText(c, label, cx, cy + 4, 20, 11f, ringColor, true, Paint.Align.CENTER);
    }

    private void drawBracket(Canvas c, float tipX, float spineX, float y1, float y2) {
        path.reset();
        path.moveTo(tipX, y1);
        path.lineTo(spineX, y1);
        path.lineTo(spineX, y2);
        path.lineTo(tipX, y2);
        c.drawPath(path, stroke);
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
