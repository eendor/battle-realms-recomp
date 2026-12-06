package org.battlerealms.recomp;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Insets;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Bundle;
import android.os.SystemClock;
import android.text.InputType;
import android.util.Log;
import android.view.Gravity;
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
import android.window.OnBackInvokedDispatcher;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Enumeration;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Loads the statically recompiled Battle Realms image and runs it.
 *
 * <p>The APK bundles the original executable. It is extracted once into the
 * app's private storage because the recompiled image maps it with mmap and
 * reads its sections in place, which needs a real file rather than an asset
 * stream.
 */
public final class BootActivity extends Activity implements SurfaceHolder.Callback {
    private static final String TAG = "recomp";
    private static final String GUEST_EXE = "Battle_Realms_F.exe";
    private static final String STEAM_DLL = "steam_api.dll";
    private static final String GAME_ASSETS = "assets/game/";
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

    private static native void nativeSetSurface(Surface surface);
    private static native void nativeSetActive(boolean active);
    private static native void nativeSetTouchLayout(int left, int top, int right, int bottom,
                                                    float density);
    private static native void nativeTouch(int action, int count, float x, float y,
                                           float x2, float y2, long timeMs);
    private static native void nativeBack();
    private static native void nativeKey(int kind, int ch);
    private static native int nativeTextInputSerial();
    private static native boolean nativeHasGuestFrame();
    private static native String nativeBoot(String exePath, String installDir,
                                              boolean profileBoot, boolean auditDraws,
                                              boolean traceTouch);

    private TextView output;
    private TextView loadingLabel;
    private FrameLayout loading;
    private ScrollView status;
    private TextInputSink textInputSink;
    private int lastTextSerial;
    private boolean surfaceReady;
    private boolean resumed;
    private WifiManager.MulticastLock lanLock;

    private final Runnable refreshStatus = new Runnable() {
        @Override
        public void run() {
            String report = sessionReport;
            if (report != null) {
                if (report.contains("detail: ExitProcess(0)")) {
                    finishAndRemoveTask();
                    System.exit(0);
                    return;
                }
                hideSoftKeyboard();
                loading.setVisibility(View.GONE);
                output.setText(report);
                status.setVisibility(View.VISIBLE);
                return;
            }
            if (nativeHasGuestFrame()) {
                loading.setVisibility(View.GONE);
                syncSoftKeyboard();
            } else if (filesReady) {
                String target = firstBoot
                    ? "Loading Battle Realms…\nFirst launch may take a moment"
                    : "Loading Battle Realms…";
                if (!target.equals(loadingLabel.getText().toString())) {
                    loadingLabel.setText(target);
                }
            }
            status.postDelayed(this, 100);
        }
    };

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);

        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            WindowManager.LayoutParams layout = getWindow().getAttributes();
            layout.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(layout);
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            getWindow().setDecorFitsSystemWindows(false);
        }

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        SurfaceView surface = new SurfaceView(this);
        surface.getHolder().addCallback(this);
        surface.setOnTouchListener(this::onSurfaceTouch);
        root.addView(surface, new FrameLayout.LayoutParams(-1, -1));
        textInputSink = new TextInputSink(this);
        root.addView(textInputSink, new FrameLayout.LayoutParams(1, 1));
        addLoadingScreen(root);

        output = new TextView(this);
        output.setTextColor(Color.WHITE);
        output.setTextSize(13f);
        output.setTypeface(android.graphics.Typeface.MONOSPACE);
        status = new ScrollView(this);
        status.setBackgroundColor(Color.BLACK);
        status.setVisibility(View.GONE);
        status.addView(output);
        root.addView(status, new FrameLayout.LayoutParams(-1, -1));
        applySafeInsets(root);
        setContentView(root);
        hideSystemBars();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::handleBack);
        }
    }

    private void handleBack() {
        if (sessionReport != null) {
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
        if (lastTextSerial != 0 && forwardKeyEvent(event)) {
            return true;
        }
        return super.dispatchKeyEvent(event);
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
        root.addView(loading, new FrameLayout.LayoutParams(-1, -1));
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        WifiManager wifi = getApplicationContext().getSystemService(WifiManager.class);
        if (wifi != null) {
            lanLock = wifi.createMulticastLock("Battle Realms LAN");
            lanLock.acquire();
        }
        nativeSetActive(surfaceReady);
        refreshStatus.run();
    }

    @Override
    protected void onPause() {
        resumed = false;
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
        if (!guestStarted) {
            guestStarted = true;
            Context context = getApplicationContext();
            boolean debug = (context.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0;
            boolean profileBoot = debug && getIntent().getBooleanExtra("profile_boot", false);
            boolean auditDraws = debug && getIntent().getBooleanExtra("audit_draws", false);
            boolean traceTouch = debug && getIntent().getBooleanExtra("trace_touch", false);
            new Thread(() -> boot(context, profileBoot, auditDraws, traceTouch), "guest-boot").start();
        }
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        surfaceReady = false;
        nativeSetActive(false);
        nativeSetSurface(null);
    }

    private boolean onSurfaceTouch(View view, MotionEvent event) {
        if (!resumed || !surfaceReady) return false;
        int count = event.getPointerCount();
        nativeTouch(event.getActionMasked(), count, event.getX(), event.getY(),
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
            nativeSetTouchLayout(left, top, right, bottom,
                    getResources().getDisplayMetrics().density);
            return insets;
        });
    }

    private static int cornerMargin(RoundedCorner corner) {
        // Offset each edge by r - r/sqrt(2) to put the corner inside the arc.
        return corner == null ? 0 : (int)Math.ceil(corner.getRadius() * 0.2928932188);
    }

    private static void boot(Context context, boolean profileBoot, boolean auditDraws, boolean traceTouch) {
        try {
            long stageStart = SystemClock.elapsedRealtime();
            File installDir = stageAssets(context);
            Log.i(TAG, "Boot asset-staging " + (SystemClock.elapsedRealtime() - stageStart) + "ms");
            filesReady = true;
            sessionReport = nativeBoot(new File(installDir, GUEST_EXE).getPath(), installDir.getPath(),
                                        profileBoot, auditDraws, traceTouch);
            Log.i(TAG, sessionReport);
        } catch (IOException e) {
            Log.e(TAG, "staging failed", e);
            sessionReport = "Could not prepare the bundled game:\n" + e.getMessage();
        }
    }

    private static File stageAssets(Context context) throws IOException {
        File installDir = new File(context.getFilesDir(), "game");
        if (!installDir.isDirectory() && !installDir.mkdirs()) {
            throw new IOException("cannot create " + installDir);
        }
        SharedPreferences files = context.getSharedPreferences("bundled-files", MODE_PRIVATE);
        long apkUpdated = 0;
        try {
            PackageInfo pkg = context.getPackageManager().getPackageInfo(context.getPackageName(), 0);
            apkUpdated = pkg.lastUpdateTime;
        } catch (PackageManager.NameNotFoundException ignored) {
        }
        if (apkUpdated != 0 && files.getLong("__apk_last_update__", 0) == apkUpdated
                && new File(installDir, GUEST_EXE).isFile()
                && new File(installDir, STEAM_DLL).isFile()) {
            firstBoot = !new File(installDir, "workbook.cache").isFile();
            return installDir;
        }
        firstBoot = true;
        String root = installDir.getCanonicalPath() + File.separator;
        SharedPreferences.Editor metadata = files.edit();
        int count = 0;
        long total = 0;
        try (ZipFile apk = new ZipFile(context.getApplicationInfo().sourceDir)) {
            for (String required : new String[]{GUEST_EXE, STEAM_DLL,
                    "steam_settings/configs.main.ini"}) {
                if (apk.getEntry(GAME_ASSETS + required) == null) {
                    throw new IOException("The APK is missing " + required);
                }
            }
            Enumeration<? extends ZipEntry> entries = apk.entries();
            byte[] buffer = new byte[256 * 1024];
            while (entries.hasMoreElements()) {
                ZipEntry entry = entries.nextElement();
                if (entry.isDirectory() || !entry.getName().startsWith(GAME_ASSETS)) continue;
                String name = entry.getName().substring(GAME_ASSETS.length());
                File target = new File(installDir, name);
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
        Log.i(TAG, "Bundled game ready: " + count + " files, " + total + " bytes");
        return installDir;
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
