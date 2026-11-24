package de.darthridar.systemwidget;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.Locale;

/** Einstellungen und Diagnose: zeigt, welche Werte dieses Gerät tatsächlich liefert. */
public class MainActivity extends Activity {

    private static final int[] INTERVALS = {1000, 2000, 5000};
    private TextView status;
    private Button intervalBtn;

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        int pad = (int) (16 * getResources().getDisplayMetrics().density);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(pad, pad * 2, pad, pad);
        root.setBackgroundColor(Color.rgb(20, 24, 31));

        TextView title = text("System-Widget", 22, true);
        root.addView(title);
        root.addView(text("Widget hinzufügen: Homescreen lange drücken → Widgets → „System-Widget“.", 14, false));

        root.addView(button("Benachrichtigungen erlauben", v -> {
            if (Build.VERSION.SDK_INT >= 33)
                requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, 1);
        }));
        root.addView(button("Akku-Optimierung für die App ausschalten", v ->
                startActivity(new Intent(Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS))));
        root.addView(button("Dienst (neu) starten", v -> {
            WidgetService.start(this);
            refresh();
        }));

        intervalBtn = button("", v -> {
            int cur = Sensors.prefs(this).getInt("interval", 2000);
            int next = INTERVALS[0];
            for (int i = 0; i < INTERVALS.length; i++) if (INTERVALS[i] == cur) next = INTERVALS[(i + 1) % INTERVALS.length];
            Sensors.prefs(this).edit().putInt("interval", next).apply();
            WidgetService.start(this);
            updateIntervalLabel();
        });
        root.addView(intervalBtn);
        updateIntervalLabel();

        CheckBox rootBox = new CheckBox(this);
        rootBox.setText("Root (su) für fehlende Werte verwenden");
        rootBox.setTextColor(Color.WHITE);
        rootBox.setChecked(Sensors.rootEnabled(this));
        rootBox.setOnCheckedChangeListener((cb, on) -> {
            Sensors.prefs(this).edit().putBoolean("root", on).apply();
            refresh();
        });
        root.addView(rootBox);

        root.addView(button("Diagnose aktualisieren", v -> refresh()));

        status = text("", 13, false);
        status.setTextIsSelectable(true);
        status.setTypeface(android.graphics.Typeface.MONOSPACE);
        root.addView(status);

        ScrollView sv = new ScrollView(this);
        sv.addView(root);
        setContentView(sv);
    }

    @Override
    protected void onResume() {
        super.onResume();
        WidgetService.start(this);
        refresh();
    }

    private void updateIntervalLabel() {
        intervalBtn.setText(String.format(Locale.GERMANY, "Aktualisierung: alle %d s (tippen zum Ändern)",
                Sensors.prefs(this).getInt("interval", 2000) / 1000));
    }

    private void refresh() {
        status.setText("Messe …");
        new Thread(() -> {
            Sensors.Snapshot s = Sensors.collect(getApplicationContext());
            boolean dump = Sensors.hasDump(this);
            StringBuilder sb = new StringBuilder();
            sb.append("DUMP-Recht:  ").append(dump ? "ja" : "NEIN").append('\n');
            sb.append("Temperaturen: ").append(s.srcTemp)
                    .append(" (sysfs lesbar: ").append(s.sysfsReadable).append('/').append(s.sysfsZones).append(")\n");
            sb.append("CPU-Last:    ").append(s.cpuPct >= 0 ? s.cpuPct + " % via " + s.srcCpu : "nicht verfügbar").append('\n');
            sb.append("GPU-Last:    ").append(s.gpuPct >= 0 ? s.gpuPct + " % via " + s.srcGpu : "nicht verfügbar").append('\n');
            sb.append("RAM:         ").append(s.ramText).append("\n\n");
            for (int i = 0; i < s.tCount; i++)
                sb.append(String.format(Locale.GERMANY, "%-12s %.1f °C%n", s.tLabel[i], s.tValue[i]));
            if (!dump) {
                sb.append("\nFür CPU-/GPU-Temperatur und CPU-Last ohne Root einmalig am PC ausführen\n")
                  .append("(USB-Debugging an, Handy per Kabel verbunden):\n\n")
                  .append("adb shell pm grant ").append(getPackageName()).append(" android.permission.DUMP\n")
                  .append("\nDanach „Diagnose aktualisieren“ tippen.\n");
            }
            sb.append("\nXiaomi/HyperOS: Einstellungen → Apps → System-Widget → Autostart an,\n")
              .append("Energiesparmodus „Keine Einschränkungen“; App in der Übersicht festhalten (Schloss).\n");
            runOnUiThread(() -> status.setText(sb.toString()));
        }).start();
    }

    private TextView text(String t, int sp, boolean bold) {
        TextView v = new TextView(this);
        v.setText(t);
        v.setTextSize(sp);
        v.setTextColor(Color.WHITE);
        if (bold) v.setTypeface(null, android.graphics.Typeface.BOLD);
        v.setPadding(0, 8, 0, 8);
        return v;
    }

    private Button button(String label, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setOnClickListener(l);
        b.setGravity(Gravity.CENTER);
        return b;
    }
}
