package com.dsh.billiards;

import android.app.Activity;
import android.content.ContentValues;
import android.content.ContentUris;
import android.content.Intent;
import android.Manifest;
import android.content.pm.PackageManager;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothClass;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothServerSocket;
import android.bluetooth.BluetoothSocket;
import android.database.Cursor;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.graphics.Color;
import android.provider.MediaStore;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.net.wifi.SoftApConfiguration;
import android.os.Handler;
import android.os.Looper;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.webkit.JavascriptInterface;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.FrameLayout;

import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.net.DatagramSocket;
import java.net.DatagramPacket;
import java.util.UUID;
import java.util.Set;
import java.util.concurrent.ConcurrentLinkedQueue;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipEntry;
import java.io.OutputStream;
import org.json.JSONArray;
import org.json.JSONObject;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import android.util.Base64;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class MainActivity extends Activity {
    private WebView web;
    private final ExecutorService io = Executors.newCachedThreadPool();
    private LanHost lanHost;
    private static final UUID BT_UUID = UUID.fromString("8b6d6f3a-2c1d-4e6f-9a7b-1f2e3d4c5b6a");
    private BluetoothAdapter btAdapter;
    private BluetoothServerSocket btServer;
    private BluetoothSocket btSocket;
    private Thread btAcceptThread;
    private Thread btReadThread;
    private boolean btRunning = false;
    private boolean btHost = false;
    private final ConcurrentLinkedQueue<String> btInbox = new ConcurrentLinkedQueue<>();
    private int btSeq = 0;
    private WifiManager.LocalOnlyHotspotReservation localOnlyHotspot;
    private AdbUsbHost adbUsbHost;
    private static final int REQ_FILE_SAVE = 7101;
    private static final int REQ_FILE_OPEN = 7102;
    private int filePickMode = 0;
    private String filePickId = null;
    private String filePickName = null;
    private String filePickMime = null;
    private String filePickContent = null;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        Window win = getWindow();
        win.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        win.setStatusBarColor(Color.rgb(7, 16, 12));
        win.setNavigationBarColor(Color.rgb(7, 16, 12));
        if (Build.VERSION.SDK_INT >= 28) {
            WindowManager.LayoutParams lp = win.getAttributes();
            lp.layoutInDisplayCutoutMode =
                    WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            win.setAttributes(lp);
        }
        hideSystemUi();

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.rgb(7, 16, 12));
        web = new WebView(this);
        web.setBackgroundColor(Color.rgb(7, 16, 12));
        web.setLayerType(View.LAYER_TYPE_HARDWARE, null);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setAllowFileAccess(true);
        s.setAllowContentAccess(true);
        s.setAllowFileAccessFromFileURLs(true);
        s.setAllowUniversalAccessFromFileURLs(true);
        s.setMediaPlaybackRequiresUserGesture(false);
        s.setSupportZoom(false);
        s.setBuiltInZoomControls(false);
        s.setDisplayZoomControls(false);
        s.setTextZoom(100);
        s.setCacheMode(WebSettings.LOAD_NO_CACHE);
        s.setLoadWithOverviewMode(false);
        s.setUseWideViewPort(false);
        s.setDefaultTextEncodingName("UTF-8");
        if (Build.VERSION.SDK_INT >= 21) {
            s.setMixedContentMode(WebSettings.MIXED_CONTENT_COMPATIBILITY_MODE);
        }
        web.setVerticalScrollBarEnabled(false);
        web.setHorizontalScrollBarEnabled(false);
        web.setLongClickable(false);
        web.setHapticFeedbackEnabled(false);
        web.setOverScrollMode(View.OVER_SCROLL_NEVER);
        web.addJavascriptInterface(new Bridge(), "Android");
        web.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                Uri u = request.getUrl();
                String scheme = u.getScheme() == null ? "" : u.getScheme();
                if (scheme.equals("file") || scheme.equals("about") || scheme.equals("data")) {
                    return false;
                }
                try {
                    startActivity(new Intent(Intent.ACTION_VIEW, u));
                } catch (Exception ignored) {
                }
                return true;
            }
        });
        root.addView(web, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        setContentView(root);
        web.loadUrl("file:///android_asset/index.html");
    }

    private void hideSystemUi() {
        View decor = getWindow().getDecorView();
        decor.setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideSystemUi();
    }

    @Override
    public void onBackPressed() {
        if (web == null) {
            super.onBackPressed();
            return;
        }
        web.evaluateJavascript(
                "(window.appBack?window.appBack():false)", value -> {
                    if (!"true".equals(value)) {
                        finish();
                    }
                });
    }

    @Override
    protected void onPause() {
        if (web != null) {
            web.evaluateJavascript("(window.appPause&&window.appPause())", null);
            web.onPause();
            web.pauseTimers();
        }
        super.onPause();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (web != null) {
            web.resumeTimers();
            web.onResume();
            web.evaluateJavascript("(window.appResume&&window.appResume())", null);
        }
        hideSystemUi();
    }

    private String uriDisplayName(Uri uri, String fallback) {
        try (Cursor c = getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int idx = c.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (idx >= 0) {
                    String n = c.getString(idx);
                    if (n != null && !n.isEmpty()) return n;
                }
            }
        } catch (Exception ignored) {
        }
        return fallback;
    }

    private void fileResult(String id, boolean ok, String name, String b64, String error) {
        if (web == null) return;
        JSONObject o = new JSONObject();
        try {
            o.put("id", id == null ? "" : id);
            o.put("ok", ok);
            o.put("name", name == null ? "" : name);
            o.put("b64", b64 == null ? "" : b64);
            o.put("error", error == null ? "" : error);
        } catch (Exception ignored) {
        }
        String js = "window.__nativeFileResult&&window.__nativeFileResult(" + JSONObject.quote(o.toString()) + ")";
        web.post(() -> web.evaluateJavascript(js, null));
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQ_FILE_SAVE && requestCode != REQ_FILE_OPEN) return;
        final String id = filePickId;
        final int mode = filePickMode;
        final String pending = filePickContent;
        filePickId = null;
        filePickContent = null;
        if (resultCode != RESULT_OK || data == null || data.getData() == null) {
            fileResult(id, false, "", "", "canceled");
            return;
        }
        final Uri uri = data.getData();
        final String name = uriDisplayName(uri, filePickName == null ? "" : filePickName);
        if (mode == 1) {
            io.execute(() -> {
                try (OutputStream os = getContentResolver().openOutputStream(uri)) {
                    if (os == null) throw new Exception("无法写入");
                    os.write((pending == null ? "" : pending).getBytes(StandardCharsets.UTF_8));
                    fileResult(id, true, name, "", "");
                } catch (Exception e) {
                    fileResult(id, false, name, "", "写入失败：" + e.getMessage());
                }
            });
        } else if (mode == 2) {
            io.execute(() -> {
                try (InputStream is = getContentResolver().openInputStream(uri)) {
                    if (is == null) throw new Exception("无法读取");
                    ByteArrayOutputStream bos = new ByteArrayOutputStream();
                    byte[] buf = new byte[8192];
                    int n;
                    while ((n = is.read(buf)) > 0) bos.write(buf, 0, n);
                    String b64 = Base64.encodeToString(bos.toByteArray(), Base64.NO_WRAP);
                    fileResult(id, true, name, b64, "");
                } catch (Exception e) {
                    fileResult(id, false, name, "", "读取失败：" + e.getMessage());
                }
            });
        }
    }

    private boolean hasBtPermissions() {
        if (Build.VERSION.SDK_INT >= 31) {
            return checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED
                    && checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN) == PackageManager.PERMISSION_GRANTED;
        }
        return true;
    }

    private void requestBtPermissions() {
        if (Build.VERSION.SDK_INT >= 31) {
            requestPermissions(new String[]{Manifest.permission.BLUETOOTH_CONNECT, Manifest.permission.BLUETOOTH_SCAN}, 7301);
        }
    }

    private boolean hasHotspotPermission() {
        if (Build.VERSION.SDK_INT >= 33) {
            return checkSelfPermission(Manifest.permission.NEARBY_WIFI_DEVICES) == PackageManager.PERMISSION_GRANTED;
        }
        return checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED;
    }

    private void requestHotspotPermission() {
        if (Build.VERSION.SDK_INT >= 33) {
            requestPermissions(new String[]{Manifest.permission.NEARBY_WIFI_DEVICES}, 7401);
        } else {
            requestPermissions(new String[]{Manifest.permission.ACCESS_FINE_LOCATION}, 7401);
        }
    }

    private void stopLocalOnlyHotspotInternal() {
        try { if (localOnlyHotspot != null) localOnlyHotspot.close(); } catch (Exception ignored) {}
        localOnlyHotspot = null;
    }

    private void hotspotResult(boolean ok, String ssid, String pass, String error) {
        if (web == null) return;
        try {
            final String js = "window.__nativeHotspotResult&&window.__nativeHotspotResult(" + ok + "," + JSONObject.quote(ssid == null ? "" : ssid) + "," + JSONObject.quote(pass == null ? "" : pass) + "," + JSONObject.quote(error == null ? "" : error) + ")";
            web.post(() -> web.evaluateJavascript(js, null));
        } catch (Exception ignored) {}
    }

    private void discoveryResult(boolean ok, String ip, int port, String error) {
        if (web == null) return;
        try {
            final String js = "window.__nativeDiscoveryResult&&window.__nativeDiscoveryResult(" + ok + "," + JSONObject.quote(ip == null ? "" : ip) + "," + port + "," + JSONObject.quote(error == null ? "" : error) + ")";
            web.post(() -> web.evaluateJavascript(js, null));
        } catch (Exception ignored) {}
    }

    public void postAdbStatus(String json) {
        if (web == null) return;
        try {
            final String js = "window.__nativeAdbStatus&&window.__nativeAdbStatus(" + JSONObject.quote(json == null ? "{}" : json) + ")";
            web.post(() -> web.evaluateJavascript(js, null));
        } catch (Exception ignored) {}
    }

    private void btStatusCallback(boolean connected, String error) {
        if (web == null) return;
        try {
            final String js = "window.__nativeBtStatus&&window.__nativeBtStatus(" + connected + "," + JSONObject.quote(error == null ? "" : error) + ")";
            web.post(() -> web.evaluateJavascript(js, null));
        } catch (Exception ignored) {}
    }

    private synchronized void writeBtFrame(String json) {
        BluetoothSocket s = btSocket;
        if (s == null || !s.isConnected()) return;
        try {
            byte[] data = json.getBytes(StandardCharsets.UTF_8);
            DataOutputStream out = new DataOutputStream(s.getOutputStream());
            out.writeInt(data.length);
            out.write(data);
            out.flush();
        } catch (Exception e) {
            btStatusCallback(false, "蓝牙写入失败");
        }
    }

    private void startBtRead(BluetoothSocket socket) {
        if (btReadThread != null) return;
        btReadThread = new Thread(() -> {
            try {
                DataInputStream in = new DataInputStream(socket.getInputStream());
                while (btRunning && socket.isConnected()) {
                    int len = in.readInt();
                    if (len <= 0 || len > 512 * 1024) break;
                    byte[] data = new byte[len];
                    in.readFully(data);
                    String json = new String(data, StandardCharsets.UTF_8);
                    if (btHost) {
                        btInbox.add(json);
                    } else {
                        try {
                            org.json.JSONObject o = new org.json.JSONObject(json);
                            final String id = o.optString("id", "");
                            final String body = o.optString("body", "{}");
                            if (web != null) {
                                final String js = "window.__nativeBtResult&&window.__nativeBtResult(" + JSONObject.quote(id) + "," + JSONObject.quote(body) + ")";
                                web.post(() -> web.evaluateJavascript(js, null));
                            }
                        } catch (Exception ignored) {}
                    }
                }
            } catch (Exception ignored) {
            } finally {
                btStatusCallback(false, "蓝牙连接断开");
            }
        }, "yigan-bt-read");
        btReadThread.setDaemon(true);
        btReadThread.start();
    }

    private void btStopInternal() {
        btRunning = false;
        try { if (btServer != null) btServer.close(); } catch (Exception ignored) {}
        try { if (btSocket != null) btSocket.close(); } catch (Exception ignored) {}
        btServer = null;
        btSocket = null;
        btInbox.clear();
        btReadThread = null;
        btAcceptThread = null;
    }

    @Override
    protected void onDestroy() {
        stopLocalOnlyHotspotInternal();
        if (adbUsbHost != null) adbUsbHost.stop();
        if (lanHost != null) { lanHost.stop(); lanHost = null; }
        io.shutdownNow();
        if (web != null) {
            web.destroy();
            web = null;
        }
        super.onDestroy();
    }

    static String b64(byte[] data) {
        return Base64.encodeToString(data, Base64.NO_WRAP);
    }

    static String b64(String text) {
        return b64(text.getBytes(StandardCharsets.UTF_8));
    }

    class Bridge {
        @JavascriptInterface
        public void downloadCompiler(String url) {
            io.execute(() -> {
                File dir = getExternalFilesDir("compiler");
                if (dir == null) dir = new File(getFilesDir(), "compiler");
                if (!dir.exists()) dir.mkdirs();
                File target = new File(dir, "cpp-playground-v1.4.1.zip");
                String error = "";
                boolean ok = false;
                HttpURLConnection conn = null;
                try {
                    URL u = new URL(url);
                    String scheme = u.getProtocol();
                    if (!scheme.equals("https") && !scheme.equals("http")) throw new IllegalArgumentException("Unsupported scheme");
                    conn = (HttpURLConnection) u.openConnection();
                    conn.setRequestMethod("GET");
                    conn.setConnectTimeout(20000);
                    conn.setReadTimeout(180000);
                    conn.setRequestProperty("User-Agent", "YiganQingtai/1.0 Android");
                    int status = conn.getResponseCode();
                    if (status < 200 || status >= 300) throw new Exception("HTTP " + status);
                    try (InputStream in = conn.getInputStream(); FileOutputStream out = new FileOutputStream(target)) {
                        byte[] buf = new byte[16384];
                        int n;
                        while ((n = in.read(buf)) != -1) out.write(buf, 0, n);
                    }
                    ok = target.length() > 1024;
                    if (ok) {
                        File extractDir = new File(dir, "cpp-playground");
                        if (!extractDir.exists()) extractDir.mkdirs();
                        try (ZipInputStream zis = new ZipInputStream(new FileInputStream(target))) {
                            ZipEntry e;
                            String base = extractDir.getCanonicalPath() + File.separator;
                            while ((e = zis.getNextEntry()) != null) {
                                File f = new File(extractDir, e.getName());
                                String canon = f.getCanonicalPath();
                                if (!canon.startsWith(base)) continue;
                                if (e.isDirectory()) { f.mkdirs(); continue; }
                                File parent = f.getParentFile();
                                if (parent != null) parent.mkdirs();
                                try (FileOutputStream fo = new FileOutputStream(f)) {
                                    byte[] buf = new byte[16384]; int n;
                                    while ((n = zis.read(buf)) != -1) fo.write(buf, 0, n);
                                }
                            }
                        }
                    } else error = "文件过小";
                } catch (Exception e) {
                    error = e.getMessage() == null ? "download failed" : e.getMessage();
                } finally { if (conn != null) conn.disconnect(); }
                final boolean done = ok;
                final String msg = error == null ? "" : error;
                final String path = target.getAbsolutePath();
                final String extract = new File(dir, "cpp-playground").getAbsolutePath();
                runOnUiThread(() -> {
                    if (web != null) {
                        String js = "window.__nativeCompilerResult&&window.__nativeCompilerResult("
                            + done + "," + JSONObject.quote(path) + "," + JSONObject.quote(extract) + "," + JSONObject.quote(msg) + ")";
                        web.evaluateJavascript(js, null);
                    }
                });
            });
        }

        @JavascriptInterface
        public void openExternal(String url) {
            try {
                Uri u = Uri.parse(url == null ? "" : url);
                String scheme = u.getScheme() == null ? "" : u.getScheme();
                if (!scheme.equals("https") && !scheme.equals("http")) return;
                runOnUiThread(() -> {
                    try { startActivity(new Intent(Intent.ACTION_VIEW, u)); } catch (Exception ignored) {}
                });
            } catch (Exception ignored) {}
        }

        @JavascriptInterface
        public void httpPost(String id, String url, String headers, String body) {
            io.execute(() -> {
                int status = -1;
                String text;
                HttpURLConnection conn = null;
                try {
                    URL u = new URL(url);
                    String scheme = u.getProtocol();
                    if (!scheme.equals("https") && !scheme.equals("http")) {
                        throw new IllegalArgumentException("Unsupported scheme");
                    }
                    conn = (HttpURLConnection) u.openConnection();
                    conn.setRequestMethod("POST");
                    conn.setConnectTimeout(20000);
                    conn.setReadTimeout(90000);
                    conn.setDoOutput(true);
                    conn.setRequestProperty("User-Agent", "YiganQingtai/1.0 Android");
                    conn.setRequestProperty("Accept-Encoding", "identity");
                    if ("127.0.0.1".equals(u.getHost())) conn.setRequestProperty("Connection", "close");
                    if ("127.0.0.1".equals(u.getHost())) conn.setRequestProperty("Connection", "close");
                    if (headers != null) {
                        for (String line : headers.split("\\n")) {
                            int i = line.indexOf(':');
                            if (i > 0) {
                                String k = line.substring(0, i).trim();
                                String v = line.substring(i + 1).trim();
                                if (!k.isEmpty() && !v.isEmpty()) conn.setRequestProperty(k, v);
                            }
                        }
                    }
                    byte[] payload = body == null ? new byte[0] : body.getBytes(StandardCharsets.UTF_8);
                    conn.setFixedLengthStreamingMode(payload.length);
                    try (OutputStream os = conn.getOutputStream()) {
                        os.write(payload);
                    }
                    status = conn.getResponseCode();
                    InputStream in = status >= 400 ? conn.getErrorStream() : conn.getInputStream();
                    if (in == null) {
                        text = "";
                    } else {
                        try (InputStream is = in; ByteArrayOutputStream bos = new ByteArrayOutputStream()) {
                            byte[] buf = new byte[8192];
                            int n;
                            while ((n = is.read(buf)) != -1) bos.write(buf, 0, n);
                            text = bos.toString("UTF-8");
                        }
                    }
                } catch (Exception e) {
                    status = -1;
                    text = "{\"error\":{\"message\":\"" + escape(e.getMessage() == null ? "network" : e.getMessage()) + "\"}}";
                } finally {
                    if (conn != null) conn.disconnect();
                }
                final int st = status;
                final String payload = b64(text);
                runOnUiThread(() -> {
                    if (web != null) {
                        String js = "window.__nativeHttpResult&&window.__nativeHttpResult('"
                                + id.replaceAll("[^A-Za-z0-9_-]", "") + "'," + st + ",'" + payload + "')";
                        web.evaluateJavascript(js, null);
                    }
                });
            });
        }

        @JavascriptInterface
        public void httpGet(String id, String url, String headers) {
            io.execute(() -> {
                int status = -1;
                String text;
                HttpURLConnection conn = null;
                try {
                    URL u = new URL(url);
                    String scheme = u.getProtocol();
                    if (!scheme.equals("https") && !scheme.equals("http")) {
                        throw new IllegalArgumentException("Unsupported scheme");
                    }
                    conn = (HttpURLConnection) u.openConnection();
                    conn.setRequestMethod("GET");
                    conn.setConnectTimeout(15000);
                    conn.setReadTimeout(30000);
                    conn.setRequestProperty("User-Agent", "YiganQingtai/1.0 Android");
                    conn.setRequestProperty("Accept-Encoding", "identity");
                    if ("127.0.0.1".equals(u.getHost())) conn.setRequestProperty("Connection", "close");
                    if ("127.0.0.1".equals(u.getHost())) conn.setRequestProperty("Connection", "close");
                    if (headers != null) {
                        for (String line : headers.split("\\n")) {
                            int i = line.indexOf(':');
                            if (i > 0) {
                                String k = line.substring(0, i).trim();
                                String v = line.substring(i + 1).trim();
                                if (!k.isEmpty() && !v.isEmpty()) conn.setRequestProperty(k, v);
                            }
                        }
                    }
                    status = conn.getResponseCode();
                    InputStream in = status >= 400 ? conn.getErrorStream() : conn.getInputStream();
                    if (in == null) {
                        text = "";
                    } else {
                        try (InputStream is = in; ByteArrayOutputStream bos = new ByteArrayOutputStream()) {
                            byte[] buf = new byte[8192];
                            int n;
                            while ((n = is.read(buf)) != -1) bos.write(buf, 0, n);
                            text = bos.toString("UTF-8");
                        }
                    }
                } catch (Exception e) {
                    status = -1;
                    text = "{\"error\":{\"message\":\"" + escape(e.getMessage() == null ? "network" : e.getMessage()) + "\"}}";
                } finally {
                    if (conn != null) conn.disconnect();
                }
                final int st = status;
                final String payload = b64(text);
                runOnUiThread(() -> {
                    if (web != null) {
                        String js = "window.__nativeHttpResult&&window.__nativeHttpResult('"
                                + id.replaceAll("[^A-Za-z0-9_-]", "") + "'," + st + ",'" + payload + "')";
                        web.evaluateJavascript(js, null);
                    }
                });
            });
        }

        @JavascriptInterface
        public String startLocalOnlyHotspot() {
            if (Build.VERSION.SDK_INT < 26) return "{\"ok\":false,\"error\":\"系统低于 Android 8.0\"}";
            if (!hasHotspotPermission()) {
                requestHotspotPermission();
                return "{\"ok\":false,\"error\":\"请授权附近设备/位置权限后重试\"}";
            }
            runOnUiThread(() -> {
                try {
                    WifiManager wm = (WifiManager) getApplicationContext().getSystemService(WIFI_SERVICE);
                    stopLocalOnlyHotspotInternal();
        if (adbUsbHost != null) adbUsbHost.stop();
                    wm.startLocalOnlyHotspot(new WifiManager.LocalOnlyHotspotCallback() {
                        @Override
                        public void onStarted(WifiManager.LocalOnlyHotspotReservation reservation) {
                            localOnlyHotspot = reservation;
                            String ssid = "", pass = "";
                            try {
                                if (Build.VERSION.SDK_INT >= 30) {
                                    SoftApConfiguration c = reservation.getSoftApConfiguration();
                                    if (c != null) { ssid = c.getSsid(); pass = c.getPassphrase(); }
                                } else {
                                    android.net.wifi.WifiConfiguration c = reservation.getWifiConfiguration();
                                    if (c != null) { ssid = c.SSID; pass = c.preSharedKey; }
                                }
                            } catch (Exception ignored) {}
                            hotspotResult(true, ssid, pass, "");
                        }
                        @Override
                        public void onFailed(int reason) { hotspotResult(false, "", "", "启动失败，reason=" + reason); }
                        @Override
                        public void onStopped() { hotspotResult(false, "", "", "热点已停止"); }
                    }, new Handler(Looper.getMainLooper()));
                } catch (Exception e) {
                    hotspotResult(false, "", "", String.valueOf(e.getMessage()));
                }
            });
            return "{\"ok\":true,\"starting\":true}";
        }

        @JavascriptInterface
        public void stopLocalOnlyHotspot() { runOnUiThread(MainActivity.this::stopLocalOnlyHotspotInternal); }

        @JavascriptInterface
        public String localHotspotStatus() {
            try {
                JSONObject o = new JSONObject();
                o.put("active", localOnlyHotspot != null);
                return o.toString();
            } catch (Exception e) { return "{\"active\":false}"; }
        }

        @JavascriptInterface
        public String discoverHost() {
            io.execute(() -> {
                DatagramSocket socket = null;
                try {
                    socket = new DatagramSocket();
                    socket.setBroadcast(true);
                    socket.setSoTimeout(1200);
                    byte[] probe = "YIGAN_DISCOVER".getBytes(StandardCharsets.UTF_8);
                    byte[] buf = new byte[512];
                    for (int i = 0; i < 12; i++) {
                        try {
                            socket.send(new DatagramPacket(probe, probe.length, java.net.InetAddress.getByName("255.255.255.255"), 8767));
                        } catch (Exception ignored) {}
                        try {
                            DatagramPacket p = new DatagramPacket(buf, buf.length);
                            socket.receive(p);
                            String text = new String(p.getData(), 0, p.getLength(), StandardCharsets.UTF_8);
                            int port = 8765;
                            try { port = new org.json.JSONObject(text).optInt("port", 8765); } catch (Exception ignored) {}
                            discoveryResult(true, p.getAddress().getHostAddress(), port, "");
                            return;
                        } catch (Exception ignored) {}
                    }
                    discoveryResult(false, "", 0, "未发现主机，请确认在同一 USB/局域网网络");
                } catch (Exception e) {
                    discoveryResult(false, "", 0, String.valueOf(e.getMessage()));
                } finally {
                    try { if (socket != null) socket.close(); } catch (Exception ignored) {}
                }
            });
            return "{\"ok\":true,\"searching\":true}";
        }

        @JavascriptInterface
        public String adbUsbStart() {
            try {
                if (adbUsbHost == null) adbUsbHost = new AdbUsbHost(MainActivity.this);
                return adbUsbHost.start();
            } catch (Exception e) {
                return "{\"ok\":false,\"error\":" + JSONObject.quote(e.getMessage() == null ? "ADB 初始化失败" : e.getMessage()) + "}";
            }
        }

        @JavascriptInterface
        public String adbUsbStatus() { try { return adbUsbHost == null ? "{}" : adbUsbHost.status(); } catch (Exception e) { return "{}"; } }

        @JavascriptInterface
        public void adbUsbStop() { try { if (adbUsbHost != null) adbUsbHost.stop(); } catch (Exception ignored) {} }

        @JavascriptInterface
        public String btStatus() {
            try {
                JSONObject o = new JSONObject();
                o.put("ok", btAdapter != null && btAdapter.isEnabled());
                o.put("enabled", btAdapter != null && btAdapter.isEnabled());
                o.put("connected", btSocket != null && btSocket.isConnected());
                o.put("host", btHost);
                o.put("name", btAdapter == null ? "" : btAdapter.getName());
                return o.toString();
            } catch (Exception e) { return "{\"ok\":false}"; }
        }

        @JavascriptInterface
        public String btBonded() {
            if (!hasBtPermissions()) { requestBtPermissions(); return "[]"; }
            JSONArray arr = new JSONArray();
            try {
                BluetoothAdapter a = BluetoothAdapter.getDefaultAdapter();
                if (a == null || !a.isEnabled()) return "[]";
                Set<BluetoothDevice> devices = a.getBondedDevices();
                for (BluetoothDevice d : devices) {
                    BluetoothClass bc = d.getBluetoothClass();
                    int major = bc == null ? -1 : bc.getMajorDeviceClass();
                    if (major != BluetoothClass.Device.Major.PHONE && major != BluetoothClass.Device.Major.COMPUTER) continue;
                    JSONObject o = new JSONObject();
                    o.put("name", d.getName() == null ? d.getAddress() : d.getName());
                    o.put("address", d.getAddress());
                    arr.put(o);
                }
            } catch (Exception ignored) {}
            return arr.toString();
        }

        @JavascriptInterface
        public String btHostStart() {
            if (!hasBtPermissions()) { requestBtPermissions(); return "{\"ok\":false,\"error\":\"请授权蓝牙权限后重试\"}"; }
            try {
                btStopInternal();
                btAdapter = BluetoothAdapter.getDefaultAdapter();
                if (btAdapter == null || !btAdapter.isEnabled()) {
                    return "{\"ok\":false,\"error\":\"请先打开蓝牙并配对\"}";
                }
                btServer = btAdapter.listenUsingRfcommWithServiceRecord("Yigan", BT_UUID);
                btRunning = true;
                btHost = true;
                btAcceptThread = new Thread(() -> {
                    while (btRunning) {
                        try {
                            BluetoothSocket s = btServer.accept();
                            if (s == null) continue;
                            btSocket = s;
                            startBtRead(s);
                            btStatusCallback(true, "");
                        } catch (Exception e) {
                            if (btRunning) btStatusCallback(false, "蓝牙连接断开");
                        }
                    }
                }, "yigan-bt-accept");
                btAcceptThread.setDaemon(true);
                btAcceptThread.start();
                return "{\"ok\":true,\"name\":\"" + (btAdapter.getName() == null ? "" : btAdapter.getName().replace("\"", "")) + "\"}";
            } catch (Exception e) {
                btStopInternal();
                try { return "{\"ok\":false,\"error\":" + JSONObject.quote(String.valueOf(e.getMessage())) + "}"; }
                catch (Exception ignored) { return "{\"ok\":false}"; }
            }
        }

        @JavascriptInterface
        public String btConnect(String address) {
            if (!hasBtPermissions()) { requestBtPermissions(); return "{\"ok\":false,\"error\":\"请授权蓝牙权限后重试\"}"; }
            try {
                btStopInternal();
                btAdapter = BluetoothAdapter.getDefaultAdapter();
                if (btAdapter == null || !btAdapter.isEnabled()) {
                    return "{\"ok\":false,\"error\":\"请先打开蓝牙\"}";
                }
                BluetoothDevice d = btAdapter.getRemoteDevice(address);
                btAdapter.cancelDiscovery();
                btSocket = d.createRfcommSocketToServiceRecord(BT_UUID);
                btHost = false;
                btRunning = true;
                io.execute(() -> {
                    try {
                        btSocket.connect();
                        startBtRead(btSocket);
                        btStatusCallback(true, "");
                    } catch (Exception e) {
                        btStatusCallback(false, "连接失败：" + e.getMessage());
                    }
                });
                return "{\"ok\":true,\"connecting\":true}";
            } catch (Exception e) {
                try { return "{\"ok\":false,\"error\":" + JSONObject.quote(String.valueOf(e.getMessage())) + "}"; }
                catch (Exception ignored) { return "{\"ok\":false}"; }
            }
        }

        @JavascriptInterface
        public String btPoll() {
            JSONArray arr = new JSONArray();
            try {
                String r;
                int n = 0;
                while (n < 16 && (r = btInbox.poll()) != null) { arr.put(r); n++; }
            } catch (Exception ignored) {}
            return arr.toString();
        }

        @JavascriptInterface
        public void btReply(String id, String body) {
            writeBtFrame("{\"id\":" + JSONObject.quote(id == null ? "" : id) + ",\"body\":" + JSONObject.quote(body == null ? "" : body) + "}");
        }

        @JavascriptInterface
        public void btRequest(String id, String body) {
            writeBtFrame("{\"id\":" + JSONObject.quote(id == null ? "" : id) + ",\"body\":" + JSONObject.quote(body == null ? "" : body) + "}");
        }

        @JavascriptInterface
        public void btStop() { btStopInternal(); }

        @JavascriptInterface
        public void btOpenSettings() {
            runOnUiThread(() -> {
                try { startActivity(new Intent(Settings.ACTION_BLUETOOTH_SETTINGS)); } catch (Exception ignored) {}
            });
        }

        @JavascriptInterface
        public void openNetworkSettings(String mode) {
            runOnUiThread(() -> {
                try {
                    Intent i;
                    if ("usb".equals(mode)) {
                        i = new Intent("android.settings.TETHER_SETTINGS");
                    } else {
                        i = new Intent(Settings.ACTION_WIRELESS_SETTINGS);
                    }
                    startActivity(i);
                } catch (Exception e) {
                    try { startActivity(new Intent(Settings.ACTION_WIRELESS_SETTINGS)); } catch (Exception ignored) {}
                }
            });
        }

        @JavascriptInterface
        public String lanStart(int port) {
            if (lanHost == null) lanHost = new LanHost();
            return lanHost.start(port);
        }

        @JavascriptInterface
        public String lanPoll() {
            return lanHost == null ? "[]" : lanHost.poll();
        }

        @JavascriptInterface
        public void lanReply(String id, String body) {
            if (lanHost != null) lanHost.reply(id, body);
        }

        @JavascriptInterface
        public void lanStop() {
            if (lanHost != null) {
                lanHost.stop();
                lanHost = null;
            }
        }

        private final String STORE_FILE = "清台冰壶-data.json";

        private File storeFile() {
            File dir = getExternalFilesDir(null);
            if (dir == null) {
                dir = new File(Environment.getExternalStorageDirectory(), "Android/data/" + getPackageName() + "/files");
            }
            if (!dir.exists()) dir.mkdirs();
            return new File(dir, STORE_FILE);
        }

        private File legacyStoreFile() {
            return new File(new File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS), "DSH-Go"), STORE_FILE);
        }

        private String readFileText(File f) {
            try {
                if (f == null || !f.exists()) return "";
                try (InputStream in = new FileInputStream(f); ByteArrayOutputStream out = new ByteArrayOutputStream()) {
                    byte[] buf = new byte[4096]; int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                    return new String(out.toByteArray(), StandardCharsets.UTF_8);
                }
            } catch (Exception e) { return ""; }
        }

        private String readStoreText() {
            try {
                File f = storeFile();
                String t = readFileText(f);
                if (!t.isEmpty()) return t;
                // 迁移旧的公开下载目录存档；迁移后不再写 Download
                File legacy = legacyStoreFile();
                t = readFileText(legacy);
                if (!t.isEmpty()) {
                    if (writeStoreText(t)) legacy.delete();
                    return t;
                }
                return "";
            } catch (Exception e) { return ""; }
        }

        private boolean writeStoreText(String text) {
            try {
                File f = storeFile();
                File tmp = new File(f.getParentFile(), f.getName() + ".tmp");
                try (OutputStream os = new FileOutputStream(tmp)) {
                    os.write(text.getBytes(StandardCharsets.UTF_8));
                }
                if (f.exists() && !f.delete()) return false;
                if (!tmp.renameTo(f)) {
                    try (OutputStream os = new FileOutputStream(f)) {
                        os.write(text.getBytes(StandardCharsets.UTF_8));
                    }
                    tmp.delete();
                }
                return true;
            } catch (Exception e) { return false; }
        }

        private JSONObject readStoreMap() {
            try {
                String t = readStoreText();
                if (t == null || t.isEmpty()) return new JSONObject();
                return new JSONObject(t);
            } catch (Exception e) { return new JSONObject(); }
        }

        @JavascriptInterface
        public synchronized String storeGet(String key) {
            try { return readStoreMap().optString(key, ""); } catch (Exception e) { return ""; }
        }

        @JavascriptInterface
        public synchronized void storeSet(String key, String value) {
            try {
                JSONObject map = readStoreMap();
                map.put(key, value == null ? "" : value);
                writeStoreText(map.toString());
            } catch (Exception ignored) {}
        }

        @JavascriptInterface
        public String loadPrefs() {
            try {
                String v = storeGet("yigan.settings.v1");
                if (!v.isEmpty()) return v;
                String old = getSharedPreferences("yigan", MODE_PRIVATE).getString("settings", "");
                if (!old.isEmpty()) {
                    storeSet("yigan.settings.v1", old);
                    getSharedPreferences("yigan", MODE_PRIVATE).edit().clear().apply();
                }
                return old;
            } catch (Exception e) { return ""; }
        }

        @JavascriptInterface
        public void savePrefs(String json) {
            storeSet("yigan.settings.v1", json);
        }

        private File replayDir() {
            File ext = getExternalFilesDir(null);
            if (ext == null) {
                ext = new File(Environment.getExternalStorageDirectory(), "Android/data/" + getPackageName() + "/files");
            }
            File dir = new File(ext, "reviews");
            if (!dir.exists()) dir.mkdirs();
            return dir;
        }

        private String safeReplayName(String name) {
            String safe = name == null ? "replay.json" : name.replaceAll("[^A-Za-z0-9._-]", "_");
            if (!safe.toLowerCase().endsWith(".json")) safe += ".json";
            return safe;
        }

        private void pruneReplayDir(File dir) {
            long cutoff = System.currentTimeMillis() - 30L * 24 * 60 * 60 * 1000;
            File[] files = dir.listFiles();
            if (files == null) return;
            for (File f : files) {
                if (f.isFile() && f.lastModified() < cutoff) f.delete();
            }
        }

        @JavascriptInterface
        public void pickSaveFile(String id, String name, String mime, String content) {
            filePickMode = 1;
            filePickId = id;
            filePickName = name == null ? "yigan-replay.yigan" : name;
            filePickMime = mime == null || mime.isEmpty() ? "application/octet-stream" : mime;
            filePickContent = content == null ? "" : content;
            runOnUiThread(() -> {
                try {
                    Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
                    i.addCategory(Intent.CATEGORY_OPENABLE);
                    i.setType(filePickMime);
                    i.putExtra(Intent.EXTRA_TITLE, filePickName);
                    startActivityForResult(i, REQ_FILE_SAVE);
                } catch (Exception e) {
                    fileResult(filePickId, false, "", "", "无法打开保存选择器：" + e.getMessage());
                }
            });
        }

        @JavascriptInterface
        public void pickOpenFile(String id, String mime) {
            filePickMode = 2;
            filePickId = id;
            filePickName = "";
            filePickMime = mime == null || mime.isEmpty() ? "*/*" : mime;
            filePickContent = null;
            runOnUiThread(() -> {
                try {
                    Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                    i.addCategory(Intent.CATEGORY_OPENABLE);
                    i.setType(filePickMime);
                    startActivityForResult(i, REQ_FILE_OPEN);
                } catch (Exception e) {
                    fileResult(filePickId, false, "", "", "无法打开文件选择器：" + e.getMessage());
                }
            });
        }

        @JavascriptInterface
        public String installCustomAlgo(String name, String b64) {
            try {
                byte[] data = android.util.Base64.decode(b64 == null ? "" : b64, android.util.Base64.NO_WRAP);
                if (data.length < 1024) return "{\"ok\":false,\"error\":\"文件太小，不是有效的 .so\"}";
                File dir = new File(getFilesDir(), "custom-algo");
                if (!dir.exists()) dir.mkdirs();
                File target = new File(dir, "algorithm.so");
                try (FileOutputStream fos = new FileOutputStream(target)) { fos.write(data); }
                String r = CustomAlgo.load(target.getAbsolutePath(), name == null ? "" : name);
                return r;
            } catch (Throwable e) {
                try { return "{\"ok\":false,\"error\":" + JSONObject.quote(String.valueOf(e.getMessage())) + "}"; }
                catch (Exception ignored) { return "{\"ok\":false}"; }
            }
        }

        @JavascriptInterface
        public String customAlgoStatus() {
            try {
                if (!CustomAlgo.isLoaded()) {
                    File f = new File(new File(getFilesDir(), "custom-algo"), "algorithm.so");
                    if (f.exists()) CustomAlgo.load(f.getAbsolutePath(), "C++ 算法");
                }
            } catch (Throwable ignored) {}
            return CustomAlgo.status();
        }

        @JavascriptInterface
        public String customAlgoChoose(String stateJson) { return CustomAlgo.choose(stateJson); }

        @JavascriptInterface
        public String saveReplayArchive(String name, String content) {
            try {
                File dir = replayDir();
                pruneReplayDir(dir);
                File f = new File(dir, safeReplayName(name));
                try (FileOutputStream fos = new FileOutputStream(f)) {
                    fos.write(content.getBytes(StandardCharsets.UTF_8));
                }
                f.setLastModified(System.currentTimeMillis());
                return f.getAbsolutePath();
            } catch (Exception e) {
                return "ERR:" + e.getMessage();
            }
        }

        @JavascriptInterface
        public String listReplayArchives() {
            try {
                File dir = replayDir();
                pruneReplayDir(dir);
                File[] files = dir.listFiles((d, n) -> n.toLowerCase().endsWith(".json"));
                JSONArray arr = new JSONArray();
                if (files == null) return arr.toString();
                java.util.Arrays.sort(files, (a, b) -> Long.compare(b.lastModified(), a.lastModified()));
                for (int i = 0; i < files.length && i < 100; i++) {
                    File f = files[i];
                    JSONObject o = new JSONObject();
                    o.put("name", f.getName());
                    o.put("size", f.length());
                    o.put("mtime", f.lastModified());
                    o.put("path", f.getAbsolutePath());
                    arr.put(o);
                }
                return arr.toString();
            } catch (Exception e) {
                return "[]";
            }
        }

        @JavascriptInterface
        public String readReplayArchive(String name) {
            try {
                File dir = replayDir();
                File f = new File(dir, safeReplayName(name));
                if (!f.getParentFile().equals(dir) || !f.exists()) return "ERR:不存在";
                try (FileInputStream fis = new FileInputStream(f)) {
                    ByteArrayOutputStream bos = new ByteArrayOutputStream();
                    byte[] buf = new byte[8192];
                    int n;
                    while ((n = fis.read(buf)) > 0) bos.write(buf, 0, n);
                    return bos.toString("UTF-8");
                }
            } catch (Exception e) {
                return "ERR:" + e.getMessage();
            }
        }

        @JavascriptInterface
        public String deleteReplayArchive(String name) {
            try {
                File dir = replayDir();
                File f = new File(dir, safeReplayName(name));
                if (!f.getParentFile().equals(dir) || !f.exists()) return "ERR:不存在";
                return f.delete() ? "OK" : "ERR:删除失败";
            } catch (Exception e) {
                return "ERR:" + e.getMessage();
            }
        }

        @JavascriptInterface
        public String clearReplayArchives() {
            try {
                File dir = replayDir();
                File[] files = dir.listFiles();
                if (files != null) {
                    for (File f : files) {
                        if (f.isFile()) f.delete();
                    }
                }
                return "OK";
            } catch (Exception e) {
                return "ERR:" + e.getMessage();
            }
        }

        @JavascriptInterface
        public String replayArchiveDir() {
            return replayDir().getAbsolutePath();
        }

        @JavascriptInterface
        public String saveReplay(String name, String content) {
            if (name == null || name.isEmpty()) name = "yigan-replay.json";
            int cut = name.lastIndexOf('.');
            String stem = cut > 0 ? name.substring(0, cut) : name;
            String ext = cut > 0 ? name.substring(cut) : ".json";
            stem = stem.replaceAll("[^A-Za-z0-9._-]", "_");
            String safe = stem + ext;
            try {
                byte[] bytes = content.getBytes(StandardCharsets.UTF_8);
                if (Build.VERSION.SDK_INT >= 29) {
                    ContentValues cv = new ContentValues();
                    cv.put(MediaStore.MediaColumns.DISPLAY_NAME, safe);
                    cv.put(MediaStore.MediaColumns.MIME_TYPE, "application/json");
                    cv.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS + "/DSH-Go");
                    Uri uri = getContentResolver().insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, cv);
                    if (uri == null) return "ERR:无法创建下载文件";
                    try (OutputStream os = getContentResolver().openOutputStream(uri)) {
                        if (os == null) return "ERR:无法写入下载文件";
                        os.write(bytes);
                    }
                    return "Download/DSH-Go/" + safe;
                }
                File dir = new File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS), "DSH-Go");
                if (!dir.exists() && !dir.mkdirs()) return "ERR:无法创建目录";
                File f = new File(dir, safe);
                try (FileOutputStream fos = new FileOutputStream(f)) {
                    fos.write(bytes);
                }
                return f.getAbsolutePath();
            } catch (Exception e) {
                return "ERR:" + e.getMessage();
            }
        }

        @JavascriptInterface
        public void vibrate(int ms) {
            try {
                Vibrator v = (Vibrator) getSystemService(VIBRATOR_SERVICE);
                if (v == null || !v.hasVibrator()) return;
                if (Build.VERSION.SDK_INT >= 26) {
                    v.vibrate(VibrationEffect.createOneShot(Math.max(1, Math.min(ms, 120)),
                            VibrationEffect.DEFAULT_AMPLITUDE));
                } else {
                    v.vibrate(Math.max(1, Math.min(ms, 120)));
                }
            } catch (Exception ignored) {
            }
        }

        @JavascriptInterface
        public void exit() {
            runOnUiThread(() -> finish());
        }
    }

    static String escape(String s) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            switch (c) {
                case '"': b.append("\\\""); break;
                case '\\': b.append("\\\\"); break;
                case '\n': b.append("\\n"); break;
                case '\r': b.append("\\r"); break;
                default:
                    if (c < 0x20) b.append(String.format("\\u%04x", (int) c));
                    else b.append(c);
            }
        }
        return b.toString();
    }
}
