package org.opengothic.app;

import android.content.Context;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewParent;
import android.view.ViewTreeObserver;
import android.widget.Button;
import android.widget.LinearLayout;

import androidx.appcompat.app.AlertDialog;

import org.opengothic.launcher.R;

/** An alert dialog whose focusable views show the launcher's focus ring, so it can be used with a gamepad. */
final class FocusDialog extends AlertDialog.Builder {
    FocusDialog(Context context) {
        super(context);
    }

    @Override
    public AlertDialog create() {
        final AlertDialog dialog = super.create();
        if (dialog.getWindow() == null) return dialog;
        // The content exists only once the dialog lays out; rows a dialog rebuilds later add their rings themselves
        final View decor = dialog.getWindow().getDecorView();
        decor.getViewTreeObserver().addOnPreDrawListener(new ViewTreeObserver.OnPreDrawListener() {
            @Override
            public boolean onPreDraw() {
                decor.getViewTreeObserver().removeOnPreDrawListener(this);
                LauncherActivity.addFocusRings(decor, true);
                // A list of choices draws its own grey selection bar; the ring matches the rest of the launcher
                if (dialog.getListView() != null) {
                    dialog.getListView().setSelector(R.drawable.og_list_selector);
                    dialog.getListView().setDrawSelectorOnTop(true);
                }
                return !layoutButtons(dialog);
            }
        });
        return dialog;
    }

    /** Split the primary action (left) from Cancel/Not now (right) so thumbs do not hit the wrong button. */
    private static boolean layoutButtons(AlertDialog dialog) {
        Button positive = dialog.getButton(AlertDialog.BUTTON_POSITIVE);
        Button negative = dialog.getButton(AlertDialog.BUTTON_NEGATIVE);
        Button neutral = dialog.getButton(AlertDialog.BUTTON_NEUTRAL);
        Button any = positive != null ? positive : negative != null ? negative : neutral;
        if (any == null) return false;
        ViewParent parent = any.getParent();
        if (!(parent instanceof LinearLayout)) return false;
        LinearLayout bar = (LinearLayout) parent;
        float dp = bar.getResources().getDisplayMetrics().density;
        int padH = Math.round(16 * dp);
        int padTop = Math.round(10 * dp);
        int padBottom = Math.round(14 * dp);
        int buttonHeight = 0;
        for (Button b : new Button[]{positive, negative, neutral}) {
            if (b != null && b.getVisibility() == View.VISIBLE) {
                buttonHeight = Math.max(buttonHeight, b.getMeasuredHeight());
            }
        }
        int minHeight = buttonHeight > 0 ? buttonHeight + padTop + padBottom : 0;
        boolean changed = bar.getPaddingLeft() != padH || bar.getPaddingTop() != padTop
                || bar.getPaddingBottom() != padBottom || bar.getMinimumHeight() < minHeight;
        bar.setPadding(padH, padTop, padH, padBottom);
        if (minHeight > 0 && bar.getMinimumHeight() < minHeight) {
            // AlertDialogLayout reserves buttonPanel height from this minimum before shrinking scrollable content
            bar.setMinimumHeight(minHeight);
        }
        if (bar.getOrientation() != LinearLayout.HORIZONTAL) return changed;

        boolean hasPos = positive != null && positive.getVisibility() == View.VISIBLE;
        boolean hasNeg = negative != null && negative.getVisibility() == View.VISIBLE;
        boolean hasNeu = neutral != null && neutral.getVisibility() == View.VISIBLE;
        if (!hasPos || !hasNeg) return changed;

        // AppCompat places its flex spacer before the negative button; moving positive first puts it on the left
        if (bar.indexOfChild(positive) != 0) {
            bar.removeView(positive);
            bar.addView(positive, 0);
            changed = true;
        }
        // Keep a minimum gap between buttons even in narrow dialogs or three-button bars
        int gap = Math.round(12 * dp);
        if (hasNeu) changed |= ensureMarginStart(neutral, gap);
        changed |= ensureMarginStart(negative, gap);
        return changed;
    }

    private static boolean ensureMarginStart(View view, int margin) {
        ViewGroup.LayoutParams lp = view.getLayoutParams();
        if (!(lp instanceof ViewGroup.MarginLayoutParams)) return false;
        ViewGroup.MarginLayoutParams mlp = (ViewGroup.MarginLayoutParams) lp;
        if (mlp.getMarginStart() >= margin) return false;
        mlp.setMarginStart(margin);
        view.setLayoutParams(mlp);
        return true;
    }
}
