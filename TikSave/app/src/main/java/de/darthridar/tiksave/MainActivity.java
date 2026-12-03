package de.darthridar.tiksave;

import android.app.Activity;
import android.app.DownloadManager;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * TikSave: nimmt einen TikTok-Link entgegen (Teilen-Menue, Link oeffnen oder
 * Einfuegen) und laedt Video, MP3 oder Bilder ohne Wasserzeichen herunter.
 * Die Aufloesung uebernimmt die oeffentliche tikwm.com-API.
 */
public class MainActivity extends Activity {

    private static final String API = "https://www.tikwm.com/api/";
    private static final String HOST = "https://www.tikwm.com";
    private static final Pattern URL_RE = Pattern.compile("https?://[^\\s]*tiktok\\.com[^\\s]*");

    private EditText input;
    private TextView status;
    private ProgressBar spinner;
    private Button btnVideo, btnHd, btnMp3, btnImages;

    private String id = "video";
    private String videoUrl, hdUrl, musicUrl;
    private final List<String> images = new ArrayList<>();

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        buildUi();
        handleIntent(getIntent());
        if (Build.VERSION.SDK_INT >= 33) {
            requestPermissions(new String[]{"android.permission.POST_NOTIFICATIONS"}, 1);
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        handleIntent(intent);
    }

    private void handleIntent(Intent in) {
        if (in == null) return;
        String text = null;
        if (Intent.ACTION_SEND.equals(in.getAction())) {
            text = in.getStringExtra(Intent.EXTRA_TEXT);
        } else if (Intent.ACTION_VIEW.equals(in.getAction()) && in.getData() != null) {
            text = in.getData().toString();
        }
        String url = extractUrl(text);
        if (url != null) {
            input.setText(url);
            resolve(url);
        }
    }

    private static String extractUrl(String text) {
        if (text == null) return null;
        Matcher m = URL_RE.matcher(text);
        return m.find() ? m.group() : null;
    }

    // ------------------------------------------------------------------ UI

    private int dp(int v) {
        return (int) (v * getResources().getDisplayMetrics().density);
    }

    private Button button(String label, View.OnClickListener l) {
        Button bt = new Button(this);
        bt.setText(label);
        bt.setAllCaps(false);
        bt.setEnabled(false);
        bt.setOnClickListener(l);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(8);
        bt.setLayoutParams(lp);
        return bt;
    }

    private void buildUi() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(20), dp(40), dp(20), dp(20));

        TextView title = new TextView(this);
        title.setText("TikSave");
        title.setTextSize(28);
        title.setGravity(Gravity.CENTER);
        root.addView(title);

        TextView hint = new TextView(this);
        hint.setText("In TikTok: Teilen → TikSave. Oder Link hier einfügen.");
        hint.setGravity(Gravity.CENTER);
        hint.setPadding(0, dp(8), 0, dp(16));
        root.addView(hint);

        input = new EditText(this);
        input.setHint("TikTok-Link");
        input.setSingleLine(true);
        root.addView(input);

        Button paste = button("Aus Zwischenablage einfügen", v -> pasteFromClipboard());
        paste.setEnabled(true);
        root.addView(paste);

        Button go = button("Link prüfen", v -> {
            String u = extractUrl(input.getText().toString());
            if (u == null) toast("Kein gültiger TikTok-Link");
            else resolve(u);
        });
        go.setEnabled(true);
        root.addView(go);

        spinner = new ProgressBar(this);
        spinner.setVisibility(View.GONE);
        root.addView(spinner);

        status = new TextView(this);
        status.setPadding(0, dp(12), 0, dp(12));
        root.addView(status);

        btnVideo = button("Video herunterladen (ohne Wasserzeichen)", v ->
                download(videoUrl, id + ".mp4", "video/mp4", Environment.DIRECTORY_MOVIES));
        btnHd = button("Video in HD herunterladen", v ->
                download(hdUrl, id + "_hd.mp4", "video/mp4", Environment.DIRECTORY_MOVIES));
        btnMp3 = button("Audio als MP3 herunterladen", v ->
                download(musicUrl, id + ".mp3", "audio/mpeg", Environment.DIRECTORY_MUSIC));
        btnImages = button("Bilder herunterladen", v -> {
            for (int i = 0; i < images.size(); i++) {
                download(images.get(i), id + "_" + (i + 1) + ".jpg", "image/jpeg",
                        Environment.DIRECTORY_PICTURES);
            }
        });
        root.addView(btnVideo);
        root.addView(btnHd);
        root.addView(btnMp3);
        root.addView(btnImages);

        ScrollView sv = new ScrollView(this);
        sv.addView(root);
        setContentView(sv);
    }

    private void pasteFromClipboard() {
        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        ClipData d = cm.getPrimaryClip();
        String text = (d != null && d.getItemCount() > 0 && d.getItemAt(0).getText() != null)
                ? d.getItemAt(0).getText().toString() : null;
        String url = extractUrl(text);
        if (url == null) {
            toast("In der Zwischenablage ist kein TikTok-Link");
            return;
        }
        input.setText(url);
        resolve(url);
    }

    private void toast(String s) {
        Toast.makeText(this, s, Toast.LENGTH_SHORT).show();
    }

    private void setBusy(boolean busy) {
        spinner.setVisibility(busy ? View.VISIBLE : View.GONE);
    }

    // ------------------------------------------------------------- Aufloesen

    private void resolve(final String url) {
        videoUrl = hdUrl = musicUrl = null;
        images.clear();
        updateButtons();
        status.setText("Lade Informationen …");
        setBusy(true);
        new Thread(() -> {
            try {
                JSONObject res = new JSONObject(post(url));
                if (res.optInt("code", -1) != 0) {
                    throw new Exception(res.optString("msg", "Unbekannter Fehler"));
                }
                JSONObject d = res.getJSONObject("data");
                final String title = d.optString("title", "");
                final String newId = sanitize(d.optString("id", "video"));
                final String v = abs(d.optString("play", ""));
                final String hd = abs(d.optString("hdplay", ""));
                final String m = abs(d.optString("music", ""));
                final List<String> imgs = new ArrayList<>();
                JSONArray arr = d.optJSONArray("images");
                if (arr != null) {
                    for (int i = 0; i < arr.length(); i++) imgs.add(abs(arr.getString(i)));
                }
                runOnUiThread(() -> {
                    id = newId;
                    videoUrl = imgs.isEmpty() ? v : null;
                    hdUrl = imgs.isEmpty() && !hd.isEmpty() && !hd.equals(v) ? hd : null;
                    musicUrl = m.isEmpty() ? null : m;
                    images.addAll(imgs);
                    status.setText(title.isEmpty() ? "Gefunden." : title);
                    setBusy(false);
                    updateButtons();
                });
            } catch (final Exception e) {
                runOnUiThread(() -> {
                    status.setText("Fehler: " + e.getMessage());
                    setBusy(false);
                });
            }
        }).start();
    }

    private void updateButtons() {
        btnVideo.setEnabled(videoUrl != null && !videoUrl.isEmpty());
        btnHd.setEnabled(hdUrl != null);
        btnMp3.setEnabled(musicUrl != null);
        btnImages.setEnabled(!images.isEmpty());
        btnImages.setText(images.isEmpty() ? "Bilder herunterladen"
                : images.size() + " Bilder herunterladen");
    }

    private static String abs(String u) {
        if (u == null || u.isEmpty()) return "";
        return u.startsWith("/") ? HOST + u : u;
    }

    private static String sanitize(String s) {
        String r = s.replaceAll("[^A-Za-z0-9_-]", "");
        return r.isEmpty() ? "video" : r;
    }

    private static String post(String tiktokUrl) throws Exception {
        HttpURLConnection c = (HttpURLConnection) new URL(API).openConnection();
        c.setConnectTimeout(15000);
        c.setReadTimeout(30000);
        c.setRequestMethod("POST");
        c.setDoOutput(true);
        c.setRequestProperty("Content-Type", "application/x-www-form-urlencoded; charset=UTF-8");
        c.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 13) TikSave/1.0");
        byte[] body = ("url=" + URLEncoder.encode(tiktokUrl, "UTF-8") + "&hd=1")
                .getBytes(StandardCharsets.UTF_8);
        try (OutputStream os = c.getOutputStream()) {
            os.write(body);
        }
        if (c.getResponseCode() != 200) throw new Exception("HTTP " + c.getResponseCode());
        try (InputStream is = c.getInputStream()) {
            ByteArrayOutputStream bo = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = is.read(buf)) > 0) bo.write(buf, 0, n);
            return bo.toString("UTF-8");
        } finally {
            c.disconnect();
        }
    }

    // -------------------------------------------------------------- Download

    private void download(String url, String name, String mime, String dir) {
        if (url == null || url.isEmpty()) return;
        try {
            DownloadManager dm = (DownloadManager) getSystemService(Context.DOWNLOAD_SERVICE);
            DownloadManager.Request r = new DownloadManager.Request(Uri.parse(url));
            r.setTitle(name);
            r.setMimeType(mime);
            r.addRequestHeader("User-Agent", "Mozilla/5.0 (Linux; Android 13)");
            r.setNotificationVisibility(
                    DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED);
            r.allowScanningByMediaScanner();
            r.setDestinationInExternalPublicDir(dir, "TikSave/" + name);
            dm.enqueue(r);
            toast("Download gestartet: " + name);
        } catch (Exception e) {
            toast("Download fehlgeschlagen: " + e.getMessage());
        }
    }
}
