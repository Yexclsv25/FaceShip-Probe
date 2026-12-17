package com.faceship.probe;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.Locale;

public final class MainActivity extends Activity implements SurfaceHolder.Callback {
    static {
        System.loadLibrary("faceship_probe");
    }

    private static final int C_BG = 0xCC080C17;
    private static final int C_LINE = 0x26FFFFFF;
    private static final int C_TEXT = 0xFFF4F7FD;
    private static final int C_MUTED = 0xFF8E99B3;
    private static final int C_CYAN = 0xFF5FE3FF;
    private static final int C_ORANGE = 0xFFFFB454;
    private static final int C_GREEN = 0xFF67F59B;
    private static final int C_RED = 0xFFFF6B6B;
    private static final int C_VIOLET = 0xFF8D7BFF;

    private native void nativeSetSurface(Surface surface, float refreshRate);
    private native void nativeStop();
    private native void nativeSetPaused(boolean paused);
    private native void nativeSetFrameGen(int multiplier);
    private native float[] nativeGetStats();
    private native String nativeGetInfo();

    private SurfaceView surfaceView;
    private View titleBlock;
    private LinearLayout leftCard;
    private LinearLayout rightCard;
    private TextView versionChip;
    private TextView hideButton;
    private TextView infoLine;
    private TextView realValue;
    private TextView presentedValue;
    private TextView generatedValue;
    private TextView cadenceLine;
    private TextView[] segments;
    private StatsGraphView graph;
    private boolean uiHidden;
    private int multiplier = 2;
    private boolean surfaceReady;
    private int surfaceWidth;
    private int surfaceHeight;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable poll = new Runnable() {
        @Override
        public void run() {
            updateStats();
            handler.postDelayed(this, 120L);
        }
    };

    @Override
    protected void onCreate(final Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (Build.VERSION.SDK_INT >= 28) {
            final WindowManager.LayoutParams attrs = getWindow().getAttributes();
            attrs.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(attrs);
        }

        final FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        surfaceView = new SurfaceView(this);
        surfaceView.getHolder().addCallback(this);
        root.addView(surfaceView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        final FrameLayout overlay = buildOverlay();
        root.addView(overlay, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        overlay.setOnApplyWindowInsetsListener((view, insets) -> {
            int l = 0, t = 0, r = 0, b = 0;
            if (Build.VERSION.SDK_INT >= 30) {
                final android.graphics.Insets i = insets.getInsets(
                    WindowInsets.Type.displayCutout() | WindowInsets.Type.systemBars());
                l = i.left; t = i.top; r = i.right; b = i.bottom;
            } else if (Build.VERSION.SDK_INT >= 28 && insets.getDisplayCutout() != null) {
                final android.view.DisplayCutout cut = insets.getDisplayCutout();
                l = cut.getSafeInsetLeft(); t = cut.getSafeInsetTop();
                r = cut.getSafeInsetRight(); b = cut.getSafeInsetBottom();
            }
            view.setPadding(l + dp(18), t + dp(10), r + dp(18), b + dp(10));
            return insets;
        });

        setContentView(root);
        hideSystemUi();
        selectMultiplier(2);
        handler.post(poll);
    }

    private void hideSystemUi() {
        final View decor = getWindow().getDecorView();
        decor.setSystemUiVisibility(
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
    }

    @Override
    public void onWindowFocusChanged(final boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            hideSystemUi();
        }
    }

    // ---------------------------------------------------------------- layout

    private FrameLayout buildOverlay() {
        final FrameLayout overlay = new FrameLayout(this);

        // Top bar.
        final LinearLayout top = new LinearLayout(this);
        top.setOrientation(LinearLayout.HORIZONTAL);
        top.setGravity(Gravity.TOP);

        final LinearLayout titles = new LinearLayout(this);
        titles.setOrientation(LinearLayout.VERTICAL);
        final TextView face = text("FACESHIP", 23f, C_TEXT, Typeface.create(
            "sans-serif-condensed", Typeface.BOLD));
        face.setLetterSpacing(0.16f);
        titles.addView(face);
        final TextView sub = text("ANDROID VULKAN 1.3 PROBE  //  MOTION FRAME GENERATION", 8.5f,
            C_CYAN, Typeface.create("sans-serif-medium", Typeface.NORMAL));
        sub.setLetterSpacing(0.22f);
        titles.addView(sub);
        titleBlock = titles;
        top.addView(titles, new LinearLayout.LayoutParams(0,
            ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        versionChip = chip("VULKAN PROBING", C_MUTED);
        final LinearLayout.LayoutParams chipParams = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(5 + 22));
        chipParams.rightMargin = dp(8);
        top.addView(versionChip, chipParams);

        hideButton = chip("HIDE UI", C_TEXT);
        hideButton.setBackground(clickable(solid(0x66101828, 14), solid(0xCC5FE3FF, 14)));
        hideButton.setOnClickListener(v -> toggleUi());
        top.addView(hideButton, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(27)));

        final FrameLayout.LayoutParams topParams = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        topParams.gravity = Gravity.TOP;
        overlay.addView(top, topParams);

        // Left card: frame generation controls.
        leftCard = card();
        final TextView leftTitle = heading("FRAME GENERATION");
        leftCard.addView(leftTitle);

        final TextView leftTag = text("NATIVE VULKAN MOTION REPROJECTION", 8f, C_ORANGE,
            Typeface.create("sans-serif-medium", Typeface.NORMAL));
        leftTag.setLetterSpacing(0.18f);
        leftTag.setPadding(0, dp(4), 0, dp(8));
        leftCard.addView(leftTag);

        final LinearLayout segRow = new LinearLayout(this);
        segRow.setOrientation(LinearLayout.HORIZONTAL);
        final String[] labels = {"OFF", "2×", "3×", "4×"};
        final int[] values = {1, 2, 3, 4};
        segments = new TextView[4];
        final GradientDrawable track = solid(0xFF060912, 10);
        for (int i = 0; i < 4; i++) {
            final int value = values[i];
            final TextView seg = text(labels[i], 11f, C_MUTED, Typeface.create(
                "sans-serif-medium", Typeface.NORMAL));
            seg.setGravity(Gravity.CENTER);
            seg.setClickable(true);
            seg.setOnClickListener(v -> selectMultiplier(value));
            segments[i] = seg;
            final LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, dp(34), 1f);
            p.rightMargin = i < 3 ? dp(4) : 0;
            segRow.addView(seg, p);
        }
        leftCard.addView(segRow);

        cadenceLine = text("", 9.5f, C_MUTED, Typeface.create("sans-serif", Typeface.NORMAL));
        cadenceLine.setLineSpacing(dp(1), 1f);
        final LinearLayout.LayoutParams cadenceParams = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        cadenceParams.topMargin = dp(8);
        leftCard.addView(cadenceLine, cadenceParams);

        final TextView note = text(
            "lossless.dll is a Windows-only library, so it cannot load on Android. "
                + "This probe does the equivalent on the GPU: object motion vectors are "
                + "rendered to a second target and intermediate frames are synthesised "
                + "between two real frames. Stock Honor 400 driver — a custom Vulkan "
                + "driver (Turnip) needs root and is not available here.",
            8.5f, C_MUTED, Typeface.create("sans-serif", Typeface.NORMAL));
        note.setLineSpacing(dp(1.5f), 1f);
        final LinearLayout.LayoutParams noteParams = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        noteParams.topMargin = dp(8);
        leftCard.addView(note, noteParams);

        final FrameLayout.LayoutParams leftParams = new FrameLayout.LayoutParams(
            dp(292), ViewGroup.LayoutParams.WRAP_CONTENT);
        leftParams.gravity = Gravity.BOTTOM | Gravity.START;
        leftParams.bottomMargin = dp(2);
        overlay.addView(leftCard, leftParams);

        // Right card: live stats.
        rightCard = card();
        rightCard.addView(heading("TELEMETRY"));

        final LinearLayout numbers = new LinearLayout(this);
        numbers.setOrientation(LinearLayout.HORIZONTAL);
        final LinearLayout.LayoutParams numParams = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        numParams.topMargin = dp(8);
        rightCard.addView(numbers, numParams);
        realValue = stat(numbers, "REAL", C_ORANGE);
        presentedValue = stat(numbers, "PRESENTED", C_CYAN);
        generatedValue = stat(numbers, "GENERATED", C_GREEN);

        graph = new StatsGraphView(this);
        final LinearLayout.LayoutParams graphParams = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(54));
        graphParams.topMargin = dp(8);
        rightCard.addView(graph, graphParams);

        infoLine = text("Waiting for Vulkan surface…", 8f, C_MUTED,
            Typeface.create("monospace", Typeface.NORMAL));
        infoLine.setLineSpacing(dp(1), 1f);
        final LinearLayout.LayoutParams infoParams = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        infoParams.topMargin = dp(6);
        rightCard.addView(infoLine, infoParams);

        final FrameLayout.LayoutParams rightParams = new FrameLayout.LayoutParams(
            dp(292), ViewGroup.LayoutParams.WRAP_CONTENT);
        rightParams.gravity = Gravity.BOTTOM | Gravity.END;
        rightParams.bottomMargin = dp(2);
        overlay.addView(rightCard, rightParams);

        return overlay;
    }

    private TextView stat(final LinearLayout parent, final String label, final int color) {
        final LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        final TextView value = text("0.0", 21f, color, Typeface.create(
            "sans-serif-condensed", Typeface.BOLD));
        value.setIncludeFontPadding(false);
        final TextView cap = text(label, 7.5f, C_MUTED, Typeface.create(
            "sans-serif-medium", Typeface.NORMAL));
        cap.setLetterSpacing(0.16f);
        col.addView(value);
        col.addView(cap);
        parent.addView(col, new LinearLayout.LayoutParams(0,
            ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return value;
    }

    private LinearLayout card() {
        final LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        final GradientDrawable bg = solid(C_BG, 16);
        bg.setStroke(dp(1), C_LINE);
        card.setBackground(bg);
        card.setPadding(dp(14), dp(12), dp(14), dp(12));
        return card;
    }

    private TextView chip(final String value, final int color) {
        final TextView view = text(value, 8.5f, color, Typeface.create(
            "sans-serif-medium", Typeface.NORMAL));
        view.setLetterSpacing(0.14f);
        view.setGravity(Gravity.CENTER);
        view.setPadding(dp(10), 0, dp(10), 0);
        view.setBackground(solid(0x66101828, 14));
        return view;
    }

    private TextView heading(final String value) {
        final TextView view = text(value, 10.5f, C_TEXT, Typeface.create(
            "sans-serif-medium", Typeface.NORMAL));
        view.setLetterSpacing(0.18f);
        return view;
    }

    private TextView text(final String value, final float sizeSp, final int color,
                          final Typeface typeface) {
        final TextView view = new TextView(this);
        view.setText(value);
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, sizeSp);
        view.setTextColor(color);
        view.setTypeface(typeface);
        view.setIncludeFontPadding(false);
        return view;
    }

    private GradientDrawable solid(final int color, final float radiusDp) {
        final GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(radiusDp));
        return d;
    }

    private StateListDrawable clickable(final GradientDrawable normal,
                                        final GradientDrawable pressed) {
        final StateListDrawable states = new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_pressed}, pressed);
        states.addState(new int[0], normal);
        return states;
    }

    private int dp(final float value) {
        return Math.round(TypedValue.applyDimension(
            TypedValue.COMPLEX_UNIT_DIP, value, getResources().getDisplayMetrics()));
    }

    // -------------------------------------------------------------- behaviour

    private void selectMultiplier(final int value) {
        multiplier = value;
        nativeSetFrameGen(value);
        final int[] values = {1, 2, 3, 4};
        for (int i = 0; i < segments.length; i++) {
            final boolean on = values[i] == value;
            segments[i].setTextColor(on ? 0xFF06101A : C_MUTED);
            segments[i].setBackground(on ? solid(C_CYAN, 9) : solid(0x00000000, 9));
        }
        if (value <= 1) {
            cadenceLine.setText("Native cadence — every presented frame is a real render.");
        } else {
            cadenceLine.setText("×" + value + " cadence — " + (value - 1)
                + " GPU-generated frame(s) between each pair of real frames.");
        }
    }

    private void toggleUi() {
        uiHidden = !uiHidden;
        titleBlock.setVisibility(uiHidden ? View.INVISIBLE : View.VISIBLE);
        leftCard.setVisibility(uiHidden ? View.INVISIBLE : View.VISIBLE);
        rightCard.setVisibility(uiHidden ? View.INVISIBLE : View.VISIBLE);
        versionChip.setVisibility(uiHidden ? View.INVISIBLE : View.VISIBLE);
        hideButton.setText(uiHidden ? "SHOW UI" : "HIDE UI");
    }

    private void updateStats() {
        final float[] stats = nativeGetStats();
        if (stats != null && stats.length >= 3) {
            realValue.setText(String.format(Locale.ROOT, "%.1f", stats[0]));
            presentedValue.setText(String.format(Locale.ROOT, "%.1f", stats[1]));
            generatedValue.setText(String.format(Locale.ROOT, "%.0f%%", stats[2]));
            graph.push(stats[1], stats[0]);
        }
        final String info = nativeGetInfo();
        if (info != null) {
            infoLine.setText(info);
            final boolean error = info.startsWith("ERROR") || info.contains("\nERROR");
            infoLine.setTextColor(error ? C_RED : C_MUTED);
            if (error) {
                versionChip.setText("VULKAN ERROR");
                versionChip.setTextColor(C_RED);
            } else if (info.contains("Vulkan 1.3")) {
                versionChip.setText("VULKAN 1.3 ACTIVE");
                versionChip.setTextColor(C_GREEN);
            } else if (info.contains("Vulkan 1.")) {
                versionChip.setText("VULKAN <1.3");
                versionChip.setTextColor(C_ORANGE);
            } else {
                versionChip.setText("VULKAN PROBING");
                versionChip.setTextColor(C_MUTED);
            }
        }
    }

    // --------------------------------------------------------------- surface

    @Override
    protected void onResume() {
        super.onResume();
        hideSystemUi();
        nativeSetPaused(false);
    }

    @Override
    protected void onPause() {
        nativeSetPaused(true);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        handler.removeCallbacks(poll);
        surfaceReady = false;
        nativeStop();
        super.onDestroy();
    }

    @Override
    public void surfaceCreated(final SurfaceHolder holder) {
        final android.graphics.Rect frame = holder.getSurfaceFrame();
        surfaceWidth = frame != null ? frame.width() : 0;
        surfaceHeight = frame != null ? frame.height() : 0;
        startRender(holder);
    }

    @Override
    public void surfaceChanged(final SurfaceHolder holder, final int format,
                               final int width, final int height) {
        if (!surfaceReady || (width > 0 && height > 0
                && (width != surfaceWidth || height != surfaceHeight))) {
            surfaceWidth = width;
            surfaceHeight = height;
            startRender(holder);
        }
    }

    private void startRender(final SurfaceHolder holder) {
        float refresh = 60f;
        try {
            refresh = getWindowManager().getDefaultDisplay().getRefreshRate();
        } catch (final Exception ignored) {
        }
        if (refresh < 30f || refresh > 165f) {
            refresh = 60f;
        }
        surfaceReady = true;
        nativeSetFrameGen(multiplier);
        nativeSetSurface(holder.getSurface(), refresh);
    }

    @Override
    public void surfaceDestroyed(final SurfaceHolder holder) {
        surfaceReady = false;
        nativeStop();
    }
}
