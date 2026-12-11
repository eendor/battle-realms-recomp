package org.battlerealms.recomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.GridLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * In-game customizable scrollable / floating shortcut & control-group HUD.
 * Shown only while inside an active match (bit 31 of native HUD state).
 */
final class ShortcutHudOverlay {
    interface Actions {
        void onGroupTap(int slot);
        void onGroupHold(int slot);
        void onHotkey(int hotkeyId);
        void onOrderModsChanged(int mods);
        void onMapRotationChanged(boolean enabled);
        void onDisplaySettings();
        void onFpsSettingsChanged();
    }

    static final int MOD_SHIFT = 0x03; // Run / Walk override
    static final int MOD_CTRL  = 0x0C; // Queue Waypoints / Chained Orders
    static final int MOD_ALT   = 0x30; // Attack-Move

    private static final String PREFS = "recomp_hud_prefs";
    private static final String KEY_ENABLED_IDS = "enabled_ids";
    private static final String KEY_FLOATING = "floating_mode";
    private static final String KEY_COLUMNS = "columns";
    private static final String KEY_SIZE = "btn_size";       // 0=Small, 1=Medium, 2=Large
    private static final String KEY_OPACITY = "opacity_idx"; // 0=45%, 1=70%, 2=90%
    private static final String KEY_FLOAT_X = "float_x";
    private static final String KEY_FLOAT_Y = "float_y";
    private static final String KEY_COLLAPSED = "collapsed";
    private static final String KEY_MAP_ROTATION = "map_rotation";
    private static final String KEY_MIGRATED_ESC = "migrated_esc_v1";

    static boolean loadMapRotationEnabled(Context ctx) {
        return ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY_MAP_ROTATION, true);
    }

    private static final int KIND_GROUP = 1;
    private static final int KIND_MOD = 2;
    private static final int KIND_HOTKEY = 3;

    private static final class ShortcutDef {
        final String id;
        final String keyLabel;
        final String subLabel;
        final String menuLabel;
        final int kind;
        final int code;
        final boolean defaultOn;

        ShortcutDef(String id, String keyLabel, String subLabel, String menuLabel,
                    int kind, int code, boolean defaultOn) {
            this.id = id;
            this.keyLabel = keyLabel;
            this.subLabel = subLabel;
            this.menuLabel = menuLabel;
            this.kind = kind;
            this.code = code;
            this.defaultOn = defaultOn;
        }
    }

    private static final ShortcutDef[] ALL_SHORTCUTS = {
        // Quick Menu
        new ShortcutDef("hk_esc", "ESC", "MENU", "ESC — Open In-Game Menu", KIND_HOTKEY, 29, true),

        // Smart Control Groups C1..C9, C0
        new ShortcutDef("c1", "C1", "GRP", "C1 — Control Group 1", KIND_GROUP, 0, true),
        new ShortcutDef("c2", "C2", "GRP", "C2 — Control Group 2", KIND_GROUP, 1, true),
        new ShortcutDef("c3", "C3", "GRP", "C3 — Control Group 3", KIND_GROUP, 2, true),
        new ShortcutDef("c4", "C4", "GRP", "C4 — Control Group 4", KIND_GROUP, 3, true),
        new ShortcutDef("c5", "C5", "GRP", "C5 — Control Group 5", KIND_GROUP, 4, true),
        new ShortcutDef("c6", "C6", "GRP", "C6 — Control Group 6", KIND_GROUP, 5, true),
        new ShortcutDef("c7", "C7", "GRP", "C7 — Control Group 7", KIND_GROUP, 6, true),
        new ShortcutDef("c8", "C8", "GRP", "C8 — Control Group 8", KIND_GROUP, 7, true),
        new ShortcutDef("c9", "C9", "GRP", "C9 — Control Group 9", KIND_GROUP, 8, true),
        new ShortcutDef("c0", "C0", "GRP", "C0 — Control Group 0", KIND_GROUP, 9, true),

        // Order Modifiers (toggleable)
        new ShortcutDef("mod_ctrl",  "QUE", "CTRL", "CTRL — Queue Waypoints / Chained Rally", KIND_MOD, MOD_CTRL, true),
        new ShortcutDef("mod_alt",   "AMV", "ALT",  "ALT — Attack-Move Modifier", KIND_MOD, MOD_ALT, true),
        new ShortcutDef("mod_shift", "RUN", "SHF",  "SHIFT — Run / Walk Toggle", KIND_MOD, MOD_SHIFT, true),

        // Official Battle Realms Keyboard Shortcuts
        new ShortcutDef("hk_b",   "B",   "GEAR", "B — Toggle Battle Gear", KIND_HOTKEY, 1, true),
        new ShortcutDef("hk_f",   "F",   "FRCE", "F — Force Attack", KIND_HOTKEY, 2, true),
        new ShortcutDef("hk_g",   "G",   "GRD",  "G — Guard", KIND_HOTKEY, 3, true),
        new ShortcutDef("hk_s",   "S",   "STOP", "S — Stop", KIND_HOTKEY, 4, true),
        new ShortcutDef("hk_n",   "N",   "HOLD", "N — Stand Ground", KIND_HOTKEY, 5, true),
        new ShortcutDef("hk_o",   "O",   "PASV", "O — Passive Stance", KIND_HOTKEY, 6, false),
        new ShortcutDef("hk_d",   "D",   "DSMT", "D — Dismount Horse", KIND_HOTKEY, 7, false),
        new ShortcutDef("hk_r",   "R",   "REP",  "R — Repair Building", KIND_HOTKEY, 8, true),
        new ShortcutDef("hk_w",   "W",   "WTR",  "W — Water Rice", KIND_HOTKEY, 9, true),
        new ShortcutDef("hk_i",   "I",   "IDLE", "I — Cycle Idle Peasant", KIND_HOTKEY, 10, true),
        new ShortcutDef("hk_ci",  "CI",  "ALLI", "Ctrl+I — Select All Idle Peasants", KIND_HOTKEY, 11, false),
        new ShortcutDef("hk_h",   "H",   "HUT",  "H — Cycle Peasant Huts", KIND_HOTKEY, 12, true),
        new ShortcutDef("hk_sa",  "SA",  "ALL",  "Shift+A — All Units on Screen", KIND_HOTKEY, 13, true),
        new ShortcutDef("hk_sc",  "SC",  "CMBT", "Shift+C — All Combat on Screen", KIND_HOTKEY, 14, true),
        new ShortcutDef("hk_m",   "M",   "ALRT", "M — Combat Alert", KIND_HOTKEY, 15, true),
        new ShortcutDef("hk_e",   "E",   "FIRE", "E — Fire Alert", KIND_HOTKEY, 16, false),
        new ShortcutDef("hk_spc", "SPC", "MSG",  "Space — Last Message Alert", KIND_HOTKEY, 17, false),
        new ShortcutDef("hk_ctr", "CTR", "CAM",  "Bksp — Center Selected", KIND_HOTKEY, 18, true),
        new ShortcutDef("hk_t",   "T",   "TECH", "T — Tech Tree", KIND_HOTKEY, 19, false),
        new ShortcutDef("hk_p",   "P",   "PAUS", "P — Pause Game", KIND_HOTKEY, 20, true),
        new ShortcutDef("hk_v",   "V",   "AUTO", "V — Auto Peasant Creation", KIND_HOTKEY, 21, false),
        new ShortcutDef("hk_u",   "U",   "CNCL", "U — Cancel Training", KIND_HOTKEY, 22, false),
        new ShortcutDef("hk_sd",  "SD",  "DEMO", "Shift+D — Demolish Building", KIND_HOTKEY, 23, false),
        new ShortcutDef("hk_q",   "Q",   "TC1",  "Q — Buy Technique 1", KIND_HOTKEY, 26, false),
        new ShortcutDef("hk_a",   "A",   "TC2",  "A — Buy Technique 2", KIND_HOTKEY, 27, false),
        new ShortcutDef("hk_z",   "Z",   "TC3",  "Z — Buy Technique 3", KIND_HOTKEY, 28, false),
        new ShortcutDef("hk_qs",  "QS",  "SAVE", "Shift+S — Quick Save", KIND_HOTKEY, 24, false),
        new ShortcutDef("hk_ql",  "QL",  "LOAD", "Shift+L — Quick Load", KIND_HOTKEY, 25, false),
    };

    private final Activity activity;
    private final Actions actions;
    private final SharedPreferences prefs;
    private final FrameLayout root;

    private final LinearLayout panel;
    private final LinearLayout headerRow;
    private final TextView collapseTab;
    private final ScrollView scrollView;
    private final GridLayout buttonGrid;

    private final Map<String, View> buttonViews = new HashMap<>();
    private final Map<String, TextView> keyTextViews = new HashMap<>();
    private final Map<String, TextView> subTextViews = new HashMap<>();

    private final Set<String> enabledIds = new HashSet<>();

    // Enabled commands are shown in pages so related groups stay together.
    // Swipe horizontally on the panel, or tap the page label, to move on.
    private static final int PAGE_SIZE = 8;
    private int page;
    private int pageCount = 1;
    private float swipeStartX;
    private float swipeStartY;
    private boolean floatingMode;
    private int columns = 1;
    private int sizeIdx = 1;
    private int opacityIdx = 1;
    private float floatX = -1f;
    private float floatY = -1f;
    private boolean collapsed;
    private boolean mapRotationEnabled = true;
    private int activeMods;
    private int lastHudState = Integer.MIN_VALUE;
    private boolean worldVisible;
    private int safeLeft, safeTop, safeRight, safeBottom;

    ShortcutHudOverlay(Activity activity, FrameLayout root, Actions actions) {
        this.activity = activity;
        this.root = root;
        this.actions = actions;
        this.prefs = activity.getSharedPreferences(PREFS, Context.MODE_PRIVATE);

        loadPrefs();

        panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setGravity(Gravity.CENTER_HORIZONTAL);
        panel.setVisibility(View.GONE);
        panel.setPadding(dp(3), dp(3), dp(3), dp(3));

        headerRow = new LinearLayout(activity);
        headerRow.setOrientation(LinearLayout.VERTICAL);
        headerRow.setGravity(Gravity.CENTER_HORIZONTAL);

        scrollView = new ScrollView(activity);
        scrollView.setVerticalScrollBarEnabled(false);
        scrollView.setOverScrollMode(View.OVER_SCROLL_NEVER);

        buttonGrid = new GridLayout(activity);
        scrollView.addView(buttonGrid, new FrameLayout.LayoutParams(-2, -2));

        LinearLayout.LayoutParams hdrLp = new LinearLayout.LayoutParams(-2, -2);
        hdrLp.gravity = Gravity.CENTER_HORIZONTAL;
        panel.addView(headerRow, hdrLp);
        LinearLayout.LayoutParams scrollLp = new LinearLayout.LayoutParams(-2, -2);
        scrollLp.gravity = Gravity.CENTER_HORIZONTAL;
        scrollLp.topMargin = dp(3);
        panel.addView(scrollView, scrollLp);

        collapseTab = new TextView(activity);
        collapseTab.setText("▶");
        collapseTab.setTextColor(0xFFE8C67A);
        collapseTab.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        collapseTab.setTypeface(Typeface.DEFAULT_BOLD);
        collapseTab.setGravity(Gravity.CENTER);
        collapseTab.setVisibility(View.GONE);
        collapseTab.setOnClickListener(v -> {
            collapsed = false;
            savePrefs();
            applyVisibility();
        });

        panel.setOnTouchListener(this::onPanelSwipe);
        root.addView(panel, new FrameLayout.LayoutParams(-2, -2));
        root.addView(collapseTab, new FrameLayout.LayoutParams(dp(24), dp(48)));

        rebuildUi();
        actions.onMapRotationChanged(mapRotationEnabled);
    }

    void setSafeInsets(int left, int top, int right, int bottom) {
        safeLeft = left;
        safeTop = top;
        safeRight = right;
        safeBottom = bottom;
        applyLayoutPosition();
    }

    void updateState(int hudState) {
        boolean inWorld = (hudState & (1 << 31)) != 0;
        boolean paused = inWorld && (hudState & (1 << 21)) != 0;
        if (paused && collapsed) {
            collapsed = false;
            applyVisibility();
        }
        if (inWorld != worldVisible) {
            worldVisible = inWorld;
            if (!inWorld && activeMods != 0) {
                activeMods = 0;
                actions.onOrderModsChanged(0);
            }
            applyVisibility();
        }
        if (!inWorld) {
            lastHudState = hudState;
            return;
        }
        if (hudState != lastHudState) {
            lastHudState = hudState;
            refreshButtonStyles(hudState);
        }
    }

    private void applyVisibility() {
        if (!worldVisible) {
            panel.setVisibility(View.GONE);
            collapseTab.setVisibility(View.GONE);
            return;
        }
        if (collapsed) {
            panel.setVisibility(View.GONE);
            collapseTab.setVisibility(View.VISIBLE);
        } else {
            collapseTab.setVisibility(View.GONE);
            panel.setVisibility(View.VISIBLE);
        }
        applyLayoutPosition();
    }

    private void rebuildUi() {
        float alpha = opacityIdx == 0 ? 0.48f : (opacityIdx == 2 ? 0.92f : 0.74f);
        panel.setAlpha(alpha);
        collapseTab.setAlpha(Math.min(0.9f, alpha + 0.12f));

        GradientDrawable panelBg = new GradientDrawable();
        panelBg.setColor(0xD80E1016);
        panelBg.setCornerRadius(dp(8));
        panelBg.setStroke(dp(1), 0x88C8A252);
        panel.setBackground(panelBg);

        GradientDrawable tabBg = new GradientDrawable();
        tabBg.setColor(0xCC12141C);
        tabBg.setCornerRadii(new float[] {0, 0, dp(8), dp(8), dp(8), dp(8), 0, 0});
        tabBg.setStroke(dp(1), 0xAAC8A252);
        collapseTab.setBackground(tabBg);

        int colCount = floatingMode ? Math.max(1, Math.min(3, columns)) : 1;

        headerRow.removeAllViews();
        int hdrBtnSize = dp(sizeIdx == 0 ? 20 : 23);
        int hdrGap = dp(2);

        LinearLayout topHdr = new LinearLayout(activity);
        topHdr.setOrientation(LinearLayout.HORIZONTAL);
        topHdr.setGravity(Gravity.CENTER);

        topHdr.addView(makeHeaderButton("◀", v -> {
            collapsed = true;
            savePrefs();
            applyVisibility();
        }), makeHeaderLp(hdrBtnSize, hdrGap));

        if (floatingMode && colCount >= 2) {
            TextView dragHandle = makeHeaderButton("✥", null);
            attachDragListener(dragHandle);
            topHdr.addView(dragHandle, makeHeaderLp(hdrBtnSize, hdrGap));
        }

        topHdr.addView(makeHeaderButton("⚙", v -> showCustomizeDialog()), makeHeaderLp(hdrBtnSize, 0));
        headerRow.addView(topHdr, new LinearLayout.LayoutParams(-2, -2));

        List<ShortcutDef> enabled = new ArrayList<>();
        for (ShortcutDef def : ALL_SHORTCUTS) {
            if (enabledIds.contains(def.id)) enabled.add(def);
        }
        pageCount = Math.max(1, (enabled.size() + PAGE_SIZE - 1) / PAGE_SIZE);
        page = Math.max(0, Math.min(pageCount - 1, page));
        if (pageCount > 1) {
            TextView pageLabel = makeHeaderButton((page + 1) + "/" + pageCount, v -> {
                page = (page + 1) % pageCount;
                rebuildUi();
            });
            headerRow.addView(pageLabel, new LinearLayout.LayoutParams(-2, dp(16)));
        }

        if (floatingMode && colCount == 1) {
            TextView dragHandle = makeHeaderButton("✥", null);
            attachDragListener(dragHandle);
            LinearLayout.LayoutParams dragLp = new LinearLayout.LayoutParams(hdrBtnSize * 2 + hdrGap, dp(20));
            dragLp.topMargin = dp(2);
            dragLp.gravity = Gravity.CENTER_HORIZONTAL;
            headerRow.addView(dragHandle, dragLp);
        }

        buttonGrid.removeAllViews();
        buttonViews.clear();
        keyTextViews.clear();
        subTextViews.clear();

        buttonGrid.setColumnCount(colCount);

        int btnW = dp(sizeIdx == 0 ? 36 : (sizeIdx == 2 ? 50 : 42));
        int btnH = dp(sizeIdx == 0 ? 32 : (sizeIdx == 2 ? 44 : 38));
        int gap = dp(3);

        int from = page * PAGE_SIZE;
        int to = Math.min(enabled.size(), from + PAGE_SIZE);
        for (ShortcutDef def : enabled.subList(from, to)) {
            View btn = createShortcutButton(def, btnW, btnH);
            GridLayout.LayoutParams glp = new GridLayout.LayoutParams();
            glp.width = btnW;
            glp.height = btnH;
            glp.setMargins(gap / 2, gap / 2, gap / 2, gap / 2);
            buttonGrid.addView(btn, glp);
            buttonViews.put(def.id, btn);
        }

        applyLayoutPosition();
        if (lastHudState != Integer.MIN_VALUE) {
            refreshButtonStyles(lastHudState);
        }
    }

    private boolean onPanelSwipe(View v, MotionEvent e) {
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                swipeStartX = e.getX();
                swipeStartY = e.getY();
                break;
            case MotionEvent.ACTION_UP: {
                float dx = e.getX() - swipeStartX;
                float dy = e.getY() - swipeStartY;
                if (Math.abs(dx) > dp(48) && Math.abs(dx) > 2 * Math.abs(dy)) {
                    int next = Math.max(0, Math.min(pageCount - 1, page + (dx < 0 ? 1 : -1)));
                    if (next != page) {
                        page = next;
                        rebuildUi();
                    }
                }
                break;
            }
            default:
                break;
        }
        // Return false so button taps still reach their children.
        return false;
    }

    private LinearLayout.LayoutParams makeHeaderLp(int size, int rightMargin) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(size, size);
        lp.rightMargin = rightMargin;
        return lp;
    }

    private TextView makeHeaderButton(String label, View.OnClickListener click) {
        TextView tv = new TextView(activity);
        tv.setText(label);
        tv.setTextColor(0xFFE8C67A);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setGravity(Gravity.CENTER);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xFF1C202B);
        bg.setCornerRadius(dp(5));
        bg.setStroke(dp(1), 0x66C8A252);
        tv.setBackground(bg);
        if (click != null) tv.setOnClickListener(click);
        return tv;
    }

    private View createShortcutButton(ShortcutDef def, int w, int h) {
        LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER);
        box.setClickable(true);
        box.setLongClickable(def.kind == KIND_GROUP);

        TextView keyTv = new TextView(activity);
        keyTv.setText(def.keyLabel);
        keyTv.setTypeface(Typeface.DEFAULT_BOLD);
        keyTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, sizeIdx == 0 ? 11f : (sizeIdx == 2 ? 14f : 12.5f));
        keyTv.setGravity(Gravity.CENTER);
        keyTv.setIncludeFontPadding(false);

        TextView subTv = new TextView(activity);
        subTv.setText(def.subLabel);
        subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, sizeIdx == 0 ? 6.5f : (sizeIdx == 2 ? 8.5f : 7.5f));
        subTv.setGravity(Gravity.CENTER);
        subTv.setIncludeFontPadding(false);

        box.addView(keyTv);
        box.addView(subTv);
        keyTextViews.put(def.id, keyTv);
        subTextViews.put(def.id, subTv);

        styleButton(box, keyTv, subTv, def, false, false, false);

        box.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
            if (def.kind == KIND_GROUP) {
                actions.onGroupTap(def.code);
            } else if (def.kind == KIND_MOD) {
                activeMods ^= def.code;
                actions.onOrderModsChanged(activeMods);
                refreshButtonStyles(lastHudState == Integer.MIN_VALUE ? 0 : lastHudState);
            } else {
                actions.onHotkey(def.code);
                flashButton(box, def);
            }
        });

        if (def.kind == KIND_GROUP) {
            box.setOnLongClickListener(v -> {
                v.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
                actions.onGroupHold(def.code);
                return true;
            });
        }
        return box;
    }

    private void flashButton(View box, ShortcutDef def) {
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xE8D49A3A);
        bg.setCornerRadius(dp(6));
        bg.setStroke(dp(1), 0xFFFFF0B8);
        box.setBackground(bg);
        box.postDelayed(() -> {
            if (lastHudState != Integer.MIN_VALUE) refreshButtonStyles(lastHudState);
            else styleButton(box, keyTextViews.get(def.id), subTextViews.get(def.id), def, false, false, false);
        }, 120);
    }

    private void refreshButtonStyles(int hudState) {
        int occupied = hudState & 0x3FF;
        int selected = ((hudState >> 12) & 0xF) - 1;
        boolean paused = (hudState & (1 << 21)) != 0;
        for (ShortcutDef def : ALL_SHORTCUTS) {
            View box = buttonViews.get(def.id);
            if (box == null) continue;
            TextView keyTv = keyTextViews.get(def.id);
            TextView subTv = subTextViews.get(def.id);
            if (def.kind == KIND_GROUP) {
                boolean occ = (occupied & (1 << def.code)) != 0;
                boolean sel = (selected == def.code);
                styleButton(box, keyTv, subTv, def, occ, sel, false);
            } else if (def.kind == KIND_MOD) {
                boolean active = (activeMods & def.code) != 0;
                styleButton(box, keyTv, subTv, def, false, false, active);
            } else if (def.kind == KIND_HOTKEY && def.code == 20) {
                if (keyTv != null) keyTv.setText(paused ? "▶" : def.keyLabel);
                if (subTv != null) subTv.setText(paused ? "RESM" : def.subLabel);
                styleButton(box, keyTv, subTv, def, false, false, paused);
            } else {
                styleButton(box, keyTv, subTv, def, false, false, false);
            }
        }
    }

    private void styleButton(View box, TextView keyTv, TextView subTv, ShortcutDef def,
                             boolean occupied, boolean selected, boolean modActive) {
        GradientDrawable bg = new GradientDrawable();
        bg.setCornerRadius(dp(6));
        if (selected || modActive) {
            bg.setColor(0xE8D49A3A);
            bg.setStroke(dp(1), 0xFFFFF0B8);
            if (keyTv != null) keyTv.setTextColor(0xFF101010);
            if (subTv != null) subTv.setTextColor(0xFF282010);
        } else if (occupied) {
            bg.setColor(0xCC261E11);
            bg.setStroke(dp(1), 0xFFD9A441);
            if (keyTv != null) keyTv.setTextColor(0xFFFFDF9A);
            if (subTv != null) subTv.setTextColor(0xFFD0B272);
        } else if (def.kind == KIND_GROUP) {
            bg.setColor(0x9912141B);
            bg.setStroke(dp(1), 0xFF3E4250);
            if (keyTv != null) keyTv.setTextColor(0xFF9EA2AE);
            if (subTv != null) subTv.setTextColor(0xFF6A6E7A);
        } else if (def.kind == KIND_MOD) {
            bg.setColor(0xB8181D2B);
            bg.setStroke(dp(1), 0xFF566B8E);
            if (keyTv != null) keyTv.setTextColor(0xFFD6E4FF);
            if (subTv != null) subTv.setTextColor(0xFF8EA8D6);
        } else {
            bg.setColor(0xB8171820);
            bg.setStroke(dp(1), 0xFF4F5466);
            if (keyTv != null) keyTv.setTextColor(0xFFE6E6EC);
            if (subTv != null) subTv.setTextColor(0xFFA0A4B2);
        }
        box.setBackground(bg);
    }

    private void applyLayoutPosition() {
        int screenW = root.getWidth() > 0 ? root.getWidth() : activity.getResources().getDisplayMetrics().widthPixels;
        int screenH = root.getHeight() > 0 ? root.getHeight() : activity.getResources().getDisplayMetrics().heightPixels;
        int maxScrollH = Math.max(dp(120), (int) ((screenH - safeTop - safeBottom) * 0.62f));
        LinearLayout.LayoutParams slp = (LinearLayout.LayoutParams) scrollView.getLayoutParams();
        if (slp != null) {
            slp.height = LinearLayout.LayoutParams.WRAP_CONTENT;
            scrollView.setLayoutParams(slp);
        }
        panel.post(() -> {
            int curH = scrollView.getHeight();
            if (curH > maxScrollH) {
                LinearLayout.LayoutParams lp2 = (LinearLayout.LayoutParams) scrollView.getLayoutParams();
                if (lp2 != null && lp2.height != maxScrollH) {
                    lp2.height = maxScrollH;
                    scrollView.setLayoutParams(lp2);
                }
            }
            clampFloatingPosition();
        });

        FrameLayout.LayoutParams tabLp = (FrameLayout.LayoutParams) collapseTab.getLayoutParams();
        tabLp.gravity = Gravity.LEFT | Gravity.CENTER_VERTICAL;
        tabLp.leftMargin = safeLeft;
        collapseTab.setLayoutParams(tabLp);

        FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) panel.getLayoutParams();
        if (floatingMode) {
            lp.gravity = Gravity.TOP | Gravity.LEFT;
            lp.leftMargin = 0;
            lp.topMargin = 0;
            panel.setLayoutParams(lp);
            if (floatX < 0 || floatY < 0) {
                floatX = safeLeft + dp(8);
                floatY = safeTop + Math.max(dp(12), (screenH - safeTop - safeBottom) / 6f);
            }
            panel.setTranslationX(floatX);
            panel.setTranslationY(floatY);
            clampFloatingPosition();
        } else {
            lp.gravity = Gravity.LEFT | Gravity.CENTER_VERTICAL;
            lp.leftMargin = safeLeft + dp(4);
            lp.topMargin = 0;
            panel.setLayoutParams(lp);
            panel.setTranslationX(0f);
            panel.setTranslationY(0f);
        }
    }

    private void clampFloatingPosition() {
        if (!floatingMode) return;
        int screenW = root.getWidth() > 0 ? root.getWidth() : activity.getResources().getDisplayMetrics().widthPixels;
        int screenH = root.getHeight() > 0 ? root.getHeight() : activity.getResources().getDisplayMetrics().heightPixels;
        int pw = panel.getWidth() > 0 ? panel.getWidth() : dp(64);
        int ph = panel.getHeight() > 0 ? panel.getHeight() : dp(180);
        float minX = safeLeft + dp(2);
        float maxX = Math.max(minX, screenW - safeRight - pw - dp(2));
        float minY = safeTop + dp(2);
        float maxY = Math.max(minY, screenH - safeBottom - ph - dp(2));
        floatX = Math.max(minX, Math.min(maxX, floatX));
        floatY = Math.max(minY, Math.min(maxY, floatY));
        panel.setTranslationX(floatX);
        panel.setTranslationY(floatY);
    }

    private void attachDragListener(View handle) {
        final float[] drag = new float[4];
        handle.setOnTouchListener((v, ev) -> {
            switch (ev.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    drag[0] = ev.getRawX();
                    drag[1] = ev.getRawY();
                    drag[2] = panel.getTranslationX();
                    drag[3] = panel.getTranslationY();
                    return true;
                case MotionEvent.ACTION_MOVE:
                    floatX = drag[2] + (ev.getRawX() - drag[0]);
                    floatY = drag[3] + (ev.getRawY() - drag[1]);
                    clampFloatingPosition();
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    savePrefs();
                    return true;
                default:
                    return false;
            }
        });
    }

    void showCustomizeDialog() {
        String[] sizeNames = {"Small", "Medium", "Large"};
        String[] opNames = {"45%", "70%", "90%"};
        String[] items = {
            "Choose Visible Buttons (" + enabledIds.size() + "/" + ALL_SHORTCUTS.length + ")",
            "Mode: " + (floatingMode ? "Floating Draggable (" + columns + " col)" : "Left Scrollable Rail"),
            "Button Size: " + sizeNames[sizeIdx],
            "Opacity: " + opNames[opacityIdx],
            "Two-Finger Map Rotation: " + (mapRotationEnabled ? "ON" : "OFF"),
            "Display mode",
            "FPS limit: " + DisplaySettingsActivity.fpsLimitLabel(DisplaySettingsActivity.fpsLimit(activity)),
            "FPS counter: " + (DisplaySettingsActivity.fpsCounterEnabled(activity) ? "ON" : "OFF"),
            "Online PvP (Beta): " + OnlinePvp.statusShort(activity),
            "Reset HUD to Defaults"
        };
        new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Customize Shortcut HUD")
            .setItems(items, (d, which) -> {
                switch (which) {
                    case 0:
                        showButtonPickerDialog();
                        break;
                    case 1:
                        if (!floatingMode) {
                            floatingMode = true;
                            columns = 1;
                        } else if (columns == 1) {
                            columns = 2;
                        } else {
                            floatingMode = false;
                            columns = 1;
                        }
                        savePrefs();
                        rebuildUi();
                        showCustomizeDialog();
                        break;
                    case 2:
                        sizeIdx = (sizeIdx + 1) % 3;
                        savePrefs();
                        rebuildUi();
                        showCustomizeDialog();
                        break;
                    case 3:
                        opacityIdx = (opacityIdx + 1) % 3;
                        savePrefs();
                        rebuildUi();
                        showCustomizeDialog();
                        break;
                    case 4:
                        mapRotationEnabled = !mapRotationEnabled;
                        savePrefs();
                        actions.onMapRotationChanged(mapRotationEnabled);
                        showCustomizeDialog();
                        break;
                    case 5:
                        actions.onDisplaySettings();
                        break;
                    case 6:
                        DisplaySettingsActivity.showFpsLimitPicker(activity,
                            actions::onFpsSettingsChanged, this::showCustomizeDialog);
                        break;
                    case 7:
                        DisplaySettingsActivity.setFpsCounterEnabled(activity,
                            !DisplaySettingsActivity.fpsCounterEnabled(activity));
                        actions.onFpsSettingsChanged();
                        showCustomizeDialog();
                        break;
                    case 8:
                        OnlinePvp.toggle(activity);
                        showCustomizeDialog();
                        break;
                    case 9:
                        resetDefaults();
                        rebuildUi();
                        break;
                }
            })
            .setNegativeButton("Done", null)
            .show();
    }

    private void showButtonPickerDialog() {
        String[] labels = new String[ALL_SHORTCUTS.length];
        boolean[] checked = new boolean[ALL_SHORTCUTS.length];
        for (int i = 0; i < ALL_SHORTCUTS.length; ++i) {
            labels[i] = ALL_SHORTCUTS[i].menuLabel;
            checked[i] = enabledIds.contains(ALL_SHORTCUTS[i].id);
        }
        new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("HUD Buttons (C1–C0 & Shortcuts)")
            .setMultiChoiceItems(labels, checked, (d, which, isChecked) -> {
                if (isChecked) enabledIds.add(ALL_SHORTCUTS[which].id);
                else enabledIds.remove(ALL_SHORTCUTS[which].id);
            })
            .setPositiveButton("Apply", (d, w) -> {
                savePrefs();
                rebuildUi();
            })
            .setNeutralButton("Select All", (d, w) -> {
                for (ShortcutDef def : ALL_SHORTCUTS) enabledIds.add(def.id);
                savePrefs();
                rebuildUi();
            })
            .setNegativeButton("Cancel", null)
            .show();
    }

    private void resetDefaults() {
        enabledIds.clear();
        for (ShortcutDef def : ALL_SHORTCUTS) {
            if (def.defaultOn) enabledIds.add(def.id);
        }
        floatingMode = false;
        columns = 1;
        sizeIdx = 1;
        opacityIdx = 1;
        floatX = -1f;
        floatY = -1f;
        collapsed = false;
        mapRotationEnabled = true;
        savePrefs();
        actions.onMapRotationChanged(mapRotationEnabled);
    }

    private void loadPrefs() {
        enabledIds.clear();
        Set<String> saved = prefs.getStringSet(KEY_ENABLED_IDS, null);
        if (saved == null) {
            for (ShortcutDef def : ALL_SHORTCUTS) {
                if (def.defaultOn) enabledIds.add(def.id);
            }
        } else {
            enabledIds.addAll(saved);
            if (!prefs.getBoolean(KEY_MIGRATED_ESC, false)) {
                enabledIds.add("hk_esc");
                prefs.edit()
                    .putStringSet(KEY_ENABLED_IDS, new HashSet<>(enabledIds))
                    .putBoolean(KEY_MIGRATED_ESC, true)
                    .apply();
            }
        }
        floatingMode = prefs.getBoolean(KEY_FLOATING, false);
        columns = prefs.getInt(KEY_COLUMNS, 1);
        sizeIdx = Math.max(0, Math.min(2, prefs.getInt(KEY_SIZE, 1)));
        opacityIdx = Math.max(0, Math.min(2, prefs.getInt(KEY_OPACITY, 1)));
        floatX = prefs.getFloat(KEY_FLOAT_X, -1f);
        floatY = prefs.getFloat(KEY_FLOAT_Y, -1f);
        collapsed = prefs.getBoolean(KEY_COLLAPSED, false);
        mapRotationEnabled = prefs.getBoolean(KEY_MAP_ROTATION, true);
    }

    private void savePrefs() {
        prefs.edit()
            .putStringSet(KEY_ENABLED_IDS, new HashSet<>(enabledIds))
            .putBoolean(KEY_FLOATING, floatingMode)
            .putInt(KEY_COLUMNS, columns)
            .putInt(KEY_SIZE, sizeIdx)
            .putInt(KEY_OPACITY, opacityIdx)
            .putFloat(KEY_FLOAT_X, floatX)
            .putFloat(KEY_FLOAT_Y, floatY)
            .putBoolean(KEY_COLLAPSED, collapsed)
            .putBoolean(KEY_MAP_ROTATION, mapRotationEnabled)
            .putBoolean(KEY_MIGRATED_ESC, true)
            .apply();
    }

    private int dp(int value) {
        return Math.round(value * activity.getResources().getDisplayMetrics().density);
    }
}
