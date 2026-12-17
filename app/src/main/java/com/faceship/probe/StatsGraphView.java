package com.faceship.probe;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Shader;
import android.view.View;

/** Small rolling FPS graph: presented frames (cyan) vs real scene frames (orange). */
final class StatsGraphView extends View {
    private static final int N = 90;
    private final float[] presented = new float[N];
    private final float[] real = new float[N];
    private final Paint line = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint grid = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private int count;

    StatsGraphView(final Context context) {
        super(context);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeCap(Paint.Cap.ROUND);
        line.setStrokeJoin(Paint.Join.ROUND);
        line.setStrokeWidth(dp(1.8f));
        grid.setColor(0x1AFFFFFF);
        grid.setStrokeWidth(dp(1f));
    }

    private float dp(final float v) {
        return v * getResources().getDisplayMetrics().density;
    }

    void push(final float presentedFps, final float realFps) {
        if (count == N) {
            System.arraycopy(presented, 1, presented, 0, N - 1);
            System.arraycopy(real, 1, real, 0, N - 1);
            count = N - 1;
        }
        presented[count] = Math.max(0, presentedFps);
        real[count] = Math.max(0, realFps);
        count++;
        invalidate();
    }

    @Override
    protected void onDraw(final Canvas canvas) {
        final float w = getWidth();
        final float h = getHeight();
        if (w <= 0 || h <= 0) {
            return;
        }
        final float max = 144f;
        final float pad = dp(3f);
        final float usableH = h - pad * 2f;
        for (int i = 1; i <= 2; i++) {
            final float y = pad + usableH * (i / 3f);
            canvas.drawLine(0, y, w, y, grid);
        }
        if (count < 2) {
            return;
        }
        drawSeries(canvas, presented, 0xFF5FE3FF, true, w, pad, usableH, max);
        drawSeries(canvas, real, 0xFFFFB454, false, w, pad, usableH, max);
    }

    private void drawSeries(final Canvas canvas, final float[] data, final int color,
                            final boolean area, final float w, final float pad,
                            final float usableH, final float max) {
        path.reset();
        final float step = w / (N - 1);
        final int first = N - count;
        for (int i = 0; i < N; i++) {
            final float value = i < first ? 0 : data[i - first];
            final float x = i * step;
            final float y = pad + usableH * (1f - Math.min(value, max) / max);
            if (i == 0) {
                path.moveTo(x, y);
            } else {
                path.lineTo(x, y);
            }
        }
        if (area) {
            final Paint.Style old = line.getStyle();
            // stroke path already built; draw gradient fill beneath it
            path.lineTo(w, pad + usableH);
            path.lineTo(0, pad + usableH);
            path.close();
            fill.setShader(new LinearGradient(0, pad, 0, pad + usableH,
                (color & 0x00FFFFFF) | 0x55000000, 0x00000000, Shader.TileMode.CLAMP));
            canvas.drawPath(path, fill);
            path.reset();
            for (int i = 0; i < N; i++) {
                final float value = i < first ? 0 : data[i - first];
                final float x = i * step;
                final float y = pad + usableH * (1f - Math.min(value, max) / max);
                if (i == 0) {
                    path.moveTo(x, y);
                } else {
                    path.lineTo(x, y);
                }
            }
            line.setStyle(old);
        }
        line.setColor(color);
        canvas.drawPath(path, line);
    }
}
