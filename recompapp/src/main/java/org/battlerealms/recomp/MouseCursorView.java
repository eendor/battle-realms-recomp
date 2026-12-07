package org.battlerealms.recomp;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.view.View;

/**
 * A pointer arrow drawn where the connected mouse is. It is hidden unless a
 * mouse is connected and has moved over the game surface, and it does not
 * intercept touches.
 */
final class MouseCursorView extends View {
    private static final float SIZE_DP = 20f;
    private final Path arrow = new Path();
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint edge = new Paint(Paint.ANTI_ALIAS_FLAG);
    private float x, y;
    private boolean shown;

    MouseCursorView(Context context) {
        super(context);
        setClickable(false);
        setFocusable(false);
        float s = SIZE_DP * context.getResources().getDisplayMetrics().density;
        // Classic arrow tip at (x, y), pointing up and left.
        arrow.moveTo(0, 0);
        arrow.lineTo(0, s);
        arrow.lineTo(s * 0.28f, s * 0.74f);
        arrow.lineTo(s * 0.5f, s * 1.0f);
        arrow.lineTo(s * 0.68f, s * 0.92f);
        arrow.lineTo(s * 0.5f, s * 0.66f);
        arrow.lineTo(s * 0.78f, s * 0.66f);
        arrow.close();
        fill.setColor(Color.WHITE);
        fill.setStyle(Paint.Style.FILL);
        edge.setColor(Color.BLACK);
        edge.setStyle(Paint.Style.STROKE);
        edge.setStrokeWidth(Math.max(1f, s / 14f));
    }

    void moveTo(float px, float py) {
        x = px;
        y = py;
        if (!shown) {
            shown = true;
            setVisibility(VISIBLE);
        }
        invalidate();
    }

    void hide() {
        if (shown) {
            shown = false;
            setVisibility(GONE);
        }
    }

    @Override
    protected void onDraw(Canvas canvas) {
        int save = canvas.save();
        canvas.translate(x, y);
        canvas.drawPath(arrow, fill);
        canvas.drawPath(arrow, edge);
        canvas.restoreToCount(save);
    }
}
