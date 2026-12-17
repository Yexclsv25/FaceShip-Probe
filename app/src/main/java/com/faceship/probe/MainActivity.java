package com.faceship.probe;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.net.Uri;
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

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import org.json.JSONObject;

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
    private native void nativeSetFrameGenConfig(int backend, float flowScale, boolean performance,
                                                boolean fp16, String modelDir, String dllPath);
    private native void nativeSetDriver(String driverDir, String driverName, String hookDir);
    private native float[] nativeGetStats();
    private native String nativeGetInfo();

    private SurfaceView surfaceView;
    private View titleBlock;
    private LinearLayout leftCard;
    private LinearLayout rightCard;
    private TextView versionChip;
    private TextView hideButton;
    private TextView infoLine;
    private TextView backendRow;
    private TextView flowRow;
    private TextView perfRow;
    private TextView fp16Row;
    private TextView driverRow;
    private TextView statusChip;
    private TextView realValue;
    private TextView presentedValue;
    private TextView generatedValue;
    private TextView cadenceLine;
    private TextView[] segments;
    private StatsGraphView graph;
    private boolean uiHidden;
    private int multiplier = 2;
    private boolean surfaceReady;
    private Surface currentSurface;
    private int surfaceWidth;
    private int surfaceHeight;

    private static final int BACKEND_MAKO = 0;
    private static final int BACKEND_LOSSLESS = 1;
    private static final int BACKEND_BUILTIN = 2;
    private static final int REQ_PICK_DLL = 1001;
    private static final int REQ_PICK_DRIVER = 1002;
    private static final float[] FLOW_VALUES = {0.25f, 0.5f, 0.75f, 1.0f};

    private int backend = BACKEND_MAKO;
    private float flowScale = 0.5f;
    private boolean performanceMode = true;
    private boolean fp16 = true;
    private int flowIndex = 1;
    private String driverId = "system";
    private File makoModelDir;
    private File userDir;
    private File driversDir;
    private File dllFile;
    private String bundledDriverLib = "";
    private String hookDir = "";
    private SharedPreferences prefs;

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
        prefs = getSharedPreferences("faceship", MODE_PRIVATE);
        backend = prefs.getInt("backend", BACKEND_MAKO);
        flowIndex = Math.max(0, Math.min(3, prefs.getInt("flowIndex", 1)));
        flowScale = FLOW_VALUES[flowIndex];
        performanceMode = prefs.getBoolean("perf", true);
        fp16 = prefs.getBoolean("fp16", true);
        driverId = prefs.getString("driverId", "system");
        multiplier = Math.max(1, Math.min(4, prefs.getInt("multiplier", 2)));
        hookDir = getApplicationInfo().nativeLibraryDir == null
            ? "" : getApplicationInfo().nativeLibraryDir;
        userDir = new File(getFilesDir(), "user");
        driversDir = new File(getFilesDir(), "drivers");
        dllFile = new File(userDir, "Lossless.dll");
        makoModelDir = new File(new File(getFilesDir(), "mako-fg"), "model");
        prepareAssets();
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
        selectMultiplier(multiplier);
        refreshControlLabels();
        pushNativeConfig();
        pushNativeDriver();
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
        final TextView sub = text("ANDROID VULKAN 1.3 PROBE  //  BLOODFRAME FG + CUSTOM DRIVER", 8.5f,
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

        cadenceLine = text("", 9.0f, C_MUTED, Typeface.create("sans-serif", Typeface.NORMAL));
        cadenceLine.setLineSpacing(dp(1), 1f);
        final LinearLayout.LayoutParams cadenceParams = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        cadenceParams.topMargin = dp(6);
        leftCard.addView(cadenceLine, cadenceParams);

        backendRow = controlRow("BACKEND");
        backendRow.setOnClickListener(v -> cycleBackend());
        leftCard.addView(backendRow);

        final LinearLayout settingRow = new LinearLayout(this);
        settingRow.setOrientation(LinearLayout.HORIZONTAL);
        flowRow = controlRow("FLOW");
        flowRow.setOnClickListener(v -> cycleFlow());
        perfRow = controlRow("PERF");
        perfRow.setOnClickListener(v -> {
            performanceMode = !performanceMode;
            refreshControlLabels();
            pushNativeConfig();
        });
        fp16Row = controlRow("FP16");
        fp16Row.setOnClickListener(v -> {
            fp16 = !fp16;
            refreshControlLabels();
            pushNativeConfig();
        });
        settingRow.addView(flowRow, new LinearLayout.LayoutParams(0,
            ViewGroup.LayoutParams.WRAP_CONTENT, 1.25f));
        settingRow.addView(perfRow, new LinearLayout.LayoutParams(0,
            ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        settingRow.addView(fp16Row, new LinearLayout.LayoutParams(0,
            ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        leftCard.addView(settingRow);

        driverRow = controlRow("DRIVER");
        driverRow.setOnClickListener(v -> showDriverPicker());
        leftCard.addView(driverRow);

        final LinearLayout importRow = new LinearLayout(this);
        importRow.setOrientation(LinearLayout.HORIZONTAL);
        final TextView importDll = chip("IMPORT LOSSLESS.DLL", C_ORANGE);
        importDll.setBackground(clickable(solid(0x33101828, 9), solid(0xAAFFB454, 9)));
        importDll.setOnClickListener(v -> pickFile(REQ_PICK_DLL));
        final TextView importZip = chip("IMPORT DRIVER ZIP", C_CYAN);
        importZip.setBackground(clickable(solid(0x33101828, 9), solid(0xAA5FE3FF, 9)));
        importZip.setOnClickListener(v -> pickFile(REQ_PICK_DRIVER));
        final LinearLayout.LayoutParams impLp = new LinearLayout.LayoutParams(0, dp(27), 1f);
        impLp.rightMargin = dp(5);
        importRow.addView(importDll, impLp);
        importRow.addView(importZip, new LinearLayout.LayoutParams(0, dp(27), 1f));
        final LinearLayout.LayoutParams importParams = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        importParams.topMargin = dp(6);
        leftCard.addView(importRow, importParams);

        final TextView note = text(
            "Real frame generation runs through Bloodframe (MAKO-FG model, or your own "
                + "Lossless.dll) and presents AHardwareBuffer outputs. Custom drivers load "
                + "with adrenotools; if Turnip fails the app falls back to the stock driver. "
                + "No game data is included.",
            7.5f, C_MUTED, Typeface.create("sans-serif", Typeface.NORMAL));
        note.setLineSpacing(dp(1.2f), 1f);
        final LinearLayout.LayoutParams noteParams = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        noteParams.topMargin = dp(5);
        leftCard.addView(note, noteParams);

        final FrameLayout.LayoutParams leftParams = new FrameLayout.LayoutParams(
            dp(318), ViewGroup.LayoutParams.WRAP_CONTENT);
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

    private TextView controlRow(final String label) {
        final TextView view = text(label, 9.5f, C_TEXT,
            Typeface.create("sans-serif-medium", Typeface.NORMAL));
        view.setPadding(0, dp(5), 0, dp(3));
        view.setClickable(true);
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
        if (prefs != null) {
            prefs.edit().putInt("multiplier", value).apply();
        }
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

    private void prepareAssets() {
        try {
            userDir.mkdirs();
            driversDir.mkdirs();
            copyAssetTree("mako-fg", new File(getFilesDir(), "mako-fg"));
            bundledDriverLib = installDriverFromAssets("drivers/Turnip_Gen8_V39_Patched.zip",
                new File(driversDir, "bundled"));
        } catch (Throwable t) {
            android.util.Log.e("FaceShipProbe", "asset preparation failed", t);
        }
        if (!new File(new File(driversDir, "bundled"), "meta.json").isFile()) {
            bundledDriverLib = "";
        }
    }

    private void copyAssetTree(final String path, final File dest) throws IOException {
        final String[] children = getAssets().list(path);
        if (children == null || children.length == 0) {
            dest.getParentFile().mkdirs();
            try (InputStream in = getAssets().open(path);
                 FileOutputStream out = new FileOutputStream(dest)) {
                final byte[] buffer = new byte[16384];
                int n;
                while ((n = in.read(buffer)) > 0) {
                    out.write(buffer, 0, n);
                }
            }
            return;
        }
        dest.mkdirs();
        for (String child : children) {
            copyAssetTree(path + "/" + child, new File(dest, child));
        }
    }

    private String installDriverFromAssets(final String assetPath, final File dest)
            throws IOException {
        final File meta = new File(dest, "meta.json");
        if (meta.isFile()) {
            try {
                final JSONObject json = readJson(meta);
                final String lib = json.optString("libraryName", "");
                if (isSafeName(lib) && new File(dest, lib).isFile()) {
                    return lib;
                }
            } catch (Exception ignored) {
            }
        }
        try (InputStream in = getAssets().open(assetPath)) {
            return installDriverZip(in, dest);
        }
    }

    private static JSONObject readJson(final File file) throws Exception {
        try (FileInputStream in = new FileInputStream(file);
             ByteArrayOutputStream out = new ByteArrayOutputStream()) {
            final byte[] buffer = new byte[8192];
            int n;
            while ((n = in.read(buffer)) > 0) {
                out.write(buffer, 0, n);
            }
            return new JSONObject(new String(out.toByteArray(), StandardCharsets.UTF_8));
        }
    }

    private static boolean isSafeName(final String name) {
        return name != null && !name.isEmpty() && !name.contains("/") && !name.contains("\\")
            && !name.contains("..") && name.endsWith(".so");
    }

    private static void deleteTree(final File file) {
        if (file == null || !file.exists()) {
            return;
        }
        if (file.isDirectory()) {
            final File[] children = file.listFiles();
            if (children != null) {
                for (File child : children) {
                    deleteTree(child);
                }
            }
        }
        file.delete();
    }

    private static String installDriverZip(final InputStream raw, final File destDir)
            throws IOException {
        deleteTree(destDir);
        if (!destDir.mkdirs() && !destDir.isDirectory()) {
            throw new IOException("cannot create driver directory");
        }
        final String canonicalRoot = destDir.getCanonicalPath() + File.separator;
        try (ZipInputStream zip = new ZipInputStream(raw)) {
            ZipEntry entry;
            while ((entry = zip.getNextEntry()) != null) {
                final String name = entry.getName();
                if (name == null || name.isEmpty()) {
                    continue;
                }
                final File target = new File(destDir, name);
                final String canonical = target.getCanonicalPath();
                if (!canonical.startsWith(canonicalRoot)) {
                    throw new IOException("unsafe path in driver zip: " + name);
                }
                if (entry.isDirectory()) {
                    target.mkdirs();
                    continue;
                }
                final File parent = target.getParentFile();
                if (parent != null) {
                    parent.mkdirs();
                }
                try (FileOutputStream out = new FileOutputStream(target)) {
                    final byte[] buffer = new byte[32768];
                    int n;
                    while ((n = zip.read(buffer)) > 0) {
                        out.write(buffer, 0, n);
                    }
                }
            }
        }
        try {
            final JSONObject json = readJson(new File(destDir, "meta.json"));
            final String lib = json.optString("libraryName", "");
            if (!isSafeName(lib) || !new File(destDir, lib).isFile()) {
                throw new IOException("driver zip missing meta.json libraryName or .so");
            }
            final int minApi = json.optInt("minApi", 0);
            if (minApi > Build.VERSION.SDK_INT) {
                throw new IOException("driver requires Android API " + minApi);
            }
            return lib;
        } catch (IOException e) {
            deleteTree(destDir);
            throw e;
        } catch (Exception e) {
            deleteTree(destDir);
            throw new IOException("invalid driver meta.json", e);
        }
    }

    private void refreshControlLabels() {
        if (backendRow == null) {
            return;
        }
        final String[] backends = {"MAKO-FG", "LOSSLESS.DLL", "BUILT-IN"};
        backendRow.setText("BACKEND: " + backends[Math.max(0, Math.min(2, backend))] + "  \u25BE");
        flowRow.setText(String.format(Locale.ROOT, "FLOW %.2f \u25BE", flowScale));
        perfRow.setText("PERF " + (performanceMode ? "ON" : "OFF"));
        fp16Row.setText("FP16 " + (fp16 ? "ON" : "OFF"));
        final String driverName = driverLabel(driverId);
        driverRow.setText("DRIVER: " + driverName + "  \u25BE");
    }

    private void pushNativeConfig() {
        final String modelDir = makoModelDir != null ? makoModelDir.getAbsolutePath() : "";
        final String dllPath = dllFile != null ? dllFile.getAbsolutePath() : "";
        nativeSetFrameGenConfig(backend, flowScale, performanceMode, fp16, modelDir, dllPath);
    }

    private void pushNativeDriver() {
        String dir = "";
        String lib = "";
        if ("bundled".equals(driverId)) {
            dir = new File(driversDir, "bundled").getAbsolutePath();
            lib = bundledDriverLib;
        } else if (driverId.startsWith("user:")) {
            final File d = new File(driversDir, driverId.substring(5));
            try {
                final JSONObject json = readJson(new File(d, "meta.json"));
                final String candidate = json.optString("libraryName", "");
                if (isSafeName(candidate) && new File(d, candidate).isFile()) {
                    dir = d.getAbsolutePath();
                    lib = candidate;
                }
            } catch (Exception ignored) {
            }
        }
        nativeSetDriver(dir, lib, hookDir == null || hookDir.isEmpty() ? "" : hookDir);
    }

    private String driverLabel(final String id) {
        if (id == null || id.isEmpty() || "system".equals(id)) {
            return "SYSTEM";
        }
        final File dir = "bundled".equals(id) ? new File(driversDir, "bundled")
            : id.startsWith("user:") ? new File(driversDir, id.substring(5)) : null;
        if (dir != null) {
            try {
                final JSONObject json = readJson(new File(dir, "meta.json"));
                final String name = json.optString("name", "");
                if (!name.isEmpty()) {
                    return name;
                }
            } catch (Exception ignored) {
            }
        }
        return id;
    }

    private List<String[]> installedDrivers() {
        final List<String[]> list = new ArrayList<>();
        list.add(new String[]{"system", "SYSTEM (stock Vulkan driver)"});
        final File bundledDir = new File(driversDir, "bundled");
        if (!bundledDriverLib.isEmpty() && new File(bundledDir, bundledDriverLib).isFile()) {
            list.add(new String[]{"bundled", driverLabel("bundled") + " (bundled)"});
        }
        final File[] children = driversDir.listFiles();
        if (children != null) {
            for (File dir : children) {
                if (!dir.isDirectory() || !dir.getName().startsWith("user-")) {
                    continue;
                }
                try {
                    final JSONObject json = readJson(new File(dir, "meta.json"));
                    final String lib = json.optString("libraryName", "");
                    if (isSafeName(lib) && new File(dir, lib).isFile()) {
                        list.add(new String[]{"user:" + dir.getName(),
                            json.optString("name", dir.getName()) + " (imported)"});
                    }
                } catch (Exception ignored) {
                }
            }
        }
        return list;
    }

    private void showDriverPicker() {
        final List<String[]> options = installedDrivers();
        final String[] labels = new String[options.size()];
        int checked = 0;
        for (int i = 0; i < options.size(); i++) {
            labels[i] = options.get(i)[1];
            if (options.get(i)[0].equals(driverId)) {
                checked = i;
            }
        }
        new AlertDialog.Builder(this)
            .setTitle("Vulkan driver")
            .setSingleChoiceItems(labels, checked, (dialog, which) -> {
                driverId = options.get(which)[0];
                if (prefs != null) {
                    prefs.edit().putString("driverId", driverId).apply();
                }
                refreshControlLabels();
                pushNativeDriver();
                restartRenderer();
                dialog.dismiss();
            })
            .setNegativeButton("CANCEL", null)
            .show();
    }

    private void cycleBackend() {
        backend = (backend + 1) % 3;
        if (prefs != null) {
            prefs.edit().putInt("backend", backend).apply();
        }
        refreshControlLabels();
        pushNativeConfig();
    }

    private void cycleFlow() {
        flowIndex = (flowIndex + 1) % FLOW_VALUES.length;
        flowScale = FLOW_VALUES[flowIndex];
        if (prefs != null) {
            prefs.edit().putInt("flowIndex", flowIndex).apply();
        }
        refreshControlLabels();
        pushNativeConfig();
    }

    private void pickFile(final int requestCode) {
        final Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        try {
            startActivityForResult(intent, requestCode);
        } catch (Exception e) {
            android.util.Log.e("FaceShipProbe", "file picker unavailable", e);
        }
    }

    private void copyUri(final Uri uri, final File dest) throws IOException {
        dest.getParentFile().mkdirs();
        try (InputStream in = getContentResolver().openInputStream(uri);
             FileOutputStream out = new FileOutputStream(dest)) {
            if (in == null) {
                throw new IOException("cannot open selected file");
            }
            final byte[] buffer = new byte[65536];
            int n;
            while ((n = in.read(buffer)) > 0) {
                out.write(buffer, 0, n);
            }
        }
    }

    @Override
    protected void onActivityResult(final int requestCode, final int resultCode, final Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (resultCode != RESULT_OK || data == null || data.getData() == null) {
            return;
        }
        final Uri uri = data.getData();
        new Thread(() -> {
            String error = null;
            String imported = null;
            try {
                if (requestCode == REQ_PICK_DLL) {
                    copyUri(uri, dllFile);
                    imported = "Lossless.dll";
                } else if (requestCode == REQ_PICK_DRIVER) {
                    final File temp = new File(userDir, "import-driver.zip");
                    copyUri(uri, temp);
                    final File dest = new File(driversDir, "user-" + System.currentTimeMillis());
                    final String lib;
                    try (FileInputStream in = new FileInputStream(temp)) {
                        lib = installDriverZip(in, dest);
                    }
                    temp.delete();
                    if (!isSafeName(lib)) {
                        throw new IOException("unexpected driver library");
                    }
                    imported = "user:" + dest.getName();
                }
            } catch (Throwable t) {
                error = t.getMessage() == null ? t.toString() : t.getMessage();
            }
            final String finalError = error;
            final String finalImported = imported;
            runOnUiThread(() -> {
                if (finalError != null) {
                    updateInfoLineOnly("IMPORT ERROR: " + finalError);
                    return;
                }
                if (requestCode == REQ_PICK_DLL) {
                    backend = BACKEND_LOSSLESS;
                    if (prefs != null) {
                        prefs.edit().putInt("backend", backend).apply();
                    }
                    refreshControlLabels();
                    pushNativeConfig();
                    restartRenderer();
                } else if (requestCode == REQ_PICK_DRIVER && finalImported != null) {
                    driverId = finalImported;
                    if (prefs != null) {
                        prefs.edit().putString("driverId", driverId).apply();
                    }
                    refreshControlLabels();
                    pushNativeDriver();
                    restartRenderer();
                }
            });
        }, "faceship-import").start();
    }

    private void updateInfoLineOnly(final String message) {
        if (infoLine != null) {
            infoLine.setText(message);
            infoLine.setTextColor(C_RED);
        }
    }

    private void restartRenderer() {
        if (surfaceReady && currentSurface != null && currentSurface.isValid()) {
            float refresh = currentRefreshRate();
            nativeSetFrameGen(multiplier);
            nativeSetSurface(currentSurface, refresh);
        }
    }

    private float currentRefreshRate() {
        float refresh = 60f;
        try {
            refresh = getWindowManager().getDefaultDisplay().getRefreshRate();
        } catch (final Exception ignored) {
        }
        if (refresh < 30f || refresh > 165f) {
            refresh = 60f;
        }
        return refresh;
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
            } else if (info.contains("Vulkan 1.3") || info.contains("Vulkan 1.4")) {
                versionChip.setText("VULKAN 1.3+ ACTIVE");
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
        currentSurface = holder.getSurface();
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
        currentSurface = holder.getSurface();
        surfaceReady = true;
        pushNativeConfig();
        pushNativeDriver();
        nativeSetFrameGen(multiplier);
        nativeSetSurface(currentSurface, currentRefreshRate());
    }

    @Override
    public void surfaceDestroyed(final SurfaceHolder holder) {
        surfaceReady = false;
        currentSurface = null;
        nativeStop();
    }
}
