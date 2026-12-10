package org.battlerealms.recomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Bundle;
import android.os.SystemClock;
import android.provider.Settings;
import android.text.InputType;
import android.util.Log;
import android.view.Gravity;
import android.hardware.input.InputManager;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.RoundedCorner;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.window.OnBackInvokedDispatcher;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Loads the statically recompiled Battle Realms image and runs it.
 *
 * <p>Supports two packaging modes:
 * <ul>
 *   <li><b>Launcher mode</b> (default for public releases): a lightweight ~89 MB
 *       APK with zero game files inside. On first launch it automatically
 *       downloads the game data archive from configured mirrors (with resume
 *       and failover), extracts it into app-private storage, deletes the
 *       temporary archive to save space, and launches straight into the game.
 *   <li><b>Bundled mode</b> (local full builds): extracts bundled game assets
 *       from {@code assets/game/} once into app-private storage.
 * </ul>
 */
public final class BootActivity extends Activity implements SurfaceHolder.Callback {
    private static final String TAG = "recomp";
    private static final String GUEST_EXE = "Battle_Realms_F.exe";
    private static final String WORKBOOK = "Battle Realms.xlsx";
    private static final String STEAM_DLL = "steam_api.dll";
    private static final String GAME_ASSETS = "assets/game/";
    private static final String RUNTIME_ASSETS = "assets/runtime/";
    private static final String GITHUB_LATEST_RELEASE_API =
        "https://api.github.com/repos/eendor/battle-realms-recomp/releases/latest";

    private static final String[] REQUIRED_DIRS = {
        "Interface", "Levels", "Models", "Sound", "Terrain", "Textures", "Scripts"
    };

    private static volatile String sessionReport;
    private static volatile boolean filesReady;
    private static volatile boolean firstBoot;
    private static boolean guestStarted;

    static {
        System.loadLibrary("recompjni");
    }

    private static final int KEY_CHAR = 1;
    private static final int KEY_BACKSPACE = 2;
    private static final int KEY_DELETE = 3;
    private static final int KEY_ENTER = 4;
    private static final int KEY_GROUP_TAP = 5;
    private static final int KEY_GROUP_HOLD = 6;
    private static final int KEY_HOTKEY = 7;

    private static native void nativeSetSurface(Surface surface);
    private static native void nativeSetActive(boolean active);
    private static native void nativeSetTouchLayout(int left, int top, int right, int bottom,
                                                    float density);
    private static native void nativeTouch(int action, int count, float x, float y,
                                           float x2, float y2, long timeMs);
    private static native void nativeMouse(float x, float y, int buttons, float wheel, int meta, long timeMs);
    private static native void nativeMouseLeave();
    private static native void nativeHardwareKey(int dik, boolean down, long timeMs);
    private static native void nativeResetHardwareInput();
    private static native void nativeBack();
    private static native void nativeKey(int kind, int ch);
    private static native int nativeTextInputSerial();
    private static native boolean nativeHasGuestFrame();
    private static native void nativeSetFpsLimit(int fps);
    private static native int nativeGetLiveFpsX10();
    private static native void nativeConfigureGraphics(int provider, String libs, String cache);
    private static native void nativeSetRenderScale(int percent);
    private static native void nativeSetStretchToFill(boolean stretch);
    private static native void nativeSetGlesBar(boolean enabled);
    private static native void nativeSetOrderMods(int mods);
    private static native void nativeSetMapRotation(boolean enabled);
    private static native int nativeGetHudState();
    private static native String nativeBoot(String exePath, String installDir, String runtimeDir, String modPack,
                                              boolean profileBoot, boolean auditDraws,
                                              boolean traceTouch);

    private TextView output;
    private TextView loadingLabel;
    private FrameLayout loading;
    private FrameLayout launcherHub;
    private TextView hubInfo;
    private TextView hubDiagSummary;
    private Button hubPlayButton;
    private Button hubFolderButton;
    private ShortcutHudOverlay hudOverlay;
    private boolean pendingOpenFolderBrowser;
    private FrameLayout downloader;
    private TextView dlTitle;
    private TextView dlStatus;
    private TextView dlDetail;
    private ProgressBar dlProgress;
    private Button retryButton;
    private Button secondaryButton;
    private ScrollView status;
    private SurfaceView gameSurface;
    private TextInputSink textInputSink;
    private MouseCursorView mouseCursor;
    private InputManager.InputDeviceListener mouseListener;
    private int lastTextSerial;
    private int gameMouseButtons;
    private final android.util.SparseBooleanArray inputDevices = new android.util.SparseBooleanArray();
    private final int[] surfaceLocation = new int[2];
    private boolean touchingSurface;
    private boolean surfaceReady;
    private boolean resumed;
    private boolean exitAfterDestroy;
    private TextView fpsCounter;

    private final Runnable updateFpsCounter = new Runnable() {
        @Override
        public void run() {
            if (fpsCounter == null) return;
            boolean show = resumed && DisplaySettingsActivity.fpsCounterEnabled(BootActivity.this)
                && sessionReport == null && nativeHasGuestFrame();
            if (show) {
                int x10 = nativeGetLiveFpsX10();
                fpsCounter.setText(String.format(java.util.Locale.US, "%d.%d FPS", x10 / 10, x10 % 10));
            }
            fpsCounter.setVisibility(show ? View.VISIBLE : View.GONE);
            fpsCounter.removeCallbacks(this);
            if (resumed && DisplaySettingsActivity.fpsCounterEnabled(BootActivity.this))
                fpsCounter.postDelayed(this, 500);
        }
    };
    private boolean bundledApk;
    private boolean launcherHudEnabled;
    private boolean readyToBoot;
    private volatile boolean downloadActive;
    private volatile boolean updateActive;
    private volatile boolean pendingInstallUpdate;
    private volatile boolean downloadCancelled;
    private String pendingUpdateTag;
    private String pendingUpdateUrl;
    private String pendingUpdateFallbackUrl;
    private WifiManager.MulticastLock lanLock;

    private final Runnable refreshStatus = new Runnable() {
        @Override
        public void run() {
            String report = sessionReport;
            if (report != null) {
                if (report.contains("detail: ExitProcess(0)")) {
                    // Quit from the game menu. Kill the process only once the
                    // activity is destroyed: exiting while it is still in the
                    // task makes Android restart the game.
                    if (!exitAfterDestroy) {
                        exitAfterDestroy = true;
                        finishAndRemoveTask();
                        // Backup in case onDestroy never arrives. The task is
                        // already removed, so Android has nothing to restart.
                        new android.os.Handler(android.os.Looper.getMainLooper()).postDelayed(
                            () -> android.os.Process.killProcess(android.os.Process.myPid()), 3000);
                    }
                    return;
                }
                if (hudOverlay != null) hudOverlay.updateState(0);
                hideSoftKeyboard();
                loading.setVisibility(View.GONE);
                if (launcherHub != null) launcherHub.setVisibility(View.GONE);
                downloader.setVisibility(View.GONE);
                output.setText(report);
                status.setVisibility(View.VISIBLE);
                return;
            }
            if (nativeHasGuestFrame()) {
                loading.setVisibility(View.GONE);
                if (launcherHub != null) launcherHub.setVisibility(View.GONE);
                if (!updateActive) {
                    downloader.setVisibility(View.GONE);
                    syncSoftKeyboard();
                }
                if (hudOverlay != null) {
                    hudOverlay.updateState(updateActive ? 0 : nativeGetHudState());
                }
            } else {
                if (hudOverlay != null) hudOverlay.updateState(0);
                if (readyToBoot && filesReady) {
                    String target = firstBoot
                        ? "Loading Battle Realms…\nFirst launch may take a moment"
                        : "Loading Battle Realms…";
                    if (!target.equals(loadingLabel.getText().toString())) {
                        loadingLabel.setText(target);
                    }
                }
            }
            status.postDelayed(this, 100);
        }
    };

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);

        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        applyDisplayMode();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            getWindow().setDecorFitsSystemWindows(false);
        }

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        SurfaceView surface = gameSurface = new SurfaceView(this);
        surface.getHolder().addCallback(this);
        surface.setOnTouchListener(this::onSurfaceTouch);
        surface.setOnHoverListener((v, e) -> onSurfaceMouse(e, e.getX(), e.getY()));
        surface.setOnGenericMotionListener((v, e) -> onSurfaceMouse(e, e.getX(), e.getY()));
        root.addView(surface, new FrameLayout.LayoutParams(-1, -1));
        // Pointer arrow for a connected mouse only. Hidden until a mouse moves,
        // and it never takes touches, so finger input reaches the surface.
        mouseCursor = new MouseCursorView(this);
        mouseCursor.setVisibility(View.GONE);
        root.addView(mouseCursor, new FrameLayout.LayoutParams(mouseCursor.extent(), mouseCursor.extent()));
        // The game draws its own arrow; Android still supplies one over launcher controls.
        android.view.PointerIcon hidden = android.view.PointerIcon.getSystemIcon(this, android.view.PointerIcon.TYPE_NULL);
        surface.setPointerIcon(hidden);
        mouseCursor.setPointerIcon(hidden);
        mouseListener = new InputManager.InputDeviceListener() {
            @Override public void onInputDeviceAdded(int deviceId) { }
            @Override public void onInputDeviceChanged(int deviceId) { }
            @Override public void onInputDeviceRemoved(int deviceId) {
                if (inputDevices.get(deviceId)) resetHardwareInput();
            }
        };
        getSystemService(InputManager.class).registerInputDeviceListener(mouseListener, null);
        // Optional FPS counter (#23), top centre so it clears the group bar and HUD.
        fpsCounter = new TextView(this);
        fpsCounter.setTextColor(Color.WHITE);
        fpsCounter.setTextSize(12f);
        fpsCounter.setTypeface(Typeface.MONOSPACE);
        fpsCounter.setBackgroundColor(0x80000000);
        fpsCounter.setPadding(12, 4, 12, 4);
        fpsCounter.setVisibility(View.GONE);
        root.addView(fpsCounter, new FrameLayout.LayoutParams(-2, -2,
            android.view.Gravity.TOP | android.view.Gravity.CENTER_HORIZONTAL));
        textInputSink = new TextInputSink(this);
        root.addView(textInputSink, new FrameLayout.LayoutParams(1, 1));
        launcherHudEnabled = isLauncherHudEnabled();
        if (launcherHudEnabled) {
            hudOverlay = new ShortcutHudOverlay(this, root, new ShortcutHudOverlay.Actions() {
                @Override public void onGroupTap(int slot) { nativeKey(KEY_GROUP_TAP, slot); }
                @Override public void onGroupHold(int slot) { nativeKey(KEY_GROUP_HOLD, slot); }
                @Override public void onHotkey(int hotkeyId) { nativeKey(KEY_HOTKEY, hotkeyId); }
                @Override public void onOrderModsChanged(int mods) { nativeSetOrderMods(mods); }
                @Override public void onMapRotationChanged(boolean enabled) { nativeSetMapRotation(enabled); }
                @Override public void onDisplaySettings() { showDisplaySettings(); }
                @Override public void onFpsSettingsChanged() { applyFpsSettings(); }
            });
        }
        addLoadingScreen(root);
        if (launcherHudEnabled) {
            addLauncherHubScreen(root);
        }
        addDownloaderScreen(root);

        output = new TextView(this);
        output.setTextColor(Color.WHITE);
        output.setTextSize(13f);
        output.setTypeface(Typeface.MONOSPACE);
        status = new ScrollView(this);
        status.setBackgroundColor(Color.BLACK);
        status.setVisibility(View.GONE);
        LinearLayout reportPanel = new LinearLayout(this);
        reportPanel.setOrientation(LinearLayout.VERTICAL);
        reportPanel.addView(output);
        Button recovery = makeStyledButton(getString(R.string.recomp_display_settings), 0xFF2A2A34, Color.WHITE);
        recovery.setOnClickListener(v -> showDisplaySettings());
        reportPanel.addView(recovery, new LinearLayout.LayoutParams(-2, -2));
        status.addView(reportPanel);
        root.addView(status, new FrameLayout.LayoutParams(-1, -1));
        applySafeInsets(root);
        setContentView(root);
        hideSystemBars();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::handleBack);
        }

        bundledApk = hasBundledGameAssets(this);
        applySavedSettings();
        cleanupOldUpdateApk();
        initStartupMode();
        checkForAppUpdateAsync();
    }

    private static final String PREFS_SETTINGS = "recomp-settings";
    private static final String PREF_LOCAL_DIR = "local_game_dir";

    private boolean isLauncherHudEnabled() {
        int id = getResources().getIdentifier("enable_launcher_hud", "bool", getPackageName());
        return id != 0 && getResources().getBoolean(id);
    }

    private File getSavedLocalDir() {
        String p = getSharedPreferences(PREFS_SETTINGS, MODE_PRIVATE).getString(PREF_LOCAL_DIR, "");
        if (p == null || p.trim().isEmpty()) return null;
        return new File(p.trim());
    }

    private void setSavedLocalDir(File dir) {
        getSharedPreferences(PREFS_SETTINGS, MODE_PRIVATE)
            .edit().putString(PREF_LOCAL_DIR, dir != null ? dir.getAbsolutePath() : "").apply();
    }

    private File resolveReadyGameDir() {
        File local = getSavedLocalDir();
        if (local != null && LocalFolderBrowser.isValidFolderQuick(local)) {
            return local;
        }
        File priv = new File(getFilesDir(), "game");
        if (validateGameDir(priv) == null) return priv;
        return null;
    }

    private void applySavedSettings() {
        applyFpsSettings();
        if (!guestStarted) nativeSetRenderScale(DisplaySettingsActivity.renderScale(this));
        nativeSetGlesBar(false);
        nativeSetMapRotation(ShortcutHudOverlay.loadMapRotationEnabled(this));
    }

    private void applyDisplayMode() {
        boolean stretch = DisplaySettingsActivity.stretchEnabled(this);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            WindowManager.LayoutParams layout = getWindow().getAttributes();
            int cutoutMode = stretch && Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
                ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            if (layout.layoutInDisplayCutoutMode != cutoutMode) {
                layout.layoutInDisplayCutoutMode = cutoutMode;
                getWindow().setAttributes(layout);
            }
        }
        nativeSetStretchToFill(stretch);
    }

    private void applyFpsSettings() {
        nativeSetFpsLimit(getIntent().getIntExtra("fps_limit", DisplaySettingsActivity.fpsLimit(this)));
        if (fpsCounter != null) updateFpsCounter.run();
    }

    private void showDisplaySettings() {
        startActivity(new Intent(this, DisplaySettingsActivity.class));
    }

    private void openLocalFolderPicker() {
        File saved = getSavedLocalDir();
        File priv = new File(getFilesDir(), "game");
        boolean hasAutoData = validateGameDir(priv) == null;
        if (saved != null && hasAutoData) {
            new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("Game Data Source")
                .setItems(new String[] {
                    "Browse for Another Local Folder",
                    "Switch Back to Auto-Downloaded Data"
                }, (d, which) -> {
                    if (which == 0) {
                        launchFolderBrowserNow(saved);
                    } else {
                        setSavedLocalDir(null);
                        refreshHubSummary();
                    }
                })
                .setNegativeButton("Cancel", null)
                .show();
            return;
        }
        launchFolderBrowserNow(saved);
    }

    private void launchFolderBrowserNow(File startDir) {
        if (!LocalFolderBrowser.hasStoragePermission(this)) {
            pendingOpenFolderBrowser = true;
        }
        LocalFolderBrowser.open(this, startDir, !getConfiguredMirrors().isEmpty(),
            new LocalFolderBrowser.Callback() {
                @Override
                public void onFolderSelected(File dir) {
                    setSavedLocalDir(dir);
                    if (launcherHudEnabled) {
                        refreshHubSummary();
                    } else {
                        launchFromHub();
                    }
                }

                @Override
                public void onRequestDownloadFallback() {
                    setSavedLocalDir(null);
                    startDataDownloadFromHub();
                }
            });
    }

    private void startDataDownloadFromHub() {
        readyToBoot = false;
        loading.setVisibility(View.GONE);
        if (launcherHub != null) launcherHub.setVisibility(View.GONE);
        downloader.setVisibility(View.VISIBLE);
        List<String> mirrors = getConfiguredMirrors();
        if (!mirrors.isEmpty()) {
            startDownload(mirrors);
        } else {
            dlTitle.setText("Game Data Download Unavailable");
            dlStatus.setText("No download mirror is configured in this build.");
            dlDetail.setText("Use Local Folder to load your Battle Realms: Zen Edition 1.60.1 (DX9) files.");
            dlProgress.setIndeterminate(false);
            dlProgress.setProgress(0);
            retryButton.setVisibility(View.GONE);
            secondaryButton.setText("📁 Use Local Folder");
            secondaryButton.setVisibility(View.VISIBLE);
        }
    }

    private void onPlayClicked() {
        if (bundledApk) {
            launchFromHub();
            return;
        }
        File ready = resolveReadyGameDir();
        if (ready != null) {
            if (ready.equals(getSavedLocalDir())) {
                String err = LocalFolderBrowser.validateFolder(ready);
                if (err != null) {
                    new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                        .setTitle("Local Folder Error")
                        .setMessage(err)
                        .setPositiveButton("Pick Folder", (d, w) -> launchFolderBrowserNow(ready.getParentFile()))
                        .setNeutralButton("Auto-Download 1.60.1", (d, w) -> {
                            setSavedLocalDir(null);
                            startDataDownloadFromHub();
                        })
                        .setNegativeButton("Close", null)
                        .show();
                    return;
                }
            }
            launchFromHub();
            return;
        }
        startDataDownloadFromHub();
    }

    private void launchFromHub() {
        applySavedSettings();
        readyToBoot = true;
        if (launcherHub != null) launcherHub.setVisibility(View.GONE);
        downloader.setVisibility(View.GONE);
        loading.setVisibility(View.VISIBLE);
        maybeStartGuest();
    }

    private void showLauncherHub() {
        if (!launcherHudEnabled || launcherHub == null) {
            initStartupMode();
            return;
        }
        readyToBoot = false;
        loading.setVisibility(View.GONE);
        downloader.setVisibility(View.GONE);
        launcherHub.setVisibility(View.VISIBLE);
        refreshHubSummary();
    }

    private void refreshHubSummary() {
        if (hubInfo != null) {
            hubInfo.setText("Battle Realms: Zen Edition 1.60.1 (DX9) · v" + currentVersionName(this));
        }
        File local = getSavedLocalDir();
        boolean localOk = local != null && LocalFolderBrowser.isValidFolderQuick(local);
        File priv = new File(getFilesDir(), "game");
        boolean privOk = bundledApk || validateGameDir(priv) == null;
        if (hubPlayButton != null) {
            hubPlayButton.setText((localOk || privOk) ? "▶ Play Battle Realms" : "⬇ Download & Play");
        }
        if (hubFolderButton != null) {
            hubFolderButton.setText(localOk ? "📁 Local Folder ✓" : "📁 Local Folder");
        }
        if (hubDiagSummary != null) {
            StringBuilder sb = new StringBuilder();
            if (localOk) {
                String path = local.getAbsolutePath().replace("/storage/emulated/0", "Internal Storage");
                sb.append("Data Source: Local Folder (").append(path).append(")");
            } else if (privOk) {
                sb.append("Data Source: ").append(bundledApk ? "Bundled APK" : "Auto-Downloaded (Ready)");
            } else {
                sb.append("Game data not installed — tap Download & Play or pick a Local 1.60.1 Folder (pasa-pasa).");
            }
            String raw = readDiagnosticsFile(this);
            if (!raw.isEmpty()) {
                String avgFps = extractDiagLine(raw, "Recent Avg FPS:");
                String worst = extractDiagLine(raw, "Recent Worst Frame:");
                String wb = extractDiagLine(raw, "workbook.cache:");
                String gpu = extractDiagLine(raw, "GPU Renderer:");
                String stop = extractDiagLine(raw, "Stop Reason:");
                sb.append("\n");
                if (!gpu.isEmpty()) sb.append(gpu);
                if (!avgFps.isEmpty()) sb.append(sb.length() > 0 ? " · " : "").append(avgFps).append(" FPS");
                if (!worst.isEmpty()) sb.append(" (worst ").append(worst).append(")");
                if (!wb.isEmpty()) sb.append("\nworkbook.cache: ").append(wb);
                String freezes = extractDiagLine(raw, "Freezes (no frame for 5 s): ");
                if (!freezes.isEmpty() && !freezes.equals("none")) sb.append("\nFreezes: ").append(freezes);
                if (!stop.isEmpty() && !stop.contains("ExitProcess(0)") && !stop.equalsIgnoreCase("none")) {
                    sb.append("\nLast stop: ").append(stop);
                }
            }
            hubDiagSummary.setText(sb.toString());
        }
    }

    private static String extractDiagLine(String text, String prefix) {
        for (String line : text.split("\n")) {
            if (line.startsWith(prefix)) return line.substring(prefix.length()).trim();
        }
        return "";
    }

    private static String readDiagnosticsFile(Context context) {
        File f = new File(context.getFilesDir(), "runtime/diagnostics.txt");
        File bundled = new File(context.getFilesDir(), "game/diagnostics.txt");
        if (bundled.lastModified() > f.lastModified()) f = bundled;
        if (!f.isFile()) return "";
        try (InputStream in = new java.io.FileInputStream(f)) {
            byte[] buf = new byte[(int) Math.min(f.length(), 16384)];
            int n = in.read(buf);
            return n > 0 ? new String(buf, 0, n, "UTF-8") : "";
        } catch (IOException e) {
            return "";
        }
    }

    // How Android says the previous run of the app ended (API 30+): a crash,
    // a low-memory kill or "not responding" leaves no runtime report of its own.
    private static String previousExit(Context context) {
        if (Build.VERSION.SDK_INT < 30) return "unknown (needs Android 11)";
        try {
            android.app.ActivityManager am =
                    (android.app.ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE);
            java.util.List<android.app.ApplicationExitInfo> exits =
                    am.getHistoricalProcessExitReasons(null, 0, 1);
            if (exits == null || exits.isEmpty()) return "none recorded";
            android.app.ApplicationExitInfo e = exits.get(0);
            String reason;
            switch (e.getReason()) {
                case android.app.ApplicationExitInfo.REASON_EXIT_SELF: reason = "app closed itself"; break;
                case android.app.ApplicationExitInfo.REASON_SIGNALED: reason = "killed by signal " + e.getStatus(); break;
                case android.app.ApplicationExitInfo.REASON_LOW_MEMORY: reason = "killed: device low on memory"; break;
                case android.app.ApplicationExitInfo.REASON_CRASH: reason = "crashed (Java)"; break;
                case android.app.ApplicationExitInfo.REASON_CRASH_NATIVE: reason = "crashed (native)"; break;
                case android.app.ApplicationExitInfo.REASON_ANR: reason = "not responding (ANR)"; break;
                case android.app.ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE: reason = "killed: excessive resource use"; break;
                case android.app.ApplicationExitInfo.REASON_USER_REQUESTED: reason = "closed by user (force stop / swipe)"; break;
                case android.app.ApplicationExitInfo.REASON_USER_STOPPED: reason = "stopped by user"; break;
                case android.app.ApplicationExitInfo.REASON_DEPENDENCY_DIED: reason = "dependency died"; break;
                case android.app.ApplicationExitInfo.REASON_OTHER: reason = "killed by system"; break;
                case android.app.ApplicationExitInfo.REASON_PERMISSION_CHANGE: reason = "permission changed"; break;
                case android.app.ApplicationExitInfo.REASON_INITIALIZATION_FAILURE: reason = "failed to start"; break;
                default: reason = "reason " + e.getReason(); break;
            }
            StringBuilder sb = new StringBuilder(reason);
            String description = e.getDescription();
            if (description != null && !description.isEmpty()) sb.append(" (").append(description).append(')');
            sb.append(", ").append(android.text.format.DateFormat.format("yyyy-MM-dd HH:mm", e.getTimestamp()));
            if (e.getPss() > 0) sb.append(", memory ").append(e.getPss() >> 10).append(" MiB");
            return sb.toString();
        } catch (RuntimeException ex) {
            return "unavailable";
        }
    }

    private static String buildFullDiagnosticsReport(Context context) {
        StringBuilder sb = new StringBuilder();
        sb.append("App Version: ").append(currentVersionName(context)).append('\n');
        sb.append("Game: Battle Realms: Zen Edition 1.60.1 (x86 / DX9)\n");
        sb.append("Session data: ").append(ModManagerActivity.activeLabel()).append('\n');
        sb.append("Device: ").append(Build.MANUFACTURER).append(" ").append(Build.MODEL)
          .append(" (Android ").append(Build.VERSION.RELEASE).append(", API ").append(Build.VERSION.SDK_INT).append(")\n");
        sb.append("Previous app exit: ").append(previousExit(context)).append("\n\n");
        String runtimeDiag = readDiagnosticsFile(context);
        if (!runtimeDiag.isEmpty()) {
            sb.append(runtimeDiag);
        } else {
            sb.append("No runtime metrics recorded yet (launch a session first).\n");
        }
        if (sessionReport != null && !sessionReport.isEmpty()) {
            sb.append("\n--- Last Session Report ---\n").append(sessionReport);
        }
        return sb.toString();
    }

    static void showDiagnostics(Activity activity, Runnable onClose) {
        final String report = buildFullDiagnosticsReport(activity);
        ScrollView scroll = new ScrollView(activity);
        TextView tv = new TextView(activity);
        tv.setText(report);
        tv.setTextColor(0xFFDDDDDD);
        tv.setTextSize(11f);
        tv.setTypeface(Typeface.MONOSPACE);
        int padding = Math.round(16 * activity.getResources().getDisplayMetrics().density);
        tv.setPadding(padding, padding, padding, padding);
        scroll.addView(tv);

        new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Diagnostics Report")
            .setView(scroll)
            .setPositiveButton("Share / Copy", (d, w) -> {
                Intent share = new Intent(Intent.ACTION_SEND);
                share.setType("text/plain");
                share.putExtra(Intent.EXTRA_SUBJECT, "Battle Realms Android Recomp Diagnostics");
                share.putExtra(Intent.EXTRA_TEXT, report);
                activity.startActivity(Intent.createChooser(share, "Share Diagnostics"));
            })
            .setOnDismissListener(d -> { if (onClose != null && !activity.isFinishing()) onClose.run(); })
            .setNegativeButton("Close", null)
            .show();
    }

    private void initStartupMode() {
        boolean forceDownloader = getIntent().getBooleanExtra("downloader", false);
        if (forceDownloader || (!bundledApk && resolveReadyGameDir() == null)) {
            startDataDownloadFromHub();
        } else if (!launcherHudEnabled || getIntent().getBooleanExtra("auto_play", false)) {
            launchFromHub();
        } else {
            showLauncherHub();
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == LocalFolderBrowser.REQ_STORAGE_PERMISSION && pendingOpenFolderBrowser) {
            pendingOpenFolderBrowser = false;
            if (LocalFolderBrowser.hasStoragePermission(this)) {
                launchFolderBrowserNow(getSavedLocalDir());
            }
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == LocalFolderBrowser.REQ_STORAGE_PERMISSION && pendingOpenFolderBrowser) {
            pendingOpenFolderBrowser = false;
            if (LocalFolderBrowser.hasStoragePermission(this)) {
                launchFolderBrowserNow(getSavedLocalDir());
            }
        }
    }

    private void handleBack() {
        if (updateActive) {
            downloadCancelled = true;
            dismissAppUpdateUi();
            return;
        }
        if (sessionReport != null || !readyToBoot) {
            downloadCancelled = true;
            finish();
        } else if (nativeHasGuestFrame()) {
            nativeBack();
        }
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        handleBack();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (gameInputReady()) {
            int action = event.getAction();
            boolean editing = nativeTextInputSerial() != 0;
            int dik = HardwareKeys.isHardware(event) ? HardwareKeys.directInputCode(event.getKeyCode()) : 0;
            if (dik != 0) inputDevices.put(event.getDeviceId(), true);
            // Always let a held game key go, even if a text box opened since its press.
            if (dik != 0 && action == KeyEvent.ACTION_UP)
                nativeHardwareKey(dik, false, event.getEventTime());
            if (editing && forwardKeyEvent(event)) return true;
            if (dik != 0 && (action == KeyEvent.ACTION_DOWN || action == KeyEvent.ACTION_UP)) {
                if (action == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0)
                    nativeHardwareKey(dik, true, event.getEventTime());
                return true;
            }
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    protected void onDestroy() {
        if (mouseListener != null)
            getSystemService(InputManager.class).unregisterInputDeviceListener(mouseListener);
        mouseListener = null;
        super.onDestroy();
        // The guest has already returned from ExitProcess and cannot run again
        // in this process.
        if (exitAfterDestroy) android.os.Process.killProcess(android.os.Process.myPid());
    }

    private boolean gameInputReady() {
        return resumed && surfaceReady && readyToBoot && !updateActive
            && sessionReport == null && hasWindowFocus() && nativeHasGuestFrame();
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        // Button release and drag motion belong to the surface if that is where
        // the press started, even when the pointer is now over the Android HUD.
        if (gameMouseButtons != 0 && gameSurface != null && MouseCursorView.isMouse(event)) {
            gameSurface.getLocationOnScreen(surfaceLocation);
            if (onSurfaceMouse(event, event.getRawX() - surfaceLocation[0], event.getRawY() - surfaceLocation[1]))
                return true;
        }
        return super.dispatchGenericMotionEvent(event);
    }

    private boolean onSurfaceMouse(MotionEvent event, float x, float y) {
        if (!MouseCursorView.isMouse(event)) return false;
        if (touchingSurface) return true;
        inputDevices.put(event.getDeviceId(), true);
        // Show the pointer on any mouse motion, even before the game is ready.
        if (mouseCursor != null) {
            int shown = event.getActionMasked();
            if (shown == MotionEvent.ACTION_HOVER_EXIT || shown == MotionEvent.ACTION_CANCEL)
                mouseCursor.hide();
            else
                mouseCursor.moveTo(x, y);
        }
        if (!gameInputReady()) return false;
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_CANCEL || action == MotionEvent.ACTION_HOVER_EXIT) {
            if (action == MotionEvent.ACTION_CANCEL || gameMouseButtons == 0) {
                gameMouseButtons = 0;
                nativeMouseLeave();
            }
            return true;
        }
        if (action != MotionEvent.ACTION_DOWN && action != MotionEvent.ACTION_UP
                && action != MotionEvent.ACTION_MOVE && action != MotionEvent.ACTION_HOVER_ENTER
                && action != MotionEvent.ACTION_HOVER_MOVE && action != MotionEvent.ACTION_SCROLL
                && action != MotionEvent.ACTION_BUTTON_PRESS && action != MotionEvent.ACTION_BUTTON_RELEASE)
            return false;

        final int supported = MotionEvent.BUTTON_PRIMARY | MotionEvent.BUTTON_SECONDARY
            | MotionEvent.BUTTON_TERTIARY;
        int buttons = event.getButtonState() & supported;
        // Some touchpads send a primary touch stream with no Android button bits.
        if (buttons == 0 && action == MotionEvent.ACTION_DOWN) buttons = MotionEvent.BUTTON_PRIMARY;
        if (buttons == 0 && action == MotionEvent.ACTION_MOVE) buttons = gameMouseButtons & MotionEvent.BUTTON_PRIMARY;
        if (action == MotionEvent.ACTION_BUTTON_PRESS) buttons |= event.getActionButton() & supported;
        if (action == MotionEvent.ACTION_BUTTON_RELEASE) buttons &= ~event.getActionButton();
        gameMouseButtons = buttons;
        float wheel = action == MotionEvent.ACTION_SCROLL
            ? event.getAxisValue(MotionEvent.AXIS_VSCROLL) : 0;
        nativeMouse(x, y, buttons, wheel, KeyEvent.normalizeMetaState(event.getMetaState()), event.getEventTime());
        return true;
    }

    private void resetHardwareInput() {
        gameMouseButtons = 0;
        touchingSurface = false;
        inputDevices.clear();
        if (mouseCursor != null) mouseCursor.hide();
        nativeResetHardwareInput();
    }

    private void syncSoftKeyboard() {
        int serial = nativeTextInputSerial();
        if (serial == 0) {
            if (lastTextSerial != 0) {
                lastTextSerial = 0;
                hideSoftKeyboard();
            }
        } else if (serial != lastTextSerial) {
            lastTextSerial = serial;
            showSoftKeyboard();
        }
    }

    private void showSoftKeyboard() {
        if (textInputSink == null) return;
        textInputSink.requestFocus();
        InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null) {
            imm.showSoftInput(textInputSink, InputMethodManager.SHOW_IMPLICIT);
        }
    }

    private void hideSoftKeyboard() {
        if (textInputSink == null) return;
        InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null) {
            imm.hideSoftInputFromWindow(textInputSink.getWindowToken(), 0);
        }
        textInputSink.clearFocus();
        hideSystemBars();
    }

    private boolean forwardKeyEvent(KeyEvent event) {
        int code = event.getKeyCode();
        if (code == KeyEvent.KEYCODE_BACK) return false;
        if (event.getAction() == KeyEvent.ACTION_MULTIPLE && event.getCharacters() != null) {
            sendChars(event.getCharacters());
            return true;
        }
        if (event.getAction() != KeyEvent.ACTION_DOWN) {
            return code == KeyEvent.KEYCODE_DEL
                || code == KeyEvent.KEYCODE_FORWARD_DEL
                || code == KeyEvent.KEYCODE_ENTER
                || code == KeyEvent.KEYCODE_NUMPAD_ENTER;
        }
        if (code == KeyEvent.KEYCODE_DEL) {
            nativeKey(KEY_BACKSPACE, 0);
            return true;
        }
        if (code == KeyEvent.KEYCODE_FORWARD_DEL) {
            nativeKey(KEY_DELETE, 0);
            return true;
        }
        if (code == KeyEvent.KEYCODE_ENTER || code == KeyEvent.KEYCODE_NUMPAD_ENTER) {
            nativeKey(KEY_ENTER, 0);
            hideSoftKeyboard();
            return true;
        }
        int unicode = event.getUnicodeChar();
        if (unicode >= 32 && unicode < 0x10000) {
            nativeKey(KEY_CHAR, unicode);
            return true;
        }
        return false;
    }

    private void sendChars(CharSequence text) {
        if (text == null) return;
        for (int i = 0; i < text.length(); ++i) {
            char c = text.charAt(i);
            if (c == '\n' || c == '\r') {
                nativeKey(KEY_ENTER, 0);
                hideSoftKeyboard();
            } else if (c >= 32) {
                nativeKey(KEY_CHAR, c);
            }
        }
    }

    private final class TextInputSink extends View {
        TextInputSink(Context context) {
            super(context);
            setFocusable(true);
            setFocusableInTouchMode(true);
        }

        @Override
        public boolean onCheckIsTextEditor() {
            return true;
        }

        @Override
        public InputConnection onCreateInputConnection(EditorInfo outAttrs) {
            outAttrs.inputType = InputType.TYPE_CLASS_TEXT
                | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
            outAttrs.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI
                | EditorInfo.IME_ACTION_DONE;
            return new BaseInputConnection(this, false) {
                private int composingLen;

                private void clearComposing() {
                    for (int i = 0; i < composingLen; ++i) {
                        nativeKey(KEY_BACKSPACE, 0);
                    }
                    composingLen = 0;
                }

                @Override
                public boolean commitText(CharSequence text, int newCursorPosition) {
                    clearComposing();
                    sendChars(text);
                    return true;
                }

                @Override
                public boolean setComposingText(CharSequence text, int newCursorPosition) {
                    clearComposing();
                    if (text != null) {
                        sendChars(text);
                        composingLen = text.length();
                    }
                    return true;
                }

                @Override
                public boolean finishComposingText() {
                    composingLen = 0;
                    return true;
                }

                @Override
                public boolean deleteSurroundingText(int beforeLength, int afterLength) {
                    clearComposing();
                    for (int i = 0; i < beforeLength; ++i) {
                        nativeKey(KEY_BACKSPACE, 0);
                    }
                    for (int i = 0; i < afterLength; ++i) {
                        nativeKey(KEY_DELETE, 0);
                    }
                    return true;
                }

                @Override
                public boolean sendKeyEvent(KeyEvent event) {
                    if (forwardKeyEvent(event)) return true;
                    return super.sendKeyEvent(event);
                }

                @Override
                public boolean performEditorAction(int editorAction) {
                    composingLen = 0;
                    hideSoftKeyboard();
                    return true;
                }
            };
        }
    }

    private int dp(int amount) {
        return Math.round(amount * getResources().getDisplayMetrics().density);
    }

    private Button makeStyledButton(String text, int bgColor, int textColor) {
        Button button = new Button(this);
        button.setText(text);
        button.setAllCaps(false);
        button.setTextColor(textColor);
        button.setTextSize(14f);
        button.setTypeface(Typeface.DEFAULT_BOLD);
        button.setPadding(dp(20), dp(10), dp(20), dp(10));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(bgColor);
        bg.setCornerRadius(dp(8));
        bg.setStroke(dp(1), 0x44FFFFFF);
        button.setBackground(bg);
        return button;
    }

    private void addLoadingScreen(FrameLayout root) {
        loading = new FrameLayout(this);
        loading.setBackgroundColor(Color.BLACK);
        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setGravity(Gravity.CENTER_HORIZONTAL);
        loading.addView(content, new FrameLayout.LayoutParams(-2, -2, Gravity.CENTER));

        int logo = getResources().getIdentifier("br_logo", "drawable", getPackageName());
        if (logo != 0) {
            ImageView image = new ImageView(this);
            image.setImageResource(logo);
            image.setScaleType(ImageView.ScaleType.FIT_CENTER);
            int width = Math.min(340, getResources().getConfiguration().screenWidthDp - 48);
            content.addView(image, new LinearLayout.LayoutParams(dp(Math.max(120, width)), dp(112)));
        }
        ProgressBar spinner = new ProgressBar(this);
        LinearLayout.LayoutParams progress = new LinearLayout.LayoutParams(dp(26), dp(26));
        progress.topMargin = dp(10);
        content.addView(spinner, progress);
        loadingLabel = new TextView(this);
        loadingLabel.setTextColor(Color.WHITE);
        loadingLabel.setGravity(Gravity.CENTER);
        loadingLabel.setText(filesReady ? "Loading Battle Realms…"
            : "Preparing game files…\nFirst launch may take a moment");
        loadingLabel.setPadding(0, dp(8), 0, 0);
        content.addView(loadingLabel);
        Button displayButton = makeStyledButton(getString(R.string.recomp_display_settings),
                0xFF2A2A34, 0xFFFFFFFF);
        displayButton.setOnClickListener(v -> showDisplaySettings());
        LinearLayout.LayoutParams displayLp = new LinearLayout.LayoutParams(-2, -2);
        displayLp.topMargin = dp(12);
        content.addView(displayButton, displayLp);
        root.addView(loading, new FrameLayout.LayoutParams(-1, -1));
    }

    private void addLauncherHubScreen(FrameLayout root) {
        launcherHub = new FrameLayout(this);
        launcherHub.setBackgroundColor(Color.BLACK);
        launcherHub.setVisibility(View.GONE);

        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setGravity(Gravity.CENTER);
        content.setPadding(dp(24), dp(16), dp(24), dp(16));

        int logo = getResources().getIdentifier("br_logo", "drawable", getPackageName());
        if (logo != 0) {
            ImageView image = new ImageView(this);
            image.setImageResource(logo);
            image.setScaleType(ImageView.ScaleType.FIT_CENTER);
            int width = Math.min(300, getResources().getConfiguration().screenWidthDp - 48);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(Math.max(120, width)), dp(90));
            lp.bottomMargin = dp(8);
            content.addView(image, lp);
        }

        hubInfo = new TextView(this);
        hubInfo.setTextColor(0xFFD9B26F);
        hubInfo.setTextSize(13f);
        hubInfo.setTypeface(Typeface.DEFAULT_BOLD);
        hubInfo.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams infoLp = new LinearLayout.LayoutParams(-2, -2);
        infoLp.bottomMargin = dp(8);
        content.addView(hubInfo, infoLp);

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(14), dp(10), dp(14), dp(10));
        GradientDrawable cardBg = new GradientDrawable();
        cardBg.setColor(0xFF17171D);
        cardBg.setCornerRadius(dp(8));
        cardBg.setStroke(dp(1), 0xFF33333E);
        card.setBackground(cardBg);

        hubDiagSummary = new TextView(this);
        hubDiagSummary.setTextColor(0xFFC8C8D0);
        hubDiagSummary.setTextSize(12f);
        hubDiagSummary.setGravity(Gravity.CENTER);
        card.addView(hubDiagSummary);
        Button mods = makeStyledButton(getString(R.string.recomp_import_mod), 0xFF2A2A34, 0xFFFFFFFF);
        mods.setOnClickListener(v -> ModManagerActivity.openImport(this));
        card.addView(mods, new LinearLayout.LayoutParams(-2, -2));

        android.util.DisplayMetrics dm = getResources().getDisplayMetrics();
        int landscapeW = Math.max(dm.widthPixels, dm.heightPixels);
        int cardW = Math.min(dp(580), landscapeW - dp(64));
        LinearLayout.LayoutParams cardLp = new LinearLayout.LayoutParams(Math.max(dp(280), cardW), -2);
        cardLp.bottomMargin = dp(14);
        content.addView(card, cardLp);

        LinearLayout buttons = new LinearLayout(this);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.setGravity(Gravity.CENTER);

        hubPlayButton = makeStyledButton("▶ Play Battle Realms", 0xFFB8862D, 0xFF101010);
        hubPlayButton.setPadding(dp(16), dp(9), dp(16), dp(9));
        hubPlayButton.setSingleLine(true);
        hubPlayButton.setMinWidth(0);
        hubPlayButton.setMinimumWidth(0);
        hubPlayButton.setOnClickListener(v -> onPlayClicked());
        LinearLayout.LayoutParams b1 = new LinearLayout.LayoutParams(-2, -2);
        b1.rightMargin = dp(8);
        buttons.addView(hubPlayButton, b1);

        hubFolderButton = makeStyledButton("📁 Local Folder", 0xFF2A2A34, 0xFFFFFFFF);
        hubFolderButton.setPadding(dp(14), dp(9), dp(14), dp(9));
        hubFolderButton.setSingleLine(true);
        hubFolderButton.setMinWidth(0);
        hubFolderButton.setMinimumWidth(0);
        hubFolderButton.setOnClickListener(v -> openLocalFolderPicker());
        LinearLayout.LayoutParams b2 = new LinearLayout.LayoutParams(-2, -2);
        b2.rightMargin = dp(8);
        buttons.addView(hubFolderButton, b2);

        Button diagBtn = makeStyledButton("📊 Diagnostics", 0xFF2B4C7E, 0xFFFFFFFF);
        diagBtn.setPadding(dp(14), dp(9), dp(14), dp(9));
        diagBtn.setSingleLine(true);
        diagBtn.setMinWidth(0);
        diagBtn.setMinimumWidth(0);
        diagBtn.setOnClickListener(v -> showDiagnostics(this, null));
        LinearLayout.LayoutParams b3 = new LinearLayout.LayoutParams(-2, -2);
        b3.rightMargin = dp(8);
        buttons.addView(diagBtn, b3);

        Button hudBtn = makeStyledButton("⚙ HUD", 0xFF2A2A34, 0xFFE8C67A);
        hudBtn.setPadding(dp(14), dp(9), dp(14), dp(9));
        hudBtn.setSingleLine(true);
        hudBtn.setMinWidth(0);
        hudBtn.setMinimumWidth(0);
        hudBtn.setOnClickListener(v -> {
            if (hudOverlay != null) hudOverlay.showCustomizeDialog();
        });
        buttons.addView(hudBtn, new LinearLayout.LayoutParams(-2, -2));

        content.addView(buttons, new LinearLayout.LayoutParams(-1, -2));
        ScrollView hubScroll = new ScrollView(this);
        hubScroll.setFillViewport(true);
        hubScroll.addView(content);
        launcherHub.addView(hubScroll, new FrameLayout.LayoutParams(-1, -1));
        root.addView(launcherHub, new FrameLayout.LayoutParams(-1, -1));
    }

    private void addDownloaderScreen(FrameLayout root) {
        downloader = new FrameLayout(this);
        downloader.setBackgroundColor(Color.BLACK);
        downloader.setVisibility(View.GONE);

        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setGravity(Gravity.CENTER_HORIZONTAL);
        content.setPadding(dp(28), dp(20), dp(28), dp(20));

        int logo = getResources().getIdentifier("br_logo", "drawable", getPackageName());
        if (logo != 0) {
            ImageView image = new ImageView(this);
            image.setImageResource(logo);
            image.setScaleType(ImageView.ScaleType.FIT_CENTER);
            int width = Math.min(300, getResources().getConfiguration().screenWidthDp - 80);
            content.addView(image, new LinearLayout.LayoutParams(dp(Math.max(120, width)), dp(96)));
        }

        dlTitle = new TextView(this);
        dlTitle.setText("Downloading Battle Realms Data");
        dlTitle.setTextColor(0xFFD9B26F);
        dlTitle.setTextSize(16f);
        dlTitle.setTypeface(Typeface.DEFAULT_BOLD);
        dlTitle.setGravity(Gravity.CENTER);
        dlTitle.setPadding(0, dp(8), 0, dp(4));
        content.addView(dlTitle);

        dlStatus = new TextView(this);
        dlStatus.setText("Connecting to server…");
        dlStatus.setTextColor(0xFFFFFFFF);
        dlStatus.setTextSize(14f);
        dlStatus.setGravity(Gravity.CENTER);
        content.addView(dlStatus);

        dlProgress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        dlProgress.setMax(1000);
        dlProgress.setIndeterminate(true);
        LinearLayout.LayoutParams barLp = new LinearLayout.LayoutParams(dp(440), dp(14));
        barLp.topMargin = dp(12);
        barLp.bottomMargin = dp(8);
        content.addView(dlProgress, barLp);

        dlDetail = new TextView(this);
        dlDetail.setText("One-time download. Temporary archive is removed automatically after install.");
        dlDetail.setTextColor(0xFFAAAAAA);
        dlDetail.setTextSize(12f);
        dlDetail.setGravity(Gravity.CENTER);
        content.addView(dlDetail);

        LinearLayout buttons = new LinearLayout(this);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams btnRowLp = new LinearLayout.LayoutParams(-2, -2);
        btnRowLp.topMargin = dp(14);

        retryButton = makeStyledButton("Retry Download", 0xFFB8862D, 0xFF101010);
        retryButton.setVisibility(View.GONE);
        retryButton.setOnClickListener(v -> {
            if (updateActive && pendingUpdateUrl != null) {
                File apk = new File(getCacheDir(), UpdateApkProvider.APK_NAME);
                if (apk.isFile() && hasZipMagic(apk) && "Install Update".equals(retryButton.getText().toString())) {
                    installDownloadedUpdate();
                } else {
                    startAppUpdateDownload(pendingUpdateTag, pendingUpdateUrl, pendingUpdateFallbackUrl);
                }
            } else {
                startDownload(getConfiguredMirrors());
            }
        });
        LinearLayout.LayoutParams b1 = new LinearLayout.LayoutParams(-2, -2);
        b1.rightMargin = dp(10);
        buttons.addView(retryButton, b1);

        secondaryButton = makeStyledButton("Continue Playing", 0xFF32323A, 0xFFFFFFFF);
        secondaryButton.setVisibility(View.GONE);
        secondaryButton.setOnClickListener(v -> {
            if (updateActive) {
                dismissAppUpdateUi();
            } else {
                downloadCancelled = true;
                openLocalFolderPicker();
            }
        });
        buttons.addView(secondaryButton, new LinearLayout.LayoutParams(-2, -2));

        content.addView(buttons, btnRowLp);
        downloader.addView(content, new FrameLayout.LayoutParams(-2, -2, Gravity.CENTER));
        root.addView(downloader, new FrameLayout.LayoutParams(-1, -1));
    }

    private List<String> getConfiguredMirrors() {
        List<String> list = new ArrayList<>();
        String extraUrl = getIntent().getStringExtra("pack_url");
        if (extraUrl != null && !extraUrl.trim().isEmpty()) {
            list.add(extraUrl.trim());
        }
        int resId = getResources().getIdentifier("data_pack_urls", "string", getPackageName());
        if (resId != 0) {
            String raw = getString(resId);
            if (raw != null && !raw.trim().isEmpty()) {
                for (String part : raw.split("\\|")) {
                    String trimmed = part.trim();
                    if (!trimmed.isEmpty() && !list.contains(trimmed)) {
                        list.add(trimmed);
                    }
                }
            }
        }
        return list;
    }

    private void updateDlUi(String title, String statusText, String detail,
                            boolean indeterminate, int progressPermille, boolean showRetry) {
        runOnUiThread(() -> {
            if (title != null) dlTitle.setText(title);
            if (statusText != null) dlStatus.setText(statusText);
            if (detail != null) dlDetail.setText(detail);
            dlProgress.setIndeterminate(indeterminate);
            if (!indeterminate && progressPermille >= 0) {
                dlProgress.setProgress(Math.max(0, Math.min(1000, progressPermille)));
            }
            if (!updateActive) {
                retryButton.setText("Retry Download");
                if (!launcherHudEnabled) {
                    secondaryButton.setText("📁 Use Local Folder");
                    secondaryButton.setVisibility(View.VISIBLE);
                } else {
                    secondaryButton.setVisibility(View.GONE);
                }
            }
            retryButton.setVisibility(showRetry ? View.VISIBLE : View.GONE);
        });
    }

    private void cleanupOldUpdateApk() {
        File cached = new File(getCacheDir(), UpdateApkProvider.APK_NAME);
        if (cached.exists()) cached.delete();
        File part = new File(getCacheDir(), UpdateApkProvider.APK_NAME + ".part");
        if (part.exists()) part.delete();
    }

    private static String currentVersionName(Context context) {
        try {
            PackageInfo pkg = context.getPackageManager().getPackageInfo(context.getPackageName(), 0);
            return pkg.versionName != null ? pkg.versionName : "0.0";
        } catch (PackageManager.NameNotFoundException e) {
            return "0.0";
        }
    }

    private static int[] parseVersionNumbers(String version) {
        // Four parts, so a point release such as 0.11.2.1 is newer than 0.11.2.
        int[] nums = new int[]{0, 0, 0, 0};
        if (version == null) return nums;
        Matcher m = Pattern.compile("(\\d+)(?:\\.(\\d+))?(?:\\.(\\d+))?(?:\\.(\\d+))?").matcher(version);
        if (m.find()) {
            for (int i = 0; i < 4; ++i)
                if (m.group(i + 1) != null) nums[i] = Integer.parseInt(m.group(i + 1));
        }
        return nums;
    }

    private static boolean isNewerVersion(String remoteTag, String localVersion) {
        int[] r = parseVersionNumbers(remoteTag);
        int[] l = parseVersionNumbers(localVersion);
        for (int i = 0; i < 4; ++i) {
            if (r[i] != l[i]) return r[i] > l[i];
        }
        return false;
    }

    private void checkForAppUpdateAsync() {
        boolean debug = (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0;
        String testUrl = debug ? getIntent().getStringExtra("test_update_url") : null;
        if (testUrl != null && !testUrl.trim().isEmpty()) {
            runOnUiThread(() -> showUpdateDialog("v9.9-test", testUrl.trim(), null, 0));
            return;
        }
        String localVer = currentVersionName(this);
        Thread t = new Thread(() -> tryFetchUpdateManifest(GITHUB_LATEST_RELEASE_API, localVer),
            "update-check");
        t.setDaemon(true);
        t.start();
    }

    private boolean tryFetchUpdateManifest(String endpoint, String localVer) {
        HttpURLConnection conn = null;
        try {
            conn = openFollowingRedirects(endpoint, 0);
            if (conn.getResponseCode() != HttpURLConnection.HTTP_OK) return false;
            ByteArrayOutputStream baos = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            try (InputStream in = conn.getInputStream()) {
                int n;
                while ((n = in.read(buf)) != -1) baos.write(buf, 0, n);
            }
            JSONObject json = new JSONObject(baos.toString(StandardCharsets.UTF_8.name()));
            String tag = json.optString("tag_name", "");
            if (!isNewerVersion(tag, localVer)) {
                Log.i(TAG, "App is up to date (local=" + localVer + ", latest=" + tag + ")");
                return true;
            }
            String primaryUrl = null;
            long apkSize = 0;
            String fallbackUrl = null;
            long fallbackSize = 0;
            JSONArray assets = json.optJSONArray("assets");
            if (assets != null) {
                for (int i = 0; i < assets.length(); ++i) {
                    JSONObject asset = assets.optJSONObject(i);
                    if (asset == null) continue;
                    String name = asset.optString("name", "").toLowerCase(Locale.US);
                    if (!name.endsWith(".apk")) continue;
                    String url = asset.optString("browser_download_url", "");
                    long sz = asset.optLong("size", 0);
                    if (fallbackUrl == null) {
                        fallbackUrl = url;
                        fallbackSize = sz;
                    }
                    boolean isHudAsset = name.contains("hud");
                    if (isHudAsset == launcherHudEnabled) {
                        primaryUrl = url;
                        apkSize = sz;
                        break;
                    }
                }
            }
            if (primaryUrl == null) {
                primaryUrl = fallbackUrl;
                apkSize = fallbackSize;
            }
            if (primaryUrl == null || primaryUrl.isEmpty()) return false;
            final String finalTag = tag;
            final String finalPrimary = primaryUrl;
            final long finalSize = apkSize;
            Log.i(TAG, "Update available: " + finalTag + " -> " + finalPrimary);
            runOnUiThread(() -> showUpdateDialog(finalTag, finalPrimary, null, finalSize));
            return true;
        } catch (Exception e) {
            Log.d(TAG, "Update check skipped: " + e.getMessage());
            return false;
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    private void showUpdateDialog(String tag, String apkUrl, String fallbackUrl, long apkSize) {
        if (isFinishing() || isDestroyed() || updateActive || downloadActive) return;
        String sizeText = apkSize > 0
            ? String.format(Locale.US, " (%.1f MB)", apkSize / 1048576.0) : "";
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Update Available (" + tag + ")")
            .setMessage("A new version of Battle Realms (recomp) is ready to install" + sizeText
                + ".\n\nYour downloaded game data and saved games will be preserved.")
            .setPositiveButton("Update Now", (d, w) -> startAppUpdateDownload(tag, apkUrl, fallbackUrl))
            .setNegativeButton("Later", null)
            .show();
    }

    private void dismissAppUpdateUi() {
        updateActive = false;
        pendingInstallUpdate = false;
        secondaryButton.setVisibility(View.GONE);
        if (nativeHasGuestFrame()) {
            downloader.setVisibility(View.GONE);
        } else if (readyToBoot) {
            downloader.setVisibility(View.GONE);
            loading.setVisibility(View.VISIBLE);
        } else {
            initStartupMode();
        }
    }

    private static String formatSpeed(double bytesPerSec) {
        if (bytesPerSec >= 1048576.0) {
            return String.format(Locale.US, "%.1f MB/s", bytesPerSec / 1048576.0);
        }
        return String.format(Locale.US, "%.0f KB/s", bytesPerSec / 1024.0);
    }

    private void startAppUpdateDownload(String tag, String apkUrl, String fallbackUrl) {
        updateActive = true;
        pendingInstallUpdate = false;
        pendingUpdateTag = tag;
        pendingUpdateUrl = apkUrl;
        pendingUpdateFallbackUrl = fallbackUrl;
        downloadCancelled = false;

        runOnUiThread(() -> {
            hideSoftKeyboard();
            loading.setVisibility(View.GONE);
            if (launcherHub != null) launcherHub.setVisibility(View.GONE);
            downloader.setVisibility(View.VISIBLE);
            downloader.bringToFront();
            dlTitle.setText("Updating to " + tag);
            dlStatus.setText("Connecting to update server…");
            dlDetail.setText("Your game data and saves will remain intact.");
            dlProgress.setIndeterminate(true);
            dlProgress.setProgress(0);
            retryButton.setVisibility(View.GONE);
            secondaryButton.setVisibility(View.GONE);
        });

        new Thread(() -> {
            File partFile = new File(getCacheDir(), UpdateApkProvider.APK_NAME + ".part");
            File finalApk = new File(getCacheDir(), UpdateApkProvider.APK_NAME);
            List<String> urls = new ArrayList<>();
            if (apkUrl != null && !apkUrl.isEmpty()) urls.add(apkUrl);
            if (fallbackUrl != null && !fallbackUrl.isEmpty()) urls.add(fallbackUrl);

            IOException lastErr = new IOException("No update URL");
            boolean ok = false;
            for (String u : urls) {
                if (downloadCancelled) return;
                if (partFile.exists()) partFile.delete();
                HttpURLConnection conn = null;
                try {
                    conn = openFollowingRedirects(u, 0);
                    int code = conn.getResponseCode();
                    if (code != HttpURLConnection.HTTP_OK) {
                        throw new IOException("HTTP " + code);
                    }
                    long total = Build.VERSION.SDK_INT >= Build.VERSION_CODES.N
                        ? conn.getContentLengthLong() : conn.getContentLength();
                    long written = 0;
                    long winStartMs = SystemClock.elapsedRealtime();
                    long winBytes = 0;
                    long lastUiMs = 0;
                    boolean checkedMagic = false;
                    byte[] buf = new byte[128 * 1024];

                    try (InputStream in = conn.getInputStream();
                         FileOutputStream out = new FileOutputStream(partFile)) {
                        int n;
                        while ((n = in.read(buf)) != -1) {
                            if (downloadCancelled) return;
                            if (!checkedMagic) {
                                if (n < 4 || buf[0] != 0x50 || buf[1] != 0x4B) {
                                    throw new IOException("Downloaded file is not a valid APK");
                                }
                                checkedMagic = true;
                            }
                            out.write(buf, 0, n);
                            written += n;
                            winBytes += n;
                            long now = SystemClock.elapsedRealtime();
                            if (now - lastUiMs >= 200) {
                                double elapsedSec = Math.max(0.2, (now - winStartMs) / 1000.0);
                                double bps = winBytes / elapsedSec;
                                if (elapsedSec >= 2.0) {
                                    winStartMs = now;
                                    winBytes = 0;
                                }
                                int permille = total > 0 ? (int) ((written * 1000L) / total) : -1;
                                String stat = total > 0
                                    ? String.format(Locale.US, "%.1f / %.1f MB (%d%%) • %s",
                                        written / 1048576.0, total / 1048576.0, permille / 10, formatSpeed(bps))
                                    : String.format(Locale.US, "%.1f MB • %s",
                                        written / 1048576.0, formatSpeed(bps));
                                updateDlUi("Updating to " + tag, stat,
                                    "Downloading launcher update…",
                                    total <= 0, permille, false);
                                lastUiMs = now;
                            }
                        }
                    }
                    if (total > 0 && written < total) {
                        throw new IOException("Download ended early");
                    }
                    if (finalApk.exists()) finalApk.delete();
                    if (!partFile.renameTo(finalApk)) {
                        throw new IOException("Could not stage update APK");
                    }
                    ok = true;
                    break;
                } catch (IOException e) {
                    lastErr = e;
                    Log.w(TAG, "Update mirror failed (" + u + "): " + e.getMessage());
                    if (partFile.exists()) partFile.delete();
                } finally {
                    if (conn != null) conn.disconnect();
                }
            }
            if (ok) {
                runOnUiThread(this::installDownloadedUpdate);
            } else if (!downloadCancelled) {
                final String msg = lastErr.getMessage();
                runOnUiThread(() -> {
                    dlTitle.setText("Update Failed");
                    dlStatus.setText(msg);
                    dlDetail.setText("You can retry or continue playing your current version.");
                    dlProgress.setIndeterminate(false);
                    retryButton.setText("Retry Update");
                    retryButton.setVisibility(View.VISIBLE);
                    secondaryButton.setVisibility(View.VISIBLE);
                });
            }
        }, "app-updater").start();
    }

    private void installDownloadedUpdate() {
        File apk = new File(getCacheDir(), UpdateApkProvider.APK_NAME);
        if (!apk.isFile()) return;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                && !getPackageManager().canRequestPackageInstalls()) {
            pendingInstallUpdate = true;
            dlTitle.setText("Allow App Updates");
            dlStatus.setText("Enable \"Install unknown apps\" for Battle Realms, then press Back.");
            dlDetail.setText("Android requires this one-time permission to install launcher updates.");
            dlProgress.setIndeterminate(false);
            dlProgress.setProgress(1000);
            retryButton.setText("Install Update");
            retryButton.setVisibility(View.VISIBLE);
            secondaryButton.setVisibility(View.VISIBLE);
            try {
                Intent perm = new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                    Uri.parse("package:" + getPackageName()));
                startActivity(perm);
            } catch (Exception e) {
                Log.w(TAG, "Cannot open unknown app sources settings", e);
            }
            return;
        }
        pendingInstallUpdate = false;
        dlTitle.setText("Ready to Install " + (pendingUpdateTag != null ? pendingUpdateTag : ""));
        dlStatus.setText("Confirm the Android update prompt to finish.");
        dlDetail.setText("Your game data and saves will not be deleted.");
        dlProgress.setIndeterminate(false);
        dlProgress.setProgress(1000);
        retryButton.setText("Install Update");
        retryButton.setVisibility(View.VISIBLE);
        secondaryButton.setVisibility(View.VISIBLE);

        Intent install = new Intent(Intent.ACTION_VIEW);
        install.setDataAndType(UpdateApkProvider.CONTENT_URI,
            "application/vnd.android.package-archive");
        install.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            startActivity(install);
        } catch (Exception e) {
            Log.e(TAG, "Failed to launch package installer", e);
            dlStatus.setText("Could not launch installer: " + e.getMessage());
        }
    }

    private void startDownload(List<String> mirrors) {
        if (downloadActive || mirrors.isEmpty()) return;
        downloadActive = true;
        downloadCancelled = false;
        updateDlUi("Downloading Battle Realms Data", "Connecting…",
            "Keep the app open. Downloads automatically resume if interrupted.",
            true, 0, false);

        Context appCtx = getApplicationContext();
        new Thread(() -> {
            File partFile = new File(appCtx.getFilesDir(), "game_download.zip.part");
            File gameDir = new File(appCtx.getFilesDir(), "game");
            String lastError = "No mirror succeeded";
            boolean downloaded = false;

            for (int i = 0; i < mirrors.size() && !downloadCancelled; ++i) {
                String mirrorUrl = normalizeDownloadUrl(mirrors.get(i));
                String mirrorLabel = "Mirror " + (i + 1) + " of " + mirrors.size();
                try {
                    Log.i(TAG, "Downloading game data from " + mirrorLabel + ": " + mirrorUrl);
                    downloadWithResume(mirrorUrl, partFile, mirrorLabel);
                    downloaded = true;
                    break;
                } catch (IOException e) {
                    lastError = e.getMessage();
                    Log.w(TAG, mirrorLabel + " failed: " + lastError, e);
                }
            }

            if (downloadCancelled) {
                downloadActive = false;
                return;
            }
            if (!downloaded) {
                downloadActive = false;
                updateDlUi("Download Paused", "Failed: " + lastError,
                    "Check your internet connection and tap Retry to resume from where it stopped.",
                    false, dlProgress.getProgress(), true);
                return;
            }

            try {
                extractGameZip(partFile, gameDir);
                if (partFile.exists()) partFile.delete();
                String check = validateGameDir(gameDir);
                if (check != null) {
                    throw new IOException("Extracted archive is incomplete (" + check + ")");
                }
                downloadActive = false;
                runOnUiThread(() -> {
                    applySavedSettings();
                    readyToBoot = true;
                    downloader.setVisibility(View.GONE);
                    loading.setVisibility(View.VISIBLE);
                    maybeStartGuest();
                });
            } catch (IOException e) {
                Log.e(TAG, "Extraction failed", e);
                if (partFile.exists()) partFile.delete();
                downloadActive = false;
                updateDlUi("Install Failed", e.getMessage(),
                    "The downloaded file may be corrupted. Tap Retry to download again.",
                    false, 0, true);
            }
        }, "game-downloader").start();
    }

    private static final Pattern PIXELDRAIN_RE = Pattern.compile(
        "https?://(?:www\\.)?pixeldrain\\.com/u/([A-Za-z0-9_-]+)");
    private static final Pattern GDRIVE_FILE_RE = Pattern.compile(
        "https?://drive\\.google\\.com/file/d/([A-Za-z0-9_-]+)");
    private static final Pattern GDRIVE_ID_RE = Pattern.compile(
        "https?://drive\\.google\\.com/(?:open|uc)\\?.*\\bid=([A-Za-z0-9_-]+)");

    private static String normalizeDownloadUrl(String url) {
        Matcher m = PIXELDRAIN_RE.matcher(url);
        if (m.find()) {
            return "https://pixeldrain.com/api/file/" + m.group(1) + "?download";
        }
        m = GDRIVE_FILE_RE.matcher(url);
        if (m.find()) {
            return "https://drive.usercontent.google.com/download?id=" + m.group(1)
                + "&export=download&confirm=t";
        }
        m = GDRIVE_ID_RE.matcher(url);
        if (m.find()) {
            return "https://drive.usercontent.google.com/download?id=" + m.group(1)
                + "&export=download&confirm=t";
        }
        if (url.contains("dropbox.com/") && url.contains("dl=0")) {
            return url.replace("dl=0", "dl=1");
        }
        return url;
    }

    private HttpURLConnection openFollowingRedirects(String startUrl, long rangeStart)
            throws IOException {
        String current = startUrl;
        for (int hops = 0; hops < 10; ++hops) {
            HttpURLConnection conn = (HttpURLConnection) new URL(current).openConnection();
            conn.setInstanceFollowRedirects(false);
            conn.setConnectTimeout(20000);
            conn.setReadTimeout(30000);
            conn.setRequestProperty("User-Agent", "BattleRealmsRecomp-Android/0.3");
            if (rangeStart > 0) {
                conn.setRequestProperty("Range", "bytes=" + rangeStart + "-");
            }
            int code = conn.getResponseCode();
            if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
                String loc = conn.getHeaderField("Location");
                conn.disconnect();
                if (loc == null || loc.isEmpty()) {
                    throw new IOException("Redirect without Location header");
                }
                current = new URL(new URL(current), loc).toString();
                continue;
            }
            return conn;
        }
        throw new IOException("Too many redirects");
    }

    private void downloadWithResume(String url, File partFile, String mirrorLabel)
            throws IOException {
        long existing = partFile.isFile() ? partFile.length() : 0;
        if (existing > 0 && existing < 4) {
            partFile.delete();
            existing = 0;
        }

        HttpURLConnection conn = openFollowingRedirects(url, existing);
        try {
            int code = conn.getResponseCode();
            if (code == 416 && existing > 0) {
                // Already downloaded completely or size changed; verify header below.
                conn.disconnect();
                if (hasZipMagic(partFile)) return;
                partFile.delete();
                existing = 0;
                conn = openFollowingRedirects(url, 0);
                code = conn.getResponseCode();
            }
            if (code != HttpURLConnection.HTTP_OK && code != HttpURLConnection.HTTP_PARTIAL) {
                throw new IOException("HTTP " + code);
            }
            String contentType = conn.getContentType();
            if (contentType != null && contentType.toLowerCase(Locale.US).contains("text/html")) {
                throw new IOException("Server returned HTML page instead of ZIP (rate limit or bad link)");
            }

            boolean resuming = (code == HttpURLConnection.HTTP_PARTIAL && existing > 0);
            long contentLen = Build.VERSION.SDK_INT >= Build.VERSION_CODES.N
                ? conn.getContentLengthLong() : conn.getContentLength();
            long totalBytes = contentLen > 0 ? (resuming ? existing + contentLen : contentLen) : -1;
            long written = resuming ? existing : 0;

            try (InputStream in = conn.getInputStream();
                 RandomAccessFile out = new RandomAccessFile(partFile, "rw")) {
                if (resuming) {
                    out.seek(existing);
                } else {
                    out.setLength(0);
                }
                byte[] buf = new byte[256 * 1024];
                long lastUiMs = 0;
                long speedStartMs = SystemClock.elapsedRealtime();
                long speedBytes = 0;
                boolean checkedMagic = resuming;

                int n;
                while ((n = in.read(buf)) != -1) {
                    if (downloadCancelled) return;
                    if (!checkedMagic) {
                        if (n < 4 || buf[0] != 0x50 || buf[1] != 0x4B) {
                            throw new IOException("Downloaded file is not a valid ZIP archive");
                        }
                        checkedMagic = true;
                    }
                    out.write(buf, 0, n);
                    written += n;
                    speedBytes += n;

                    long now = SystemClock.elapsedRealtime();
                    if (now - lastUiMs >= 200) {
                        double elapsedSec = Math.max(0.2, (now - speedStartMs) / 1000.0);
                        double mbps = (speedBytes / (1024.0 * 1024.0)) / elapsedSec;
                        int permille = totalBytes > 0 ? (int) ((written * 1000L) / totalBytes) : -1;
                        String stat = totalBytes > 0
                            ? String.format(Locale.US, "%s — %.1f / %.1f MB (%d%%) • %.1f MB/s",
                                mirrorLabel, written / 1048576.0, totalBytes / 1048576.0,
                                permille / 10, mbps)
                            : String.format(Locale.US, "%s — %.1f MB • %.1f MB/s",
                                mirrorLabel, written / 1048576.0, mbps);
                        updateDlUi("Downloading Battle Realms Data", stat,
                            "One-time download. Temporary archive is removed after install.",
                            totalBytes <= 0, permille, false);
                        lastUiMs = now;
                    }
                }
                if (totalBytes > 0 && written < totalBytes) {
                    throw new IOException("Connection closed early (" + (written / 1048576L)
                        + " / " + (totalBytes / 1048576L) + " MB)");
                }
            }
        } finally {
            conn.disconnect();
        }
    }

    private static boolean hasZipMagic(File file) {
        if (!file.isFile() || file.length() < 4) return false;
        try (RandomAccessFile raf = new RandomAccessFile(file, "r")) {
            return raf.read() == 0x50 && raf.read() == 0x4B;
        } catch (IOException e) {
            return false;
        }
    }

    private void extractGameZip(File zipFile, File gameDir) throws IOException {
        if (!gameDir.isDirectory() && !gameDir.mkdirs()) {
            throw new IOException("Cannot create " + gameDir);
        }
        String root = gameDir.getCanonicalPath() + File.separator;

        try (ZipFile zf = new ZipFile(zipFile)) {
            // Detect optional single top-level wrapper folder (e.g. "BattleRealms/Battle_Realms_F.exe").
            String stripPrefix = "";
            List<ZipEntry> fileEntries = new ArrayList<>();
            long totalUncompressed = 0;
            Enumeration<? extends ZipEntry> scan = zf.entries();
            while (scan.hasMoreElements()) {
                ZipEntry e = scan.nextElement();
                if (e.isDirectory()) continue;
                String name = e.getName().replace('\\', '/');
                while (name.startsWith("/")) name = name.substring(1);
                if (name.endsWith("/" + GUEST_EXE) && stripPrefix.isEmpty()) {
                    stripPrefix = name.substring(0, name.length() - GUEST_EXE.length());
                }
                fileEntries.add(e);
                if (e.getSize() > 0) totalUncompressed += e.getSize();
            }

            byte[] buffer = new byte[256 * 1024];
            long extractedBytes = 0;
            long lastUiMs = 0;
            int totalFiles = fileEntries.size();

            for (int i = 0; i < totalFiles; ++i) {
                if (downloadCancelled) throw new IOException("Cancelled");
                ZipEntry entry = fileEntries.get(i);
                String name = entry.getName().replace('\\', '/');
                while (name.startsWith("/")) name = name.substring(1);
                if (!stripPrefix.isEmpty() && name.startsWith(stripPrefix)) {
                    name = name.substring(stripPrefix.length());
                }
                if (name.isEmpty()) continue;

                // Never overwrite app-managed Goldberg runtime from user archives.
                String lower = name.toLowerCase(Locale.US);
                if (lower.equals(STEAM_DLL) || lower.startsWith("steam_settings/")) {
                    continue;
                }

                File target = new File(gameDir, name);
                if (!target.getCanonicalPath().startsWith(root)) {
                    throw new IOException("Unsafe archive path: " + name);
                }
                File parent = target.getParentFile();
                if (!parent.isDirectory() && !parent.mkdirs()) {
                    throw new IOException("Cannot create " + parent);
                }

                File pending = new File(parent, target.getName() + ".staging");
                try {
                    try (InputStream in = zf.getInputStream(entry);
                         FileOutputStream out = new FileOutputStream(pending)) {
                        int n;
                        while ((n = in.read(buffer)) != -1) {
                            out.write(buffer, 0, n);
                            extractedBytes += n;
                            long now = SystemClock.elapsedRealtime();
                            if (now - lastUiMs >= 150) {
                                int permille = totalUncompressed > 0
                                    ? (int) ((extractedBytes * 1000L) / totalUncompressed)
                                    : ((i + 1) * 1000) / Math.max(1, totalFiles);
                                String stat = String.format(Locale.US,
                                    "Extracting %d / %d files (%d%%)…",
                                    i + 1, totalFiles, permille / 10);
                                updateDlUi("Installing Battle Realms", stat,
                                    "Almost ready — temporary ZIP will be deleted when finished.",
                                    false, permille, false);
                                lastUiMs = now;
                            }
                        }
                    }
                    if (target.exists() && !target.delete()) {
                        throw new IOException("Cannot replace " + target);
                    }
                    if (!pending.renameTo(target)) {
                        throw new IOException("Cannot install " + target);
                    }
                } finally {
                    if (pending.exists()) pending.delete();
                }
            }
        }
    }

    private static File findChildIgnoreCase(File dir, String name, boolean wantDir) {
        File direct = new File(dir, name);
        if (wantDir ? direct.isDirectory() : direct.isFile()) return direct;
        File[] entries = dir.listFiles();
        if (entries == null) return null;
        for (File f : entries) {
            if (f.getName().equalsIgnoreCase(name) && (wantDir ? f.isDirectory() : f.isFile())) {
                return f;
            }
        }
        return null;
    }

    private static String validateGameDir(File dir) {
        if (dir == null || !dir.isDirectory()) return "folder not found";
        List<String> missing = new ArrayList<>();
        if (findChildIgnoreCase(dir, GUEST_EXE, false) == null) missing.add(GUEST_EXE);
        if (findChildIgnoreCase(dir, WORKBOOK, false) == null) missing.add(WORKBOOK);
        for (String sub : REQUIRED_DIRS) {
            if (findChildIgnoreCase(dir, sub, true) == null) missing.add(sub + "/");
        }
        if (missing.isEmpty()) return null;
        StringBuilder sb = new StringBuilder("missing: ");
        for (int i = 0; i < missing.size(); ++i) {
            if (i > 0) sb.append(", ");
            sb.append(missing.get(i));
        }
        return sb.toString();
    }

    @Override
    protected void onResume() {
        super.onResume();
        applyDisplayMode();
        resumed = true;
        applyFpsSettings();
        if (!guestStarted) nativeSetRenderScale(DisplaySettingsActivity.renderScale(this));
        WifiManager wifi = getApplicationContext().getSystemService(WifiManager.class);
        if (wifi != null) {
            lanLock = wifi.createMulticastLock("Battle Realms LAN");
            lanLock.acquire();
        }
        nativeSetActive(surfaceReady);
        if (pendingInstallUpdate && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                && getPackageManager().canRequestPackageInstalls()) {
            installDownloadedUpdate();
        }
        refreshStatus.run();
    }

    @Override
    protected void onPause() {
        resumed = false;
        resetHardwareInput();
        hideSoftKeyboard();
        lastTextSerial = 0;
        if (lanLock != null) {
            lanLock.release();
            lanLock = null;
        }
        nativeSetActive(false);
        status.removeCallbacks(refreshStatus);
        super.onPause();
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused) hideSystemBars();
        else resetHardwareInput();
    }

    private void hideSystemBars() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            WindowInsetsController controller = getWindow().getDecorView().getWindowInsetsController();
            if (controller != null) {
                controller.setSystemBarsBehavior(
                    WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(WindowInsets.Type.systemBars());
            }
        } else {
            getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        }
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        // Wait for surfaceChanged, when the real buffer dimensions are known.
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        if (width <= 0 || height <= 0) return;
        nativeSetSurface(holder.getSurface());
        surfaceReady = true;
        nativeSetActive(resumed);
        maybeStartGuest();
    }

    private void maybeStartGuest() {
        if (!readyToBoot || !surfaceReady || guestStarted) return;
        guestStarted = true;
        Context context = getApplicationContext();
        nativeConfigureGraphics(DisplaySettingsActivity.graphicsProvider(context),
                context.getApplicationInfo().nativeLibraryDir, context.getCacheDir().getAbsolutePath());
        boolean debug = (context.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0;
        boolean profileBoot = debug && getIntent().getBooleanExtra("profile_boot", false);
        boolean auditDraws = debug && getIntent().getBooleanExtra("audit_draws", false);
        boolean traceTouch = debug && getIntent().getBooleanExtra("trace_touch", false);
        new Thread(() -> boot(context, bundledApk, profileBoot, auditDraws, traceTouch),
            "guest-boot").start();
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        surfaceReady = false;
        resetHardwareInput();
        nativeSetActive(false);
        nativeSetSurface(null);
    }

    private boolean onSurfaceTouch(View view, MotionEvent event) {
        if (MouseCursorView.isMouse(event)) return onSurfaceMouse(event, event.getX(), event.getY());
        // A finger takes over from the mouse pointer.
        if (mouseCursor != null && event.getActionMasked() == MotionEvent.ACTION_DOWN) mouseCursor.hide();
        if (!resumed || !surfaceReady || !readyToBoot || updateActive) return false;
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            touchingSurface = true;
            gameMouseButtons = 0;
            nativeMouseLeave();
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
            touchingSurface = false;
        }
        int count = event.getPointerCount();
        nativeTouch(action, count, event.getX(), event.getY(),
                count > 1 ? event.getX(1) : 0, count > 1 ? event.getY(1) : 0,
                event.getEventTime());
        return true;
    }

    /**
     * An immersive SurfaceView can use the whole window except for physical
     * obstructions. Do not turn the hidden system gesture bands or transient
     * bars into permanent letterboxing.
     */
    private void applySafeInsets(View root) {
        root.setOnApplyWindowInsetsListener((view, insets) -> {
            int left = 0, top = 0, right = 0, bottom = 0;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                Insets safe = insets.getInsets(WindowInsets.Type.displayCutout());
                left = safe.left; top = safe.top; right = safe.right; bottom = safe.bottom;
            } else if (Build.VERSION.SDK_INT >= 28 && insets.getDisplayCutout() != null) {
                left = insets.getDisplayCutout().getSafeInsetLeft();
                top = insets.getDisplayCutout().getSafeInsetTop();
                right = insets.getDisplayCutout().getSafeInsetRight();
                bottom = insets.getDisplayCutout().getSafeInsetBottom();
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                int tl = cornerMargin(insets.getRoundedCorner(RoundedCorner.POSITION_TOP_LEFT));
                int tr = cornerMargin(insets.getRoundedCorner(RoundedCorner.POSITION_TOP_RIGHT));
                int bl = cornerMargin(insets.getRoundedCorner(RoundedCorner.POSITION_BOTTOM_LEFT));
                int br = cornerMargin(insets.getRoundedCorner(RoundedCorner.POSITION_BOTTOM_RIGHT));
                left = Math.max(left, Math.max(tl, bl));
                top = Math.max(top, Math.max(tl, tr));
                right = Math.max(right, Math.max(tr, br));
                bottom = Math.max(bottom, Math.max(bl, br));
            }
            status.setPadding(left + 16, top + 16, right + 16, bottom + 16);
            loading.setPadding(left, top, right, bottom);
            if (launcherHub != null) launcherHub.setPadding(left, top, right, bottom);
            downloader.setPadding(left, top, right, bottom);
            if (hudOverlay != null) hudOverlay.setSafeInsets(left, top, right, bottom);
            nativeSetTouchLayout(left, top, right, bottom,
                    getResources().getDisplayMetrics().density);
            return insets;
        });
    }

    @android.annotation.TargetApi(Build.VERSION_CODES.S) // Only called from the Android 12+ inset path.
    private static int cornerMargin(RoundedCorner corner) {
        // Offset each edge by r - r/sqrt(2) to put the corner inside the arc.
        return corner == null ? 0 : (int)Math.ceil(corner.getRadius() * 0.2928932188);
    }

    private static boolean hasBundledGameAssets(Context context) {
        try (ZipFile apk = new ZipFile(context.getApplicationInfo().sourceDir)) {
            return apk.getEntry(GAME_ASSETS + GUEST_EXE) != null;
        } catch (IOException e) {
            return false;
        }
    }

    private static void boot(Context context, boolean bundled,
                             boolean profileBoot, boolean auditDraws, boolean traceTouch) {
        try {
            long stageStart = SystemClock.elapsedRealtime();
            File installDir = new File(context.getFilesDir(), "game");
            if (!bundled) {
                String savedLocal = context.getSharedPreferences(PREFS_SETTINGS, MODE_PRIVATE)
                    .getString(PREF_LOCAL_DIR, "");
                if (savedLocal != null && !savedLocal.trim().isEmpty()) {
                    File cand = new File(savedLocal.trim());
                    if (LocalFolderBrowser.isValidFolderQuick(cand)) {
                        installDir = cand;
                    }
                }
            }
            File runtimeDir;
            if (bundled) {
                installDir = stageAssetPrefix(context, GAME_ASSETS, installDir, "bundled-files",
                    new String[]{GUEST_EXE, STEAM_DLL, "steam_settings/configs.main.ini"});
                runtimeDir = null;
                // The bundled workbook snapshot is validated by the native loader
                // against the XLSX and executable fingerprints on every boot.
                firstBoot = !new File(installDir, "workbook.cache").isFile();
            } else {
                runtimeDir = stageAssetPrefix(context, RUNTIME_ASSETS,
                    new File(context.getFilesDir(), "runtime"), "runtime-files",
                    new String[]{STEAM_DLL, "steam_settings/configs.main.ini"});
                // A bundled snapshot in runtime assets also avoids workbook parsing
                // on first launch, subject to native fingerprint validation.
                firstBoot = !new File(runtimeDir, "workbook.cache").isFile()
                    && !new File(installDir, "workbook.cache").isFile();
            }
            File exeFile = findChildIgnoreCase(installDir, GUEST_EXE, false);
            if (exeFile == null) {
                throw new IOException("Missing " + GUEST_EXE + " in " + installDir);
            }
            Log.i(TAG, "Boot asset-staging " + (SystemClock.elapsedRealtime() - stageStart)
                + "ms (installDir=" + installDir + ", runtimeDir=" + runtimeDir + ")");
            filesReady = true;
            String modPack = ModManagerActivity.beginSession(context);
            sessionReport = nativeBoot(exeFile.getPath(), installDir.getPath(),
                runtimeDir != null ? runtimeDir.getPath() : "", modPack,
                profileBoot, auditDraws, traceTouch);
            Log.i(TAG, sessionReport);
        } catch (IOException e) {
            Log.e(TAG, "staging failed", e);
            sessionReport = "Could not prepare Battle Realms:\n" + e.getMessage();
        }
    }

    private static File stageAssetPrefix(Context context, String prefix, File targetDir,
                                         String prefName, String[] required) throws IOException {
        if (!targetDir.isDirectory() && !targetDir.mkdirs()) {
            throw new IOException("cannot create " + targetDir);
        }
        SharedPreferences files = context.getSharedPreferences(prefName, MODE_PRIVATE);
        long apkUpdated = 0;
        try {
            PackageInfo pkg = context.getPackageManager().getPackageInfo(context.getPackageName(), 0);
            apkUpdated = pkg.lastUpdateTime;
        } catch (PackageManager.NameNotFoundException ignored) {
        }
        if (apkUpdated != 0 && files.getLong("__apk_last_update__", 0) == apkUpdated) {
            boolean allPresent = true;
            for (String req : required) {
                if (!new File(targetDir, req).isFile()) {
                    allPresent = false;
                    break;
                }
            }
            if (allPresent) return targetDir;
        }
        String root = targetDir.getCanonicalPath() + File.separator;
        SharedPreferences.Editor metadata = files.edit();
        int count = 0;
        long total = 0;
        try (ZipFile apk = new ZipFile(context.getApplicationInfo().sourceDir)) {
            for (String req : required) {
                if (apk.getEntry(prefix + req) == null) {
                    throw new IOException("The APK is missing " + req);
                }
            }
            Enumeration<? extends ZipEntry> entries = apk.entries();
            byte[] buffer = new byte[256 * 1024];
            while (entries.hasMoreElements()) {
                ZipEntry entry = entries.nextElement();
                if (entry.isDirectory() || !entry.getName().startsWith(prefix)) continue;
                String name = entry.getName().substring(prefix.length());
                File target = new File(targetDir, name);
                if (!target.getCanonicalPath().startsWith(root)) {
                    throw new IOException("Invalid bundled path: " + name);
                }
                ++count;
                total += entry.getSize();
                if (target.isFile() && files.getLong(name, -1) == entry.getCrc()
                        && (target.length() == entry.getSize() || name.equals("Battle_Realms.ini"))) {
                    continue;
                }
                extract(apk, entry, target, buffer);
                metadata.putLong(name, entry.getCrc());
            }
        }
        if (apkUpdated != 0) {
            metadata.putLong("__apk_last_update__", apkUpdated);
        }
        if (!metadata.commit()) throw new IOException("Could not record staged file checksums");
        Log.i(TAG, "Staged " + prefix + ": " + count + " files, " + total + " bytes");
        return targetDir;
    }

    private static void extract(ZipFile apk, ZipEntry asset, File target, byte[] buffer)
            throws IOException {
        File parent = target.getParentFile();
        if (!parent.isDirectory() && !parent.mkdirs()) {
            throw new IOException("Cannot create " + parent);
        }
        File pending = new File(parent, target.getName() + ".staging");
        CRC32 crc = new CRC32();
        try {
            try (InputStream in = apk.getInputStream(asset);
                 FileOutputStream out = new FileOutputStream(pending)) {
                int n;
                while ((n = in.read(buffer)) != -1) {
                    out.write(buffer, 0, n);
                    crc.update(buffer, 0, n);
                }
            }
            if (pending.length() != asset.getSize() || crc.getValue() != asset.getCrc()) {
                throw new IOException("Incomplete asset: " + asset.getName());
            }
            if (!pending.renameTo(target)) throw new IOException("Cannot install " + target);
        } finally {
            if (pending.exists()) pending.delete();
        }
    }

}
