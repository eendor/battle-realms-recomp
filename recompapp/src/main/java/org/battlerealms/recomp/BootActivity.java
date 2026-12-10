package org.battlerealms.recomp;

import android.Manifest;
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
import android.os.Environment;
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
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Enumeration;
import java.util.List;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Bring-Your-Own-Folder (in-place, zero download, zero copy) launcher edition.
 *
 * <p>Uses a built-in in-app filesystem browser (avoiding Android SAF's "Can't
 * use this folder" root restriction) to locate the user's own Battle Realms:
 * Zen Edition PC folder on internal storage or SD card and runs it directly
 * in-place. Only the open-source Goldberg {@code steam_api.dll} runtime and
 * first-boot workbook caches are stored in app-private storage.
 */
public final class BootActivity extends Activity implements SurfaceHolder.Callback {
    private static final String TAG = "recomp";
    private static final String GUEST_EXE = GameFolder.EXE_NAME;
    private static final String STEAM_DLL = "steam_api.dll";
    private static final String GAME_ASSETS = "assets/game/";
    private static final String RUNTIME_ASSETS = "assets/runtime/";
    private static final String LAUNCHER_PREFS = "byo-launcher-prefs";
    private static final String PREF_GAME_DIR = "game_dir";

    private static final int REQ_STORAGE_PERM = 1001;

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
    private ScrollView launcher;
    private TextView launcherPath;
    private TextView launcherStatus;
    private Button permButton;
    private Button browseButton;
    private Button playButton;
    private Button changeFolderButton;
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
    private boolean readyToBoot;
    private File selectedGameDir;
    private WifiManager.MulticastLock lanLock;
    private ShortcutHudOverlay hudOverlay;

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
                launcher.setVisibility(View.GONE);
                changeFolderButton.setVisibility(bundledApk ? View.GONE : View.VISIBLE);
                output.setText(report);
                status.setVisibility(View.VISIBLE);
                return;
            }
            if (nativeHasGuestFrame()) {
                loading.setVisibility(View.GONE);
                launcher.setVisibility(View.GONE);
                syncSoftKeyboard();
                if (hudOverlay != null) hudOverlay.updateState(nativeGetHudState());
            } else {
                if (hudOverlay != null) hudOverlay.updateState(0);
                if (readyToBoot && filesReady) {
                String target = firstBoot
                    ? "Loading Battle Realms…\nBuilding first-launch cache (one-time, ~1 min)"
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
        if (BuildConfig.ENABLE_HUD) {
            hudOverlay = new ShortcutHudOverlay(this, root, new ShortcutHudOverlay.Actions() {
                @Override public void onGroupTap(int slot) { nativeKey(KEY_GROUP_TAP, slot); }
                @Override public void onGroupHold(int slot) { nativeKey(KEY_GROUP_HOLD, slot); }
                @Override public void onHotkey(int hotkeyId) { nativeKey(KEY_HOTKEY, hotkeyId); }
                @Override public void onOrderModsChanged(int mods) { nativeSetOrderMods(mods); }
                @Override public void onMapRotationChanged(boolean enabled) { nativeSetMapRotation(enabled); }
                @Override public void onDisplaySettings() { showDisplaySettings(); }
                @Override public void onFpsSettingsChanged() { applyFpsSettings(); }
            });
        } else {
            hudOverlay = null;
        }
        nativeSetMapRotation(ShortcutHudOverlay.loadMapRotationEnabled(this));
        addLoadingScreen(root);
        addLauncherScreen(root);

        LinearLayout statusContainer = new LinearLayout(this);
        statusContainer.setOrientation(LinearLayout.VERTICAL);
        changeFolderButton = makeStyledButton("Change Game Folder", 0xFF3A3A44, 0xFFFFFFFF);
        changeFolderButton.setVisibility(View.GONE);
        changeFolderButton.setOnClickListener(v -> resetFolderAndRestart());
        LinearLayout.LayoutParams cfLp = new LinearLayout.LayoutParams(-2, -2);
        cfLp.bottomMargin = dp(12);
        statusContainer.addView(changeFolderButton, cfLp);

        output = new TextView(this);
        output.setTextColor(Color.WHITE);
        output.setTextSize(13f);
        output.setTypeface(Typeface.MONOSPACE);
        statusContainer.addView(output);

        status = new ScrollView(this);
        status.setBackgroundColor(Color.BLACK);
        status.setVisibility(View.GONE);
        status.addView(statusContainer);
        root.addView(status, new FrameLayout.LayoutParams(-1, -1));
        applySafeInsets(root);
        setContentView(root);
        hideSystemBars();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::handleBack);
        }

        bundledApk = hasBundledGameAssets(this);
        applySavedFpsLimit();
        initStartupMode();
    }

    /** One saved FPS limit, shared with the HUD menu (#23). */
    private int getSavedFpsLimit() {
        // An adb "fps_limit" extra still overrides the saved setting for testing.
        return getIntent().getIntExtra("fps_limit", DisplaySettingsActivity.fpsLimit(this));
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
        nativeSetFpsLimit(getSavedFpsLimit());
        if (fpsCounter != null) updateFpsCounter.run();
    }

    private void showDisplaySettings() {
        startActivity(new Intent(this, DisplaySettingsActivity.class));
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
        sb.append("App Version: ").append(BuildConfig.VERSION_NAME)
          .append(BuildConfig.ENABLE_HUD ? " (BYO-Folder HUD)\n" : " (BYO-Folder Clean)\n");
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

    private void applySavedFpsLimit() {
        int fps = getSavedFpsLimit();
        nativeSetFpsLimit(fps);
        if (!guestStarted) nativeSetRenderScale(DisplaySettingsActivity.renderScale(this));
        nativeSetGlesBar(!BuildConfig.ENABLE_HUD);
    }

    private void initStartupMode() {
        if (bundledApk) {
            readyToBoot = true;
            launcher.setVisibility(View.GONE);
            loading.setVisibility(View.VISIBLE);
            return;
        }

        boolean forceLauncher = getIntent().getBooleanExtra("launcher", false);
        String extraDir = getIntent().getStringExtra("game_dir");
        SharedPreferences prefs = getSharedPreferences(LAUNCHER_PREFS, MODE_PRIVATE);
        String savedPath = extraDir != null ? extraDir : prefs.getString(PREF_GAME_DIR, null);

        if (savedPath != null && !savedPath.isEmpty()) {
            File candidate = resolveGameSubfolder(new File(savedPath));
            selectedGameDir = candidate;
            boolean autoPlay = !BuildConfig.ENABLE_LAUNCHER_HUB || getIntent().getBooleanExtra("auto_play", false);
            if (autoPlay && !forceLauncher && hasGameFolderAccess(candidate) && GameFolder.validate(candidate) == null) {
                if (extraDir != null) {
                    prefs.edit().putString(PREF_GAME_DIR, candidate.getPath()).apply();
                }
                readyToBoot = true;
                launcher.setVisibility(View.GONE);
                loading.setVisibility(View.VISIBLE);
                return;
            }
        } else {
            File detected = autoDetectGameDir();
            if (detected != null) {
                selectedGameDir = detected;
            }
        }

        readyToBoot = false;
        loading.setVisibility(View.GONE);
        launcher.setVisibility(View.VISIBLE);
        refreshLauncherUi();
    }

    private void handleBack() {
        if (sessionReport != null || !readyToBoot) {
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
        return resumed && surfaceReady && readyToBoot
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
        button.setPadding(dp(18), dp(10), dp(18), dp(10));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(bgColor);
        bg.setCornerRadius(dp(8));
        bg.setStroke(dp(1), 0x44FFFFFF);
        button.setBackground(bg);
        return button;
    }

    private Button makeDisplaySettingsButton() {
        Button button = makeStyledButton(getString(R.string.recomp_display_settings),
                0xFF2A2A34, 0xFFFFFFFF);
        button.setOnClickListener(v -> showDisplaySettings());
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
        loadingLabel.setText("Loading Battle Realms…");
        loadingLabel.setPadding(0, dp(8), 0, 0);
        content.addView(loadingLabel);

        LinearLayout.LayoutParams displayLp = new LinearLayout.LayoutParams(-2, -2);
        displayLp.topMargin = dp(12);
        content.addView(makeDisplaySettingsButton(), displayLp);
        root.addView(loading, new FrameLayout.LayoutParams(-1, -1));
    }

    private void addLauncherScreen(FrameLayout root) {
        launcher = new ScrollView(this);
        launcher.setBackgroundColor(Color.BLACK);
        launcher.setFillViewport(true);
        launcher.setVisibility(View.GONE);

        LinearLayout wrapper = new LinearLayout(this);
        wrapper.setOrientation(LinearLayout.VERTICAL);
        wrapper.setGravity(Gravity.CENTER);
        wrapper.setPadding(dp(28), dp(16), dp(28), dp(16));

        int logo = getResources().getIdentifier("br_logo", "drawable", getPackageName());
        if (logo != 0) {
            ImageView image = new ImageView(this);
            image.setImageResource(logo);
            image.setScaleType(ImageView.ScaleType.FIT_CENTER);
            int width = Math.min(280, getResources().getConfiguration().screenWidthDp - 80);
            wrapper.addView(image, new LinearLayout.LayoutParams(dp(Math.max(120, width)), dp(86)));
        }

        TextView subtitle = new TextView(this);
        subtitle.setText("Bring-Your-Own-Folder Edition (In-Place • Zero Copy)");
        subtitle.setTextColor(0xFFD9B26F);
        subtitle.setTextSize(15f);
        subtitle.setTypeface(Typeface.DEFAULT_BOLD);
        subtitle.setGravity(Gravity.CENTER);
        subtitle.setPadding(0, dp(6), 0, dp(4));
        wrapper.addView(subtitle);

        TextView desc = new TextView(this);
        desc.setText("Choose the Zen Edition 1.60.1 (32-bit DX9) PC folder, not the classic GOG release.\n"
            + "Zero downloads, zero copying — runs directly in-place.");
        desc.setTextColor(0xFFCCCCCC);
        desc.setTextSize(13f);
        desc.setGravity(Gravity.CENTER);
        desc.setPadding(0, 0, 0, dp(12));
        wrapper.addView(desc);

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(16), dp(12), dp(16), dp(12));
        GradientDrawable cardBg = new GradientDrawable();
        cardBg.setColor(0xFF16161A);
        cardBg.setCornerRadius(dp(10));
        cardBg.setStroke(dp(1), 0x44D9B26F);
        card.setBackground(cardBg);
        int cardWidth = Math.min(dp(520), getResources().getDisplayMetrics().widthPixels - dp(64));
        LinearLayout.LayoutParams cardLp = new LinearLayout.LayoutParams(Math.max(dp(260), cardWidth), -2);
        cardLp.bottomMargin = dp(14);
        wrapper.addView(card, cardLp);

        launcherPath = new TextView(this);
        launcherPath.setTextColor(0xFFFFFFFF);
        launcherPath.setTextSize(13f);
        launcherPath.setTypeface(Typeface.MONOSPACE);
        card.addView(launcherPath);

        launcherStatus = new TextView(this);
        launcherStatus.setTextSize(13f);
        launcherStatus.setPadding(0, dp(6), 0, 0);
        card.addView(launcherStatus);

        LinearLayout buttons = new LinearLayout(this);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.setGravity(Gravity.CENTER);

        permButton = makeStyledButton("1. Grant Storage", 0xFF2B4C7E, 0xFFFFFFFF);
        permButton.setOnClickListener(v -> requestStorageAccess());
        LinearLayout.LayoutParams b1 = new LinearLayout.LayoutParams(-2, -2);
        b1.rightMargin = dp(10);
        buttons.addView(permButton, b1);

        browseButton = makeStyledButton("2. Browse Folder", 0xFF3A3A44, 0xFFFFFFFF);
        browseButton.setOnClickListener(v -> openInAppFolderBrowser(
            selectedGameDir != null && selectedGameDir.isDirectory()
                ? selectedGameDir : Environment.getExternalStorageDirectory()));
        LinearLayout.LayoutParams b2 = new LinearLayout.LayoutParams(-2, -2);
        b2.rightMargin = dp(10);
        buttons.addView(browseButton, b2);

        playButton = makeStyledButton("Play", 0xFFB8862D, 0xFF101010);
        playButton.setOnClickListener(v -> onPlayClicked());
        buttons.addView(playButton, new LinearLayout.LayoutParams(-2, -2));

        wrapper.addView(buttons);
        LinearLayout extraBtns = new LinearLayout(this);
        extraBtns.setOrientation(LinearLayout.HORIZONTAL);
        extraBtns.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams extraLp = new LinearLayout.LayoutParams(-2, -2);
        extraLp.topMargin = dp(10);

        Button diagBtn = makeStyledButton("Share Diagnostics", 0xFF1F2A3C, 0xFFBFD7FF);
        diagBtn.setTextSize(12f);
        diagBtn.setPadding(dp(14), dp(6), dp(14), dp(6));
        diagBtn.setOnClickListener(v -> showDiagnostics(this, null));
        extraBtns.addView(diagBtn);

        if (BuildConfig.ENABLE_HUD) {
            Button hudBtn = makeStyledButton("⚙ HUD", 0xFF2A2A34, 0xFFE8C67A);
            hudBtn.setOnClickListener(v -> { if (hudOverlay != null) hudOverlay.showCustomizeDialog(); });
            LinearLayout.LayoutParams hbLp = new LinearLayout.LayoutParams(-2, -2);
            hbLp.leftMargin = dp(8);
            extraBtns.addView(hudBtn, hbLp);
        }
        LinearLayout.LayoutParams ebLp = new LinearLayout.LayoutParams(-2, -2);
        ebLp.topMargin = dp(10);
        card.addView(extraBtns, ebLp);

        Button displayButton = makeDisplaySettingsButton();
        displayButton.setTextSize(12f);
        displayButton.setPadding(dp(14), dp(6), dp(14), dp(6));
        LinearLayout.LayoutParams displayLp = new LinearLayout.LayoutParams(-2, -2);
        displayLp.topMargin = dp(8);
        card.addView(displayButton, displayLp);
        Button importMod = makeStyledButton(getString(R.string.recomp_import_mod), 0xFF2A2A34, 0xFFFFFFFF);
        importMod.setOnClickListener(v -> ModManagerActivity.openImport(this));
        card.addView(importMod, new LinearLayout.LayoutParams(-1, -2));
        launcher.addView(wrapper, new ScrollView.LayoutParams(-1, -2));
        root.addView(launcher, new FrameLayout.LayoutParams(-1, -1));
    }

    private boolean hasStorageAccess() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            return Environment.isExternalStorageManager();
        }
        return checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE)
                == PackageManager.PERMISSION_GRANTED;
    }

    private boolean isAppPrivatePath(File dir) {
        if (dir == null) return false;
        String path = dir.getAbsolutePath();
        String internal = getFilesDir().getAbsolutePath();
        File ext = getExternalFilesDir(null);
        return path.startsWith(internal)
            || (ext != null && path.startsWith(ext.getAbsolutePath()));
    }

    private boolean hasGameFolderAccess(File dir) {
        return dir != null && (isAppPrivatePath(dir) || hasStorageAccess());
    }

    private void requestStorageAccess() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + getPackageName()));
                startActivity(intent);
            } catch (Exception e) {
                startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            }
        } else {
            requestPermissions(new String[]{
                Manifest.permission.READ_EXTERNAL_STORAGE,
                Manifest.permission.WRITE_EXTERNAL_STORAGE
            }, REQ_STORAGE_PERM);
        }
    }

    private void openInAppFolderBrowser(File dir) {
        if (!hasStorageAccess()) {
            requestStorageAccess();
            return;
        }
        if (dir == null || !dir.isDirectory() || !dir.canRead()) {
            dir = Environment.getExternalStorageDirectory();
        }
        final File current = dir;
        File[] children = current.listFiles();
        List<File> subdirs = new ArrayList<>();
        if (children != null) {
            for (File f : children) {
                if (f.isDirectory() && !f.getName().startsWith(".") && f.canRead()) {
                    subdirs.add(f);
                }
            }
        }
        Collections.sort(subdirs, (a, b) -> a.getName().compareToIgnoreCase(b.getName()));

        List<String> labels = new ArrayList<>();
        List<File> targets = new ArrayList<>();
        File parent = current.getParentFile();
        if (parent != null && parent.canRead()) {
            labels.add("⬆  .. (Parent Folder)");
            targets.add(parent);
        }
        for (File sub : subdirs) {
            boolean hasExe = GameFolder.findExecutable(sub) != null;
            labels.add((hasExe ? "🎮  " : "📁  ") + sub.getName());
            targets.add(sub);
        }

        boolean validHere = GameFolder.validate(current) == null;
        AlertDialog.Builder builder = new AlertDialog.Builder(
                this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle(current.getPath())
            .setItems(labels.toArray(new String[0]), (d, which) -> {
                openInAppFolderBrowser(targets.get(which));
            })
            .setNegativeButton("Cancel", null);

        if (validHere) {
            builder.setPositiveButton("Use This Folder ✓", (d, w) -> {
                selectedGameDir = current;
                getSharedPreferences(LAUNCHER_PREFS, MODE_PRIVATE)
                    .edit()
                    .putString(PREF_GAME_DIR, current.getPath())
                    .apply();
                refreshLauncherUi();
            });
        } else {
            builder.setNeutralButton("Select Here", (d, w) -> {
                selectedGameDir = resolveGameSubfolder(current);
                refreshLauncherUi();
            });
        }
        builder.show();
    }

    private void onPlayClicked() {
        if (!hasGameFolderAccess(selectedGameDir) || GameFolder.validate(selectedGameDir) != null) {
            refreshLauncherUi();
            return;
        }
        getSharedPreferences(LAUNCHER_PREFS, MODE_PRIVATE)
            .edit()
            .putString(PREF_GAME_DIR, selectedGameDir.getPath())
            .apply();
        readyToBoot = true;
        launcher.setVisibility(View.GONE);
        loading.setVisibility(View.VISIBLE);
        maybeStartGuest();
    }

    private void resetFolderAndRestart() {
        getSharedPreferences(LAUNCHER_PREFS, MODE_PRIVATE).edit().remove(PREF_GAME_DIR).apply();
        Intent restart = new Intent(this, BootActivity.class);
        restart.putExtra("launcher", true);
        restart.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
        startActivity(restart);
        finishAndRemoveTask();
        System.exit(0);
    }

    private void refreshLauncherUi() {
        if (launcher == null || launcher.getVisibility() != View.VISIBLE) return;
        boolean storageOk = hasStorageAccess();
        if (selectedGameDir == null && storageOk) {
            selectedGameDir = autoDetectGameDir();
        }

        if (storageOk) {
            permButton.setText("✓ Storage Granted");
            permButton.setEnabled(false);
            permButton.setAlpha(0.6f);
        } else {
            permButton.setText("1. Grant Storage");
            permButton.setEnabled(true);
            permButton.setAlpha(1.0f);
        }

        if (selectedGameDir == null) {
            launcherPath.setText("Folder: (not selected)");
            if (!storageOk) {
                launcherStatus.setText("Step 1: Grant All Files Access so Battle Realms can run directly in-place.");
                launcherStatus.setTextColor(0xFFFFCA66);
            } else {
                launcherStatus.setText("Step 2: Tap \"2. Browse Folder\" and choose your Battle Realms: Zen Edition folder.");
                launcherStatus.setTextColor(0xFF9EC5FF);
            }
            playButton.setEnabled(false);
            playButton.setAlpha(0.4f);
            return;
        }

        if (!storageOk && !isAppPrivatePath(selectedGameDir)) {
            launcherPath.setText("Folder: " + selectedGameDir.getPath());
            launcherStatus.setText("Storage permission required to read this folder. Tap \"1. Grant Storage\".");
            launcherStatus.setTextColor(0xFFFFCA66);
            playButton.setEnabled(false);
            playButton.setAlpha(0.4f);
            return;
        }

        selectedGameDir = resolveGameSubfolder(selectedGameDir);
        launcherPath.setText("Folder: " + selectedGameDir.getPath());
        String error = GameFolder.validate(selectedGameDir);
        if (error == null) {
            launcherStatus.setText("✓ Valid Battle Realms: Zen Edition folder ready (in-place, zero copy).");
            launcherStatus.setTextColor(0xFF7CE88B);
            playButton.setEnabled(true);
            playButton.setAlpha(1.0f);
        } else {
            launcherStatus.setText("Cannot use game folder — " + error);
            launcherStatus.setTextColor(0xFFFF7A7A);
            playButton.setEnabled(false);
            playButton.setAlpha(0.4f);
        }
    }

    private File autoDetectGameDir() {
        File extStorage = Environment.getExternalStorageDirectory();
        File[] candidates = new File[]{
            new File(extStorage, "BattleRealms"),
            new File(extStorage, "Battle Realms"),
            new File(extStorage, "Battle Realms Zen Edition"),
            new File(extStorage, "Games/BattleRealms"),
            new File(extStorage, "Games/Battle Realms"),
            new File(extStorage, "Download/BattleRealms"),
            new File(extStorage, "Download/Battle Realms"),
            new File(getExternalFilesDir(null), "game"),
            new File(getFilesDir(), "game")
        };
        for (File dir : candidates) {
            if (hasGameFolderAccess(dir) && GameFolder.validate(dir) == null) {
                return dir;
            }
        }
        return null;
    }

    private static File resolveGameSubfolder(File dir) {
        if (dir == null || !dir.isDirectory()) return dir;
        if (GameFolder.findExecutable(dir) != null) return dir;
        File[] children = dir.listFiles();
        if (children == null) return dir;
        for (File child : children) {
            if (child.isDirectory() && GameFolder.findExecutable(child) != null) {
                return child;
            }
        }
        return dir;
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQ_STORAGE_PERM) {
            refreshLauncherUi();
        }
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
        if (!bundledApk && !readyToBoot) {
            refreshLauncherUi();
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
        File externalDir = bundledApk ? null : selectedGameDir;
        new Thread(() -> boot(context, bundledApk, externalDir, profileBoot, auditDraws, traceTouch),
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
        if (!resumed || !surfaceReady || !readyToBoot) return false;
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
            launcher.setPadding(left, top, right, bottom);
            if (hudOverlay != null) hudOverlay.setSafeInsets(left, top, right, bottom);
            nativeSetTouchLayout(left, top, right, bottom,
                    getResources().getDisplayMetrics().density);
            return insets;
        });
    }

    @android.annotation.TargetApi(Build.VERSION_CODES.S)
    private static int cornerMargin(RoundedCorner corner) {
        return corner == null ? 0 : (int)Math.ceil(corner.getRadius() * 0.2928932188);
    }

    private static boolean hasBundledGameAssets(Context context) {
        try (ZipFile apk = new ZipFile(context.getApplicationInfo().sourceDir)) {
            return apk.getEntry(GAME_ASSETS + GUEST_EXE) != null;
        } catch (IOException e) {
            return false;
        }
    }

    private static void boot(Context context, boolean bundled, File externalDir,
                             boolean profileBoot, boolean auditDraws, boolean traceTouch) {
        try {
            long stageStart = SystemClock.elapsedRealtime();
            File installDir;
            File runtimeDir;
            if (bundled) {
                installDir = stageAssetPrefix(context, GAME_ASSETS,
                    new File(context.getFilesDir(), "game"), "bundled-files",
                    new String[]{GUEST_EXE, STEAM_DLL, "steam_settings/configs.main.ini"});
                runtimeDir = null;
                firstBoot = !new File(installDir, "workbook.cache").isFile();
            } else {
                if (externalDir == null || !externalDir.isDirectory()) {
                    throw new IOException("No Battle Realms game folder selected");
                }
                runtimeDir = stageAssetPrefix(context, RUNTIME_ASSETS,
                    new File(context.getFilesDir(), "runtime"), "runtime-files",
                    new String[]{STEAM_DLL, "steam_settings/configs.main.ini"});
                installDir = externalDir;
                firstBoot = !new File(runtimeDir, "workbook.cache").isFile()
                    && !new File(installDir, "workbook.cache").isFile();
            }
            File exeFile = GameFolder.findExecutable(installDir);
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
