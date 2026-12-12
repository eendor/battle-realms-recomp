package org.battlerealms.recomp;

import android.app.Activity;
import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.util.Base64;
import android.util.Log;
import android.widget.Toast;
import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.net.URI;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.TimeUnit;
import javax.net.ssl.SSLSocket;
import javax.net.ssl.SSLSocketFactory;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * 1-tap Global Online PvP Virtual-LAN client (10.240.0.0/24 over WSS).
 * Connects automatically to the shared public lobby when enabled and internet is
 * available; silently falls back to normal local LAN when offline or toggled off.
 * Uses only Android's built-in SSLSocket (zero extra permissions).
 */
final class OnlinePvp {
    private static final String TAG = "recomp-pvp";
    private static final String PREFS = "recomp-online-pvp";
    private static final String KEY_ENABLED = "enabled";
    private static final String GLOBAL_ROOM = "GLOBAL";
    private static final String RELAY_HOST =
        "br-pvp-relay" + "." + "s-rgamartin" + ".workers.dev";
    private static final String RELAY_WSS = "wss://" + RELAY_HOST;
    private static final long RETRY_BASE_MS = 15000L;
    private static final long RETRY_MAX_MS = 300000L;
    private static final long BATCH_WINDOW_MS = 18L;
    private static final int BATCH_MAX_FRAMES = 24;
    private static final int BATCH_MAX_BYTES = 24576;
    private static final int KEEPALIVE_SEC = 50;

    static {
        System.loadLibrary("recompjni");
    }

    private static native void nativeSetSlot(int slot);
    private static native void nativeOnPacket(byte[] frame, int len);

    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static final CopyOnWriteArrayList<Runnable> LISTENERS = new CopyOnWriteArrayList<>();
    private static final Object LOCK = new Object();

    private static volatile Session activeSession;
    private static volatile boolean connecting;
    private static volatile int activeSlot = 0;
    private static volatile String activeVip = "";
    private static volatile int activePeerCount = 0;
    private static volatile Context appContext;
    private static volatile boolean retryScheduled;
    private static volatile int consecutiveFailures = 0;

    private OnlinePvp() {}

    static void addListener(Runnable listener) {
        if (listener != null && !LISTENERS.contains(listener)) LISTENERS.add(listener);
    }

    static void removeListener(Runnable listener) {
        if (listener != null) LISTENERS.remove(listener);
    }

    private static void notifyListeners() {
        MAIN.post(() -> {
            for (Runnable r : LISTENERS) {
                try { r.run(); } catch (Throwable ignored) {}
            }
        });
    }

    static boolean isEnabled(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .getBoolean(KEY_ENABLED, true);
    }

    static boolean isConnected() {
        return activeSession != null && activeSlot > 0;
    }

    static boolean isConnecting() {
        return connecting;
    }

    static int peerCount() {
        return activePeerCount;
    }

    static String buttonLabel(Context context) {
        if (!isEnabled(context)) return "Online PvP: OFF";
        if (isConnected()) return "Online PvP: ON (" + Math.max(1, activePeerCount) + ")";
        if (connecting) return "Online PvP: …";
        return "Online PvP: LAN";
    }

    static String statusShort(Context context) {
        if (!isEnabled(context)) return "Off (LAN only)";
        if (isConnected()) return "On (" + Math.max(1, activePeerCount) + " online)";
        if (connecting) return "Connecting…";
        return "On (Offline — LAN fallback)";
    }

    static void syncWithPreference(Context context) {
        appContext = context.getApplicationContext();
        if (isEnabled(appContext)) {
            ensureConnectedAsync(false);
        } else {
            disconnect();
        }
    }

    static boolean toggle(Activity activity) {
        appContext = activity.getApplicationContext();
        boolean next = !isEnabled(appContext);
        appContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .edit().putBoolean(KEY_ENABLED, next).apply();
        if (next) {
            Toast.makeText(activity, "Online PvP: ON — connecting to public lobby…", Toast.LENGTH_SHORT).show();
            ensureConnectedAsync(true);
        } else {
            disconnect();
            Toast.makeText(activity, "Online PvP: OFF (LAN only)", Toast.LENGTH_SHORT).show();
        }
        notifyListeners();
        return next;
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
            connecting = false;
            retryScheduled = false;
            activeSlot = 0;
            activeVip = "";
            activePeerCount = 0;
        }
        try {
            nativeSetSlot(0);
        } catch (Throwable t) {
            Log.w(TAG, "nativeSetSlot(0) failed", t);
        }
        if (old != null) old.close();
        notifyListeners();
    }

    private static void ensureConnectedAsync(boolean userInitiated) {
        Context ctx = appContext;
        if (ctx == null || !isEnabled(ctx)) return;
        synchronized (LOCK) {
            if (activeSession != null || connecting) return;
            connecting = true;
            retryScheduled = false;
        }
        notifyListeners();
        String saved = PlayerProfile.name(ctx);
        final String playerName = saved.isEmpty() ? "Player" : saved;
        Thread t = new Thread(() -> connectWorker(playerName, userInitiated), "pvp-connect");
        t.setDaemon(true);
        t.start();
    }

    private static void connectWorker(String playerName, boolean userInitiated) {
        try {
            String wsUrl = RELAY_WSS + "/ws/" + GLOBAL_ROOM
                + "?public=1&max=250&name=" + URLEncoder.encode(playerName, "UTF-8");
            Session session = new Session(wsUrl);
            synchronized (LOCK) {
                Context ctx = appContext;
                if (ctx == null || !isEnabled(ctx)) {
                    connecting = false;
                    return;
                }
                activeSession = session;
            }
            session.startAndWaitWelcome(6000);
            synchronized (LOCK) {
                connecting = false;
                consecutiveFailures = 0;
            }
            notifyListeners();
        } catch (Exception e) {
            String msg = e.getMessage();
            Log.i(TAG, "Online PvP unavailable (LAN fallback): " + msg);
            Session old;
            boolean quotaHit = msg != null && (msg.contains("429") || msg.contains("503") || msg.contains("529"));
            synchronized (LOCK) {
                old = activeSession;
                activeSession = null;
                connecting = false;
                activeSlot = 0;
                activeVip = "";
                activePeerCount = 0;
                if (quotaHit) consecutiveFailures = 5;
                else if (consecutiveFailures < 5) consecutiveFailures++;
            }
            if (old != null) old.close();
            try { nativeSetSlot(0); } catch (Throwable ignored) {}
            notifyListeners();
            if (userInitiated && appContext != null && isEnabled(appContext)) {
                String toastMsg = quotaHit
                    ? "Online PvP relay busy — using local LAN"
                    : "No internet — using local LAN (will auto-connect when online)";
                MAIN.post(() -> Toast.makeText(appContext, toastMsg, Toast.LENGTH_SHORT).show());
            }
            scheduleRetry();
        }
    }

    private static void scheduleRetry() {
        Context ctx = appContext;
        if (ctx == null || !isEnabled(ctx)) return;
        long delayMs;
        synchronized (LOCK) {
            if (retryScheduled || activeSession != null || connecting) return;
            retryScheduled = true;
            int exp = Math.max(0, Math.min(4, consecutiveFailures));
            delayMs = Math.min(RETRY_MAX_MS, RETRY_BASE_MS << exp);
        }
        MAIN.postDelayed(() -> {
            synchronized (LOCK) {
                retryScheduled = false;
            }
            ensureConnectedAsync(false);
        }, delayMs);
    }

    /** Minimal RFC 6455 WSS client using standard Android SSLSocket. */
    private static final class Session {
        private final String wsUrl;
        private final ArrayBlockingQueue<OutFrame> sendQueue = new ArrayBlockingQueue<>(512);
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
                ssl.connect(new InetSocketAddress(host, port), 5000);
                ssl.setTcpNoDelay(true);
                ssl.startHandshake();
                s = ssl;
            } else {
                s = new Socket();
                s.connect(new InetSocketAddress(host, port), 5000);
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
                String err = failure != null ? failure : "Timed out waiting for lobby welcome";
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
                    Log.i(TAG, "WS disconnected: " + e.getMessage());
                }
            } finally {
                boolean droppedActive = false;
                synchronized (LOCK) {
                    if (activeSession == this) {
                        activeSession = null;
                        activeSlot = 0;
                        activeVip = "";
                        activePeerCount = 0;
                        droppedActive = true;
                        try { nativeSetSlot(0); } catch (Throwable ignored) {}
                    }
                }
                close();
                if (droppedActive) {
                    notifyListeners();
                    scheduleRetry();
                }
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
                    int count = msg.optInt("count", -1);
                    if (count < 0) {
                        JSONArray peers = msg.optJSONArray("peers");
                        count = peers != null ? peers.length() : activePeerCount;
                    }
                    if ("welcome".equals(type)) {
                        int slot = msg.optInt("slot", 0);
                        activeSlot = slot;
                        activeVip = msg.optString("vip", "");
                        activePeerCount = Math.max(1, count);
                        nativeSetSlot(slot);
                        Log.i(TAG, "Connected GLOBAL slot=" + slot + " vip=" + activeVip + " online=" + activePeerCount);
                        synchronized (welcomeLock) {
                            welcomed = true;
                            welcomeLock.notifyAll();
                        }
                        notifyListeners();
                    } else if ("peer_join".equals(type) || "peer_leave".equals(type) || "peers".equals(type)) {
                        activePeerCount = Math.max(1, count);
                        notifyListeners();
                    }
                } catch (Exception e) {
                    Log.w(TAG, "JSON message parse failed: " + text, e);
                }
            }
        }

        private void writeLoop() {
            byte[] mask = new byte[4];
            ByteArrayOutputStream batch = new ByteArrayOutputStream(4096);
            try {
                while (!closed) {
                    OutFrame first = sendQueue.poll(KEEPALIVE_SEC, TimeUnit.SECONDS);
                    if (closed) break;
                    if (first == null) {
                        // Cloudflare DO auto-response keepalive (0 compute cost)
                        writeMaskedFrame(0x01, "ping".getBytes(StandardCharsets.US_ASCII), mask);
                        continue;
                    }
                    if (first.opcode != 0x02) {
                        writeMaskedFrame(first.opcode, first.data, mask);
                        continue;
                    }
                    // Coalesce bursty outbound packets within a short window into a single
                    // proto=5 batch frame to dramatically reduce relay WebSocket requests.
                    long deadline = System.nanoTime() + BATCH_WINDOW_MS * 1_000_000L;
                    int count = 1;
                    int payloadBytes = 8 + 2 + first.data.length;
                    batch.reset();
                    while (!closed && count < BATCH_MAX_FRAMES && payloadBytes < BATCH_MAX_BYTES) {
                        OutFrame next = sendQueue.peek();
                        if (next == null) {
                            long remNs = deadline - System.nanoTime();
                            if (remNs <= 0L) break;
                            next = sendQueue.poll(remNs, TimeUnit.NANOSECONDS);
                            if (next == null) break;
                        } else {
                            if (next.opcode != 0x02) break;
                            if (payloadBytes + 2 + next.data.length > BATCH_MAX_BYTES) break;
                            next = sendQueue.poll();
                            if (next == null) break;
                        }
                        if (next.opcode != 0x02) {
                            // Flush current data before sending control frame.
                            if (count == 1) {
                                writeMaskedFrame(0x02, first.data, mask);
                            } else {
                                writeMaskedFrame(0x02, batch.toByteArray(), mask);
                            }
                            writeMaskedFrame(next.opcode, next.data, mask);
                            count = 0;
                            break;
                        }
                        if (count == 1) {
                            // Initialize proto=5 batch header + first subframe
                            batch.write(new byte[] {0, 0, 5, 0, 0, 0, 0, 0});
                            batch.write((first.data.length >> 8) & 0xFF);
                            batch.write(first.data.length & 0xFF);
                            batch.write(first.data);
                        }
                        batch.write((next.data.length >> 8) & 0xFF);
                        batch.write(next.data.length & 0xFF);
                        batch.write(next.data);
                        payloadBytes += 2 + next.data.length;
                        count++;
                    }
                    if (count == 1) {
                        writeMaskedFrame(0x02, first.data, mask);
                    } else if (count > 1) {
                        writeMaskedFrame(0x02, batch.toByteArray(), mask);
                    }
                }
            } catch (InterruptedException ignored) {
            } catch (IOException e) {
                if (!closed) Log.i(TAG, "WS write error: " + e.getMessage());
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
            final Socket s = socket;
            socket = null;
            if (s != null) {
                // Close network sockets off the caller thread so toggling Online PvP
                // OFF from the UI thread never triggers NetworkOnMainThreadException.
                Thread closer = new Thread(() -> {
                    try { s.close(); } catch (IOException ignored) {}
                }, "pvp-ws-close");
                closer.setDaemon(true);
                closer.start();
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
