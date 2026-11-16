package de.darthridar.schneeketten;

import android.annotation.SuppressLint;
import android.app.AlertDialog;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Bundle;
import android.text.InputType;
import android.webkit.JavascriptInterface;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.EditText;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.appcompat.app.AppCompatActivity;

/**
 * Schneeketten MOD – Android-Hülle: öffnet die Weboberfläche des Dienstes auf
 * der PS5 (http://<IP>:9478/). Die IP wird beim ersten Start abgefragt und
 * gespeichert; sie lässt sich jederzeit über die Fehlerseite ändern.
 */
public class MainActivity extends AppCompatActivity {

    private static final String PREFS = "schneeketten";
    private static final String KEY_IP = "ps5_ip";
    private static final String DEFAULT_IP = "10.67.33.119";
    private static final int PORT = 9478;

    private WebView web;
    private SharedPreferences prefs;
    private ValueCallback<Uri[]> fileCallback;
    private ActivityResultLauncher<String> filePicker;

    @SuppressLint("SetJavaScriptEnabled")
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_main);
        prefs = getSharedPreferences(PREFS, MODE_PRIVATE);

        filePicker = registerForActivityResult(
                new ActivityResultContracts.GetContent(),
                uri -> {
                    if (fileCallback != null) {
                        fileCallback.onReceiveValue(uri == null ? null : new Uri[]{uri});
                        fileCallback = null;
                    }
                });

        web = findViewById(R.id.web);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setMediaPlaybackRequiresUserGesture(false);
        s.setCacheMode(WebSettings.LOAD_NO_CACHE);

        web.addJavascriptInterface(new Bridge(), "Android");

        web.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) {
                return false; // alles in der WebView lassen
            }

            @Override
            public void onReceivedError(WebView v, WebResourceRequest req, android.webkit.WebResourceError err) {
                if (req.isForMainFrame()) showErrorPage();
            }
        });

        web.setWebChromeClient(new WebChromeClient() {
            @Override
            public boolean onShowFileChooser(WebView v, ValueCallback<Uri[]> cb, FileChooserParams params) {
                if (fileCallback != null) fileCallback.onReceiveValue(null);
                fileCallback = cb;
                try {
                    filePicker.launch("*/*");
                } catch (Exception e) {
                    fileCallback = null;
                    return false;
                }
                return true;
            }
        });

        if (prefs.getString(KEY_IP, null) == null) {
            askForIp(true);
        } else {
            load();
        }
    }

    private String url() {
        String ip = prefs.getString(KEY_IP, DEFAULT_IP);
        return "http://" + ip + ":" + PORT + "/";
    }

    private void load() {
        web.loadUrl(url());
    }

    private void askForIp(final boolean firstRun) {
        final EditText in = new EditText(this);
        in.setInputType(InputType.TYPE_CLASS_TEXT);
        in.setHint("z. B. " + DEFAULT_IP);
        in.setText(prefs.getString(KEY_IP, DEFAULT_IP));

        new AlertDialog.Builder(this)
                .setTitle("PS5-Adresse")
                .setMessage("IP-Adresse der PlayStation im Heimnetz:")
                .setView(in)
                .setCancelable(!firstRun)
                .setPositiveButton("Verbinden", (d, w) -> {
                    String ip = in.getText().toString().trim();
                    if (!ip.isEmpty()) {
                        prefs.edit().putString(KEY_IP, ip).apply();
                        load();
                    } else if (firstRun) {
                        askForIp(true);
                    }
                })
                .show();
    }

    private void showErrorPage() {
        String html = "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
                + "<style>body{margin:0;font:16px/1.5 system-ui,sans-serif;background:#040a18;color:#e8f1ff;"
                + "display:flex;min-height:100vh;align-items:center;justify-content:center;text-align:center}"
                + "div{padding:24px;max-width:340px}h1{color:#8fd3ff;font-size:20px}"
                + "button{font:inherit;color:#fff;background:#1e6fe0;border:0;border-radius:10px;"
                + "padding:12px 18px;margin:8px 6px;cursor:pointer}.g{background:#13254a}</style></head><body><div>"
                + "<h1>Keine Verbindung</h1><p>Die PlayStation ist unter <b>" + url() + "</b> nicht erreichbar. "
                + "Läuft der Dienst (SchneekettenMOD), und ist das Handy im selben Netz?</p>"
                + "<button onclick='Android.reload()'>Erneut versuchen</button>"
                + "<button class='g' onclick='Android.changeServer()'>PS5-Adresse ändern</button>"
                + "</div></body></html>";
        web.loadDataWithBaseURL(null, html, "text/html", "utf-8", null);
    }

    private class Bridge {
        @JavascriptInterface
        public void reload() {
            runOnUiThread(MainActivity.this::load);
        }

        @JavascriptInterface
        public void changeServer() {
            runOnUiThread(() -> askForIp(false));
        }
    }

    @Override
    public void onBackPressed() {
        if (web != null && web.canGoBack()) {
            web.goBack();
        } else {
            super.onBackPressed();
        }
    }
}
