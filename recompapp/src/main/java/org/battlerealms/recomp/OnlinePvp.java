package org.battlerealms.recomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.text.InputFilter;
import android.text.InputType;
import android.util.Base64;
import android.util.Log;
import android.view.Gravity;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.net.URI;
import java.net.URL;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.TimeUnit;
import javax.net.ssl.SSLSocket;
import javax.net.ssl.SSLSocketFactory;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Experimental Online PvP Virtual-LAN client (10.240.0.0/24 over WSS).
 * Uses only Android's built-in SSLSocket and HttpURLConnection (zero extra permissions).
 */
final class OnlinePvp {
    private static final String TAG = "recomp-pvp";
    private static final String PREFS = "recomp-online-pvp";
    private static final String KEY_RELAY_URL = "relay_url";
    private static final String DEFAULT_RELAY_HOST =
        "br-pvp-relay" + "." + "s-rgamartin" + ".workers.dev";
    private static final String DEFAULT_RELAY_URL = "https://" + DEFAULT_RELAY_HOST;
    private static final int THEME = android.R.style.Theme_DeviceDefault_Dialog_Alert;

    static {
        System.loadLibrary("recompjni");
    }

    private static native void nativeSetSlot(int slot);
    private static native void nativeOnPacket(byte[] frame, int len);

    private static final Object LOCK = new Object();
    private static volatile Session activeSession;
    private static volatile String activeCode = "";
    private static volatile String activeRoomName = "";
    private static volatile int activeSlot = 0;
    private static volatile String activeVip = "";
    private static volatile String activePeersSummary = "";
    private static volatile int activePeerCount = 0;

    private OnlinePvp() {}

    static String relayUrl(Context context) {
        String saved = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .getString(KEY_RELAY_URL, "");
        return (saved == null || saved.trim().isEmpty()) ? DEFAULT_RELAY_URL : saved.trim();
    }

    static boolean isConnected() {
        return activeSession != null && activeSlot > 0;
    }

    static String statusShort() {
        if (isConnected()) {
            return "Room " + activeCode + " (" + activePeerCount + " peer"
                + (activePeerCount == 1 ? "" : "s") + ")";
        }
        return "Off";
    }

    static String statusDetail() {
        if (!isConnected()) {
            return "Not connected to an Online PvP room.\n\n"
                + "Create or join a room, then open Multiplayer \u2192 LAN inside Battle Realms "
                + "to host or join matches over the internet (experimental).";
        }
        StringBuilder sb = new StringBuilder();
        sb.append("Room: ").append(activeRoomName.isEmpty() ? activeCode : activeRoomName)
          .append(" (Code: ").append(activeCode).append(")\n");
        sb.append("Your Virtual LAN IP: ").append(activeVip)
          .append(" (Slot ").append(activeSlot).append(")\n");
        if (!activePeersSummary.isEmpty()) {
            sb.append("Peers:\n").append(activePeersSummary).append('\n');
        }
        sb.append("\nOpen Multiplayer \u2192 LAN in-game to host or join this room.");
        return sb.toString();
    }

    // Invoked from native C (pvp_tunnel.c -> jni_boot.c) on guest or TCP pump thread.
    static void onNativeSend(byte[] frame) {
        Session s = activeSession;
        if (s != null && frame != null && frame.length >= 8) {
            s.enqueueBinary(frame);
        }
    }

    static void disconnect() {
        Session old;
        synchronized (LOCK) {
            old = activeSession;
            activeSession = null;
            activeSlot = 0;
            activeCode = "";
            activeRoomName = "";
            activeVip = "";
            activePeersSummary = "";
            activePeerCount = 0;
        }
        try {
            nativeSetSlot(0);
        } catch (Throwable t) {
            Log.w(TAG, "nativeSetSlot(0) failed", t);
        }
        if (old != null) old.close();
    }

    private static Button makeActionButton(Activity activity, String text, int bgColor, int textColor,
                                           int padH, int padV, int radius) {
        Button btn = new Button(activity);
        btn.setText(text);
        btn.setAllCaps(false);
        btn.setTextColor(textColor);
        btn.setTextSize(13f);
        btn.setTypeface(Typeface.DEFAULT_BOLD);
        btn.setPadding(padH, padV, padH, padV);
        btn.setMinHeight(0);
        btn.setMinimumHeight(0);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(bgColor);
        bg.setCornerRadius(radius);
        bg.setStroke(Math.max(1, radius / 6), 0x44FFFFFF);
        btn.setBackground(bg);
        return btn;
    }

    static void show(Activity activity, Runnable onDone) {
        if (activity.isFinishing() || activity.isDestroyed()) return;
        float d = activity.getResources().getDisplayMetrics().density;
        int pad = Math.round(14 * d);
        int gap = Math.round(6 * d);
        int padH = Math.round(14 * d);
        int padV = Math.round(8 * d);
        int radius = Math.round(7 * d);

        ScrollView scroll = new ScrollView(activity);
        LinearLayout body = new LinearLayout(activity);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(pad, Math.round(8 * d), pad, Math.round(8 * d));

        TextView status = new TextView(activity);
        status.setText(statusDetail());
        status.setTextColor(0xFFDDDDDD);
        status.setTextSize(12.5f);
        LinearLayout.LayoutParams statusLp = new LinearLayout.LayoutParams(-1, -2);
        statusLp.bottomMargin = Math.round(10 * d);
        body.addView(status, statusLp);

        AlertDialog dialog = new AlertDialog.Builder(activity, THEME)
            .setTitle("Online PvP (Experimental)")
            .setView(scroll)
            .setNegativeButton("Close", (dlg, w) -> { if (onDone != null) onDone.run(); })
            .setOnCancelListener(dlg -> { if (onDone != null) onDone.run(); })
            .create();

        if (isConnected()) {
            LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER);

            Button copyBtn = makeActionButton(activity, "Copy Code (" + activeCode + ")", 0xFF2B4C7E, Color.WHITE, padH, padV, radius);
            copyBtn.setOnClickListener(v -> {
                dialog.dismiss();
                ClipboardManager cm = (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
                if (cm != null) {
                    cm.setPrimaryClip(ClipData.newPlainText("Room Code", activeCode));
                    Toast.makeText(activity, "Copied room code: " + activeCode, Toast.LENGTH_SHORT).show();
                }
                show(activity, onDone);
            });
            LinearLayout.LayoutParams lp1 = new LinearLayout.LayoutParams(0, -2, 1f);
            lp1.rightMargin = gap;
            row.addView(copyBtn, lp1);

            Button refreshBtn = makeActionButton(activity, "Refresh Peers", 0xFF2A2A34, Color.WHITE, padH, padV, radius);
            refreshBtn.setOnClickListener(v -> {
                dialog.dismiss();
                Session s = activeSession;
                if (s != null) s.enqueueText("peers");
                Toast.makeText(activity, "Refreshing peers\u2026", Toast.LENGTH_SHORT).show();
                activity.getWindow().getDecorView().postDelayed(() -> show(activity, onDone), 450);
            });
            row.addView(refreshBtn, new LinearLayout.LayoutParams(0, -2, 1f));
            LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(-1, -2);
            rowLp.bottomMargin = gap;
            body.addView(row, rowLp);

            Button leaveBtn = makeActionButton(activity, "Disconnect & Leave Room", 0xFF6B2626, Color.WHITE, padH, padV, radius);
            leaveBtn.setOnClickListener(v -> {
                dialog.dismiss();
                disconnect();
                Toast.makeText(activity, "Disconnected from Online PvP", Toast.LENGTH_SHORT).show();
                show(activity, onDone);
            });
            body.addView(leaveBtn, new LinearLayout.LayoutParams(-1, -2));
        } else {
            LinearLayout row1 = new LinearLayout(activity);
            row1.setOrientation(LinearLayout.HORIZONTAL);

            Button browseBtn = makeActionButton(activity, "Browse Public Rooms", 0xFF2B4C7E, Color.WHITE, padH, padV, radius);
            browseBtn.setOnClickListener(v -> { dialog.dismiss(); showRoomBrowser(activity, onDone); });
            LinearLayout.LayoutParams r1a = new LinearLayout.LayoutParams(0, -2, 1f);
            r1a.rightMargin = gap;
            row1.addView(browseBtn, r1a);

            Button createBtn = makeActionButton(activity, "Create Room", 0xFFB8862D, 0xFF101010, padH, padV, radius);
            createBtn.setOnClickListener(v -> { dialog.dismiss(); showCreateRoom(activity, onDone); });
            row1.addView(createBtn, new LinearLayout.LayoutParams(0, -2, 1f));
            LinearLayout.LayoutParams row1Lp = new LinearLayout.LayoutParams(-1, -2);
            row1Lp.bottomMargin = gap;
            body.addView(row1, row1Lp);

            LinearLayout row2 = new LinearLayout(activity);
            row2.setOrientation(LinearLayout.HORIZONTAL);

            Button joinBtn = makeActionButton(activity, "Join by Room Code", 0xFF2A2A34, Color.WHITE, padH, padV, radius);
            joinBtn.setOnClickListener(v -> { dialog.dismiss(); showJoinCode(activity, onDone); });
            LinearLayout.LayoutParams r2a = new LinearLayout.LayoutParams(0, -2, 1f);
            r2a.rightMargin = gap;
            row2.addView(joinBtn, r2a);

            Button relayBtn = makeActionButton(activity, "Relay Server URL", 0xFF2A2A34, 0xFFCCCCCC, padH, padV, radius);
            relayBtn.setOnClickListener(v -> { dialog.dismiss(); showRelayUrlEditor(activity, onDone); });
            row2.addView(relayBtn, new LinearLayout.LayoutParams(0, -2, 1f));
            body.addView(row2, new LinearLayout.LayoutParams(-1, -2));
        }

        scroll.addView(body);
        dialog.show();
    }

    private static void showRelayUrlEditor(Activity activity, Runnable onDone) {
        EditText input = new EditText(activity);
        input.setSingleLine(true);
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        input.setText(relayUrl(activity));
        new AlertDialog.Builder(activity, THEME)
            .setTitle("Online PvP Relay URL")
            .setMessage("Must start with https:// (default: " + DEFAULT_RELAY_URL + ")")
            .setView(input)
            .setPositiveButton("Save", (d, w) -> {
                String val = input.getText().toString().trim();
                while (val.endsWith("/")) val = val.substring(0, val.length() - 1);
                if (!val.startsWith("https://")) {
                    Toast.makeText(activity, "Relay URL must start with https://", Toast.LENGTH_SHORT).show();
                } else {
                    activity.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
                        .edit().putString(KEY_RELAY_URL, val).apply();
                    Toast.makeText(activity, "Relay URL saved", Toast.LENGTH_SHORT).show();
                }
                show(activity, onDone);
            })
            .setNeutralButton("Reset Default", (d, w) -> {
                activity.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
                    .edit().remove(KEY_RELAY_URL).apply();
                Toast.makeText(activity, "Relay URL reset to default", Toast.LENGTH_SHORT).show();
                show(activity, onDone);
            })
            .setNegativeButton("Cancel", (d, w) -> show(activity, onDone))
            .show();
    }

    private static void showRoomBrowser(Activity activity, Runnable onDone) {
        Toast.makeText(activity, "Loading public rooms\u2026", Toast.LENGTH_SHORT).show();
        final String base = relayUrl(activity);
        new Thread(() -> {
            try {
                String resp = httpRequest(base + "/rooms", "GET", null);
                JSONObject json = new JSONObject(resp);
                JSONArray arr = json.optJSONArray("rooms");
                List<String> labels = new ArrayList<>();
                List<String> codes = new ArrayList<>();
                if (arr != null) {
                    for (int i = 0; i < arr.length(); ++i) {
                        JSONObject r = arr.getJSONObject(i);
                        String code = r.optString("code", "");
                        String name = r.optString("name", code);
                        String host = r.optString("host", "Host");
                        int players = r.optInt("players", 0);
                        int max = r.optInt("maxPlayers", 4);
                        if (!code.isEmpty()) {
                            labels.add(name + " [" + code + "] \u2014 " + players + "/" + max + " (" + host + ")");
                            codes.add(code);
                        }
                    }
                }
                activity.runOnUiThread(() -> {
                    if (activity.isFinishing() || activity.isDestroyed()) return;
                    if (codes.isEmpty()) {
                        new AlertDialog.Builder(activity, THEME)
                            .setTitle("Public Rooms")
                            .setMessage("No active public rooms right now. Create one to start a match!")
                            .setPositiveButton("Create Room", (d, w) -> showCreateRoom(activity, onDone))
                            .setNegativeButton("Back", (d, w) -> show(activity, onDone))
                            .show();
                        return;
                    }
                    new AlertDialog.Builder(activity, THEME)
                        .setTitle("Public Rooms (" + codes.size() + ")")
                        .setItems(labels.toArray(new String[0]), (d, which) ->
                            joinRoom(activity, codes.get(which), onDone))
                        .setNegativeButton("Back", (d, w) -> show(activity, onDone))
                        .show();
                });
            } catch (Exception e) {
                Log.w(TAG, "list rooms failed", e);
                activity.runOnUiThread(() -> {
                    if (activity.isFinishing() || activity.isDestroyed()) return;
                    Toast.makeText(activity, "Could not reach relay: " + e.getMessage(), Toast.LENGTH_LONG).show();
                    show(activity, onDone);
                });
            }
        }, "pvp-list").start();
    }

    private static void showCreateRoom(Activity activity, Runnable onDone) {
        LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        int pad = Math.round(16 * activity.getResources().getDisplayMetrics().density);
        box.setPadding(pad, pad / 2, pad, pad / 2);

        String savedName = PlayerProfile.name(activity);
        String defaultHost = savedName.isEmpty() ? "Player" : savedName;

        EditText roomInput = new EditText(activity);
        roomInput.setSingleLine(true);
        roomInput.setHint("Room name");
        roomInput.setFilters(new InputFilter[]{new InputFilter.LengthFilter(36)});
        roomInput.setText(defaultHost + "'s Match");
        box.addView(roomInput);

        CheckBox pubBox = new CheckBox(activity);
        pubBox.setText("List in Public Rooms");
        pubBox.setChecked(true);
        box.addView(pubBox);

        TextView note = new TextView(activity);
        note.setText("Up to 4 players \u00b7 Zen 1.60.1");
        note.setPadding(0, pad / 3, 0, 0);
        box.addView(note);

        new AlertDialog.Builder(activity, THEME)
            .setTitle("Create Online PvP Room")
            .setView(box)
            .setPositiveButton("Create & Connect", (d, w) -> {
                String roomName = roomInput.getText().toString().trim();
                if (roomName.isEmpty()) roomName = "Battle Realms Match";
                createAndJoin(activity, roomName, defaultHost, pubBox.isChecked(), onDone);
            })
            .setNegativeButton("Cancel", (d, w) -> show(activity, onDone))
            .show();
    }

    private static void showJoinCode(Activity activity, Runnable onDone) {
        EditText input = new EditText(activity);
        input.setSingleLine(true);
        input.setHint("6-letter room code (e.g. FNY9B2)");
        input.setFilters(new InputFilter[]{new InputFilter.LengthFilter(12)});
        new AlertDialog.Builder(activity, THEME)
            .setTitle("Join Online PvP Room")
            .setView(input)
            .setPositiveButton("Join", (d, w) -> {
                String code = input.getText().toString().trim().toUpperCase(Locale.ROOT)
                    .replaceAll("[^A-Z0-9]", "");
                if (code.length() < 3) {
                    Toast.makeText(activity, "Enter a valid room code", Toast.LENGTH_SHORT).show();
                    show(activity, onDone);
                    return;
                }
                joinRoom(activity, code, onDone);
            })
            .setNegativeButton("Cancel", (d, w) -> show(activity, onDone))
            .show();
    }

    private static void createAndJoin(Activity activity, String roomName, String hostName,
                                      boolean isPublic, Runnable onDone) {
        Toast.makeText(activity, "Creating room\u2026", Toast.LENGTH_SHORT).show();
        final String base = relayUrl(activity);
        new Thread(() -> {
            try {
                JSONObject req = new JSONObject();
                req.put("name", roomName);
                req.put("host", hostName);
                req.put("maxPlayers", 4);
                req.put("public", isPublic);
                req.put("version", "1.60.1");
                String resp = httpRequest(base + "/rooms", "POST", req.toString());
                JSONObject json = new JSONObject(resp);
                JSONObject room = json.getJSONObject("room");
                String code = room.getString("code");
                connectWebSocket(activity, base, code, hostName, onDone);
            } catch (Exception e) {
                Log.w(TAG, "create room failed", e);
                activity.runOnUiThread(() -> {
                    if (activity.isFinishing() || activity.isDestroyed()) return;
                    Toast.makeText(activity, "Create room failed: " + e.getMessage(), Toast.LENGTH_LONG).show();
                    show(activity, onDone);
                });
            }
        }, "pvp-create").start();
    }

    private static void joinRoom(Activity activity, String code, Runnable onDone) {
        Toast.makeText(activity, "Joining room " + code + "\u2026", Toast.LENGTH_SHORT).show();
        final String base = relayUrl(activity);
        String saved = PlayerProfile.name(activity);
        final String playerName = saved.isEmpty() ? "Player" : saved;
        new Thread(() -> connectWebSocket(activity, base, code, playerName, onDone), "pvp-join").start();
    }

    private static void connectWebSocket(Activity activity, String base, String code,
                                         String playerName, Runnable onDone) {
        disconnect();
        try {
            String wsBase = base.startsWith("https://")
                ? "wss://" + base.substring("https://".length())
                : base;
            String wsUrl = wsBase + "/ws/" + code + "?name="
                + URLEncoder.encode(playerName, "UTF-8");
            Session session = new Session(wsUrl);
            synchronized (LOCK) {
                activeSession = session;
            }
            session.startAndWaitWelcome(8000);
            activity.runOnUiThread(() -> {
                if (activity.isFinishing() || activity.isDestroyed()) return;
                Toast.makeText(activity,
                    "Connected to " + activeCode + " (" + activeVip + ") \u2014 open Multiplayer \u2192 LAN",
                    Toast.LENGTH_LONG).show();
                show(activity, onDone);
            });
        } catch (Exception e) {
            Log.w(TAG, "WebSocket connect failed", e);
            disconnect();
            activity.runOnUiThread(() -> {
                if (activity.isFinishing() || activity.isDestroyed()) return;
                Toast.makeText(activity, "Connection failed: " + e.getMessage(), Toast.LENGTH_LONG).show();
                show(activity, onDone);
            });
        }
    }

    private static String httpRequest(String urlStr, String method, String jsonBody) throws IOException {
        HttpURLConnection conn = (HttpURLConnection) new URL(urlStr).openConnection();
        conn.setRequestMethod(method);
        conn.setConnectTimeout(10000);
        conn.setReadTimeout(10000);
        conn.setRequestProperty("Accept", "application/json");
        if (jsonBody != null) {
            conn.setDoOutput(true);
            conn.setRequestProperty("Content-Type", "application/json; charset=utf-8");
            byte[] data = jsonBody.getBytes(StandardCharsets.UTF_8);
            try (OutputStream out = conn.getOutputStream()) {
                out.write(data);
            }
        }
        int status = conn.getResponseCode();
        InputStream in = status >= 400 ? conn.getErrorStream() : conn.getInputStream();
        String body = readStreamUtf8(in);
        conn.disconnect();
        if (status >= 400) throw new IOException("HTTP " + status + ": " + body);
        return body;
    }

    private static String readStreamUtf8(InputStream in) throws IOException {
        if (in == null) return "";
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        int n;
        while ((n = in.read(buf)) != -1) out.write(buf, 0, n);
        return out.toString("UTF-8");
    }

    private static void updatePeers(JSONArray peers) {
        if (peers == null) return;
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < peers.length(); ++i) {
            JSONObject p = peers.optJSONObject(i);
            if (p == null) continue;
            if (sb.length() > 0) sb.append('\n');
            sb.append("  \u2022 ").append(p.optString("name", "Player"))
              .append(" (").append(p.optString("vip", "")).append(")");
        }
        activePeersSummary = sb.toString();
        activePeerCount = peers.length();
    }

    /** Minimal RFC 6455 WSS client using standard Android SSLSocket. */
    private static final class Session {
        private final String wsUrl;
        private final ArrayBlockingQueue<OutFrame> sendQueue = new ArrayBlockingQueue<>(256);
        private final Object welcomeLock = new Object();
        private final SecureRandom rng = new SecureRandom();
        private volatile boolean closed;
        private volatile boolean welcomed;
        private volatile String failure;
        private Socket socket;
        private OutputStream out;

        private static final class OutFrame {
            final int opcode;
            final byte[] data;
            OutFrame(int opcode, byte[] data) { this.opcode = opcode; this.data = data; }
        }

        Session(String wsUrl) {
            this.wsUrl = wsUrl;
        }

        void enqueueBinary(byte[] frame) {
            if (!closed) sendQueue.offer(new OutFrame(0x02, frame));
        }

        void enqueueText(String text) {
            if (!closed) sendQueue.offer(new OutFrame(0x01, text.getBytes(StandardCharsets.UTF_8)));
        }

        void startAndWaitWelcome(long timeoutMs) throws IOException {
            URI uri = URI.create(wsUrl);
            String host = uri.getHost();
            int port = uri.getPort();
            boolean tls = "wss".equalsIgnoreCase(uri.getScheme());
            if (port <= 0) port = tls ? 443 : 80;
            String path = uri.getRawPath();
            if (path == null || path.isEmpty()) path = "/";
            if (uri.getRawQuery() != null) path += "?" + uri.getRawQuery();

            Socket s;
            if (tls) {
                SSLSocket ssl = (SSLSocket) SSLSocketFactory.getDefault().createSocket();
                ssl.connect(new InetSocketAddress(host, port), 10000);
                ssl.setTcpNoDelay(true);
                ssl.startHandshake();
                s = ssl;
            } else {
                s = new Socket();
                s.connect(new InetSocketAddress(host, port), 10000);
                s.setTcpNoDelay(true);
            }
            this.socket = s;
            this.out = s.getOutputStream();
            BufferedInputStream in = new BufferedInputStream(s.getInputStream(), 16384);

            byte[] keyBytes = new byte[16];
            rng.nextBytes(keyBytes);
            String wsKey = Base64.encodeToString(keyBytes, Base64.NO_WRAP);
            String req = "GET " + path + " HTTP/1.1\r\n"
                + "Host: " + host + "\r\n"
                + "Upgrade: websocket\r\n"
                + "Connection: Upgrade\r\n"
                + "Sec-WebSocket-Key: " + wsKey + "\r\n"
                + "Sec-WebSocket-Version: 13\r\n\r\n";
            out.write(req.getBytes(StandardCharsets.US_ASCII));
            out.flush();

            String statusLine = readAsciiLine(in);
            if (statusLine == null || !statusLine.contains("101")) {
                close();
                throw new IOException("Handshake failed: " + statusLine);
            }
            while (true) {
                String line = readAsciiLine(in);
                if (line == null || line.isEmpty()) break;
            }

            Thread reader = new Thread(() -> readLoop(in), "pvp-ws-read");
            reader.setDaemon(true);
            reader.start();

            Thread writer = new Thread(this::writeLoop, "pvp-ws-write");
            writer.setDaemon(true);
            writer.start();

            long deadline = System.currentTimeMillis() + timeoutMs;
            synchronized (welcomeLock) {
                while (!welcomed && !closed && System.currentTimeMillis() < deadline) {
                    long rem = deadline - System.currentTimeMillis();
                    if (rem <= 0) break;
                    try { welcomeLock.wait(rem); } catch (InterruptedException ignored) { break; }
                }
            }
            if (!welcomed) {
                String err = failure != null ? failure : "Timed out waiting for room welcome";
                close();
                throw new IOException(err);
            }
        }

        private void readLoop(InputStream in) {
            ByteArrayOutputStream fragBuf = new ByteArrayOutputStream();
            int fragOpcode = 0;
            try {
                while (!closed) {
                    int b0 = in.read();
                    if (b0 < 0) break;
                    int b1 = in.read();
                    if (b1 < 0) break;
                    boolean fin = (b0 & 0x80) != 0;
                    int opcode = b0 & 0x0F;
                    boolean masked = (b1 & 0x80) != 0;
                    long len = b1 & 0x7F;
                    if (len == 126) {
                        len = ((in.read() & 0xFF) << 8) | (in.read() & 0xFF);
                    } else if (len == 127) {
                        len = 0;
                        for (int i = 0; i < 8; ++i) len = (len << 8) | (in.read() & 0xFF);
                    }
                    if (len < 0 || len > 1024 * 1024) break;
                    byte[] mask = null;
                    if (masked) {
                        mask = new byte[4];
                        readFully(in, mask);
                    }
                    byte[] payload = new byte[(int) len];
                    if (len > 0) readFully(in, payload);
                    if (masked && mask != null) {
                        for (int i = 0; i < payload.length; ++i) payload[i] ^= mask[i & 3];
                    }

                    if (opcode == 0x08) {
                        break;
                    } else if (opcode == 0x09) {
                        sendQueue.offer(new OutFrame(0x0A, payload));
                        continue;
                    } else if (opcode == 0x0A) {
                        continue;
                    }

                    if (opcode != 0) {
                        fragOpcode = opcode;
                        fragBuf.reset();
                    }
                    if (fin && fragBuf.size() == 0) {
                        dispatchMessage(fragOpcode, payload);
                    } else {
                        fragBuf.write(payload);
                        if (fin) {
                            dispatchMessage(fragOpcode, fragBuf.toByteArray());
                            fragBuf.reset();
                        }
                    }
                }
            } catch (IOException e) {
                if (!closed) {
                    failure = e.getMessage();
                    Log.w(TAG, "WS read closed: " + e.getMessage());
                }
            } finally {
                synchronized (LOCK) {
                    if (activeSession == this) {
                        activeSession = null;
                        activeSlot = 0;
                        activeCode = "";
                        activeRoomName = "";
                        activeVip = "";
                        activePeersSummary = "";
                        activePeerCount = 0;
                        try { nativeSetSlot(0); } catch (Throwable ignored) {}
                    }
                }
                close();
            }
        }

        private void dispatchMessage(int opcode, byte[] payload) {
            if (opcode == 0x02) {
                nativeOnPacket(payload, payload.length);
            } else if (opcode == 0x01) {
                String text = new String(payload, StandardCharsets.UTF_8);
                if ("pong".equals(text)) return;
                try {
                    JSONObject msg = new JSONObject(text);
                    String type = msg.optString("type", "");
                    if ("welcome".equals(type)) {
                        int slot = msg.optInt("slot", 0);
                        activeSlot = slot;
                        activeCode = msg.optString("code", "");
                        activeVip = msg.optString("vip", "");
                        JSONObject room = msg.optJSONObject("room");
                        activeRoomName = room != null ? room.optString("name", activeCode) : activeCode;
                        updatePeers(msg.optJSONArray("peers"));
                        nativeSetSlot(slot);
                        Log.i(TAG, "Joined room " + activeCode + " slot=" + slot + " vip=" + activeVip + " peers=" + activePeerCount);
                        synchronized (welcomeLock) {
                            welcomed = true;
                            welcomeLock.notifyAll();
                        }
                    } else if ("peer_join".equals(type) || "peer_leave".equals(type) || "peers".equals(type)) {
                        updatePeers(msg.optJSONArray("peers"));
                        Log.i(TAG, "Room " + activeCode + " " + type + " peers=" + activePeerCount);
                    }
                } catch (Exception e) {
                    Log.w(TAG, "JSON message parse failed: " + text, e);
                }
            }
        }

        private void writeLoop() {
            byte[] mask = new byte[4];
            try {
                while (!closed) {
                    OutFrame f = sendQueue.poll(20, TimeUnit.SECONDS);
                    if (closed) break;
                    if (f == null) {
                        f = new OutFrame(0x01, "ping".getBytes(StandardCharsets.US_ASCII));
                    }
                    writeMaskedFrame(f.opcode, f.data, mask);
                }
            } catch (InterruptedException ignored) {
            } catch (IOException e) {
                if (!closed) Log.w(TAG, "WS write error: " + e.getMessage());
                close();
            }
        }

        private void writeMaskedFrame(int opcode, byte[] data, byte[] mask) throws IOException {
            int len = data.length;
            int headerLen = 2 + (len <= 125 ? 0 : (len <= 65535 ? 2 : 8)) + 4;
            byte[] buf = new byte[headerLen + len];
            int p = 0;
            buf[p++] = (byte) (0x80 | (opcode & 0x0F));
            if (len <= 125) {
                buf[p++] = (byte) (0x80 | len);
            } else if (len <= 65535) {
                buf[p++] = (byte) (0x80 | 126);
                buf[p++] = (byte) ((len >> 8) & 0xFF);
                buf[p++] = (byte) (len & 0xFF);
            } else {
                buf[p++] = (byte) (0x80 | 127);
                for (int i = 7; i >= 0; --i) buf[p++] = (byte) ((len >> (i * 8)) & 0xFF);
            }
            rng.nextBytes(mask);
            buf[p++] = mask[0];
            buf[p++] = mask[1];
            buf[p++] = mask[2];
            buf[p++] = mask[3];
            for (int i = 0; i < len; ++i) {
                buf[p++] = (byte) (data[i] ^ mask[i & 3]);
            }
            out.write(buf);
            out.flush();
        }

        void close() {
            closed = true;
            sendQueue.clear();
            synchronized (welcomeLock) {
                welcomeLock.notifyAll();
            }
            Socket s = socket;
            if (s != null) {
                try { s.close(); } catch (IOException ignored) {}
            }
        }

        private static void readFully(InputStream in, byte[] buf) throws IOException {
            int off = 0;
            while (off < buf.length) {
                int n = in.read(buf, off, buf.length - off);
                if (n < 0) throw new EOFException();
                off += n;
            }
        }

        private static String readAsciiLine(InputStream in) throws IOException {
            StringBuilder sb = new StringBuilder();
            int prev = -1;
            int c;
            while ((c = in.read()) != -1) {
                if (c == '\n') {
                    if (prev == '\r' && sb.length() > 0) sb.setLength(sb.length() - 1);
                    return sb.toString();
                }
                sb.append((char) c);
                prev = c;
            }
            return sb.length() > 0 ? sb.toString() : null;
        }
    }
}
