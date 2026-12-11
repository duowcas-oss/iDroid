// SPDX-License-Identifier: GPL-3.0-or-later
package dev.matepanel.compat;

import android.graphics.Canvas;
import android.graphics.Paint;

/** Two offset panel outlines form the independent build's launcher and boot mark. */
final class BootAnimation {
    static final float INTRO = 0.7f;
    static final float WIDTH = 200, TOP = -105, BOTTOM = 105;

    private final Paint pen = new Paint(Paint.ANTI_ALIAS_FLAG);

    void draw(Canvas canvas, float cx, float cy, float unit, float t) {
        float progress = Math.min(1f, Math.max(0f, t / INTRO));
        canvas.save();
        canvas.translate(cx, cy);
        canvas.scale(unit, unit);
        pen.setStyle(Paint.Style.STROKE);
        pen.setStrokeWidth(13);
        pen.setColor(0xff52c7d2);
        pen.setAlpha(Math.round(255 * progress));
        canvas.drawRoundRect(-90, -96, 48, 62, 19, 19, pen);
        pen.setColor(0xffe7f8fa);
        pen.setAlpha(Math.round(255 * progress));
        float offset = 14 * (1 - progress);
        canvas.drawRoundRect(-48 + offset, -62, 90 + offset, 96, 19, 19, pen);
        canvas.restore();
    }
}
