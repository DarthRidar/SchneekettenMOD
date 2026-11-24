package de.darthridar.systemwidget;

import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.os.BatteryManager;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.TimeUnit;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Liest alle Messwerte. Alles "best effort": was das System nicht herausgibt, bleibt leer. */
final class Sensors {

    static final int SLOTS = 8;

    /** Ergebnis einer Messung. */
    static final class Snapshot {
        final String[] tLabel = new String[SLOTS];
        final float[] tValue = new float[SLOTS];
        int tCount;
        int cpuPct = -1, gpuPct = -1, ramPct = -1;
        String ramText = "", swapText = "";
        int batLevel = -1;
        String batInfo = "";
        // Diagnose: woher kommt welcher Wert
        String srcTemp = "-", srcCpu = "-", srcGpu = "-";
        int sysfsZones = 0, sysfsReadable = 0;
    }

    private static final String DUMP = "android.permission.DUMP";
    private static final Pattern HAL_TEMP =
            Pattern.compile("Temperature\\{mValue=(-?[\\d.]+), mType=(\\d+), mName=([^,}]+)");

    private static long lastTotal = -1, lastIdle = -1;
    private static long dumpTempAt = 0;
    private static Map<String, Float> dumpTempCache = new LinkedHashMap<>();
    private static long dumpCpuAt = 0;
    private static int dumpCpuCache = -1;

    private Sensors() {}

    static boolean hasDump(Context c) {
        return c.checkSelfPermission(DUMP) == PackageManager.PERMISSION_GRANTED;
    }

    static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("cfg", Context.MODE_PRIVATE);
    }

    static boolean rootEnabled(Context c) {
        return prefs(c).getBoolean("root", false);
    }

    // ------------------------------------------------------------------ Hauptmessung

    static synchronized Snapshot collect(Context ctx) {
        Snapshot s = new Snapshot();
        boolean root = rootEnabled(ctx);

        // ---- Akku (BatteryManager, braucht keine Rechte)
        Intent b = ctx.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        Map<String, Float> temps = new LinkedHashMap<>();
        if (b != null) {
            int level = b.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
            int scale = b.getIntExtra(BatteryManager.EXTRA_SCALE, 100);
            s.batLevel = level < 0 ? -1 : Math.round(level * 100f / scale);
            int t = b.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, Integer.MIN_VALUE);
            if (t != Integer.MIN_VALUE) temps.put("Akku", t / 10f);
            int status = b.getIntExtra(BatteryManager.EXTRA_STATUS, 0);
            int volt = b.getIntExtra(BatteryManager.EXTRA_VOLTAGE, 0);
            boolean charging = status == BatteryManager.BATTERY_STATUS_CHARGING
                    || status == BatteryManager.BATTERY_STATUS_FULL;
            StringBuilder sb = new StringBuilder();
            sb.append("Akku ").append(s.batLevel).append(" %");
            if (charging) sb.append(" · lädt");
            BatteryManager bm = (BatteryManager) ctx.getSystemService(Context.BATTERY_SERVICE);
            if (bm != null) {
                long ua = bm.getLongProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW);
                if (ua != 0 && ua != Long.MIN_VALUE) {
                    // Hersteller liefern µA (manche mA); Vorzeichen ist uneinheitlich -> Betrag
                    long ma = Math.abs(ua) > 20000 ? Math.abs(ua) / 1000 : Math.abs(ua);
                    sb.append(" · ").append(charging ? "+" : "-").append(ma).append(" mA");
                }
            }
            if (volt > 0) sb.append(String.format(Locale.GERMANY, " · %.2f V", volt / 1000f));
            s.batInfo = sb.toString();
        }

        // ---- Temperaturen: sysfs, danach dumpsys (nur mit DUMP-Recht), danach Root
        Map<String, Float> zones = readSysfsZones(s, root);
        boolean haveZones = !zones.isEmpty();
        Map<String, Float> dump = null;
        if (hasDump(ctx)) dump = readDumpTemps(false);
        else if (root) dump = readDumpTemps(true);

        Map<String, Float> raw = new LinkedHashMap<>();
        raw.putAll(zones);
        if (dump != null && !dump.isEmpty()) {
            for (Map.Entry<String, Float> e : dump.entrySet()) raw.put("hal:" + e.getKey(), e.getValue());
        }
        s.srcTemp = (haveZones ? "sysfs" : "") + (dump != null && !dump.isEmpty()
                ? (haveZones ? "+" : "") + (hasDump(ctx) ? "dumpsys" : "su-dumpsys") : "");
        if (s.srcTemp.isEmpty()) s.srcTemp = "nur Akku";
        classify(raw, temps, s);

        // ---- CPU-Last
        s.cpuPct = readCpuLoad(ctx, s, root);

        // ---- GPU-Last
        s.gpuPct = readGpuLoad(s, root);

        // ---- RAM
        ActivityManager am = (ActivityManager) ctx.getSystemService(Context.ACTIVITY_SERVICE);
        ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
        am.getMemoryInfo(mi);
        if (mi.totalMem > 0) {
            long used = mi.totalMem - mi.availMem;
            s.ramPct = Math.round(used * 100f / mi.totalMem);
            s.ramText = String.format(Locale.GERMANY, "%.1f / %.1f GB", used / 1e9, mi.totalMem / 1e9);
        }
        long[] swap = readSwap();
        if (swap != null && swap[0] > 0) {
            long used = swap[0] - swap[1];
            s.swapText = String.format(Locale.GERMANY, "Swap %.1f / %.1f GB", used / 1e9, swap[0] / 1e9);
        }
        return s;
    }

    // ------------------------------------------------------------------ Temperaturen einordnen

    private static final String[][] KNOWN = {
            // Teilstring im Zonen-/Sensornamen -> Anzeigename
            {"modem", "Modem"}, {"mdm", "Modem"}, {"nr_", "Modem"}, {"pa_", "Modem"},
            {"npu", "NPU"}, {"apu", "NPU"}, {"nsp", "NPU"},
            {"usb", "USB"}, {"charger", "Ladechip"}, {"chg", "Ladechip"},
            {"display", "Display"}, {"lcd", "Display"}, {"panel", "Display"},
            {"camera", "Kamera"}, {"wifi", "WLAN"}, {"wlan", "WLAN"},
            {"ddr", "RAM"}, {"mem", "RAM"}, {"flash", "Speicher"}, {"ufs", "Speicher"},
    };

    private static void classify(Map<String, Float> raw, Map<String, Float> out, Snapshot s) {
        float cpu = Float.NaN, gpu = Float.NaN, skin = Float.NaN, soc = Float.NaN;
        Map<String, Float> known = new LinkedHashMap<>();
        Map<String, Float> other = new LinkedHashMap<>();

        for (Map.Entry<String, Float> e : raw.entrySet()) {
            String name = e.getKey().replace("hal:", "").toLowerCase(Locale.ROOT);
            float v = e.getValue();
            if (name.contains("battery") || name.startsWith("batt") || name.contains("bms")) {
                if (!out.containsKey("Akku")) out.put("Akku", v);
            } else if (name.contains("gpu") || name.contains("mali") || name.contains("kgsl")) {
                gpu = Float.isNaN(gpu) ? v : Math.max(gpu, v);
            } else if (name.contains("cpu") || name.contains("big") || name.contains("little")
                    || name.contains("mid") || name.contains("prime") || name.contains("gold")
                    || name.contains("silver")) {
                cpu = Float.isNaN(cpu) ? v : Math.max(cpu, v);
            } else if (name.contains("skin") || name.contains("shell") || name.contains("case")
                    || name.contains("quiet") || name.contains("xo_therm") || name.contains("back")) {
                skin = Float.isNaN(skin) ? v : Math.max(skin, v);
            } else if (name.contains("soc") || name.startsWith("ap_")
                    || name.contains("tsens") || name.contains("cluster")) {
                soc = Float.isNaN(soc) ? v : Math.max(soc, v);
            } else {
                String label = null;
                for (String[] k : KNOWN) if (name.contains(k[0])) { label = k[1]; break; }
                if (label != null) {
                    Float old = known.get(label);
                    known.put(label, old == null ? v : Math.max(old, v));
                } else {
                    String l = name.replace('_', ' ').replace('-', ' ').trim();
                    if (l.length() > 12) l = l.substring(0, 12);
                    if (!l.isEmpty()) other.put(l, v);
                }
            }
        }
        if (Float.isNaN(cpu)) cpu = soc; // Ersatz, wenn es keinen reinen CPU-Sensor gibt
        else if (!Float.isNaN(soc)) other.put("SoC", soc);

        LinkedHashMap<String, Float> ordered = new LinkedHashMap<>();
        if (out.containsKey("Akku")) ordered.put("Akku", out.get("Akku"));
        if (!Float.isNaN(cpu)) ordered.put("CPU", cpu);
        if (!Float.isNaN(gpu)) ordered.put("GPU", gpu);
        if (!Float.isNaN(skin)) ordered.put("Gehäuse", skin);
        ordered.putAll(known);
        // unbekannte Sensoren: die heißesten zuerst
        List<Map.Entry<String, Float>> rest = new ArrayList<>(other.entrySet());
        Collections.sort(rest, (a, b) -> Float.compare(b.getValue(), a.getValue()));
        for (Map.Entry<String, Float> e : rest) ordered.put(e.getKey(), e.getValue());

        int i = 0;
        for (Map.Entry<String, Float> e : ordered.entrySet()) {
            if (i >= SLOTS) break;
            s.tLabel[i] = e.getKey();
            s.tValue[i] = e.getValue();
            i++;
        }
        s.tCount = i;
    }

    // ------------------------------------------------------------------ sysfs-Zonen

    private static Map<String, Float> readSysfsZones(Snapshot s, boolean root) {
        Map<String, Float> m = new LinkedHashMap<>();
        File dir = new File("/sys/class/thermal");
        File[] zs = dir.listFiles();
        if (zs == null) {
            if (root) return readZonesViaRoot(s);
            return m;
        }
        for (File z : zs) {
            if (!z.getName().startsWith("thermal_zone")) continue;
            s.sysfsZones++;
            String type = readFile(new File(z, "type"));
            String temp = readFile(new File(z, "temp"));
            if (type == null || temp == null) continue;
            s.sysfsReadable++;
            Float v = normalize(temp.trim());
            if (v != null) m.put(type.trim(), v);
        }
        if (m.isEmpty() && root) return readZonesViaRoot(s);
        return m;
    }

    private static Map<String, Float> readZonesViaRoot(Snapshot s) {
        Map<String, Float> m = new LinkedHashMap<>();
        String out = exec(true, "for z in /sys/class/thermal/thermal_zone*; do "
                + "echo \"$(cat $z/type)=$(cat $z/temp)\"; done");
        if (out == null) return m;
        for (String line : out.split("\n")) {
            int i = line.lastIndexOf('=');
            if (i <= 0) continue;
            s.sysfsZones++;
            Float v = normalize(line.substring(i + 1).trim());
            if (v != null) { s.sysfsReadable++; m.put(line.substring(0, i).trim(), v); }
        }
        return m;
    }

    /** Milligrad / Zehntelgrad / Grad -> Grad, unsinnige Werte -> null. */
    private static Float normalize(String t) {
        try {
            float v = Float.parseFloat(t);
            if (Math.abs(v) >= 1000) v /= 1000f;
            else if (v > 150) v /= 10f;
            if (v < 5 || v > 120) return null;
            return v;
        } catch (NumberFormatException e) {
            return null;
        }
    }

    // ------------------------------------------------------------------ dumpsys thermalservice

    private static Map<String, Float> readDumpTemps(boolean viaRoot) {
        long now = System.currentTimeMillis();
        if (now - dumpTempAt < 4000) return dumpTempCache;
        dumpTempAt = now;
        String out = exec(viaRoot, "dumpsys thermalservice");
        Map<String, Float> m = new LinkedHashMap<>();
        if (out != null) {
            int start = out.indexOf("Current temperatures from HAL");
            if (start >= 0) {
                String[] lines = out.substring(start).split("\n");
                for (int i = 1; i < lines.length; i++) {
                    Matcher mt = HAL_TEMP.matcher(lines[i]);
                    if (mt.find()) {
                        try {
                            float v = Float.parseFloat(mt.group(1));
                            if (v > 0 && v < 150) m.put(mt.group(3).trim(), v);
                        } catch (NumberFormatException ignored) { }
                    } else if (!lines[i].trim().isEmpty()) {
                        break; // Abschnitt zu Ende
                    }
                }
            }
        }
        dumpTempCache = m;
        return m;
    }

    // ------------------------------------------------------------------ CPU-Last

    private static final Pattern CPUINFO_TOTAL =
            Pattern.compile("([\\d.]+)%\\s+TOTAL:");

    private static int readCpuLoad(Context ctx, Snapshot s, boolean root) {
        // 1) /proc/stat (auf neueren Android-Versionen für Apps meist gesperrt)
        long[] st = readProcStat(false);
        if (st == null && root) st = readProcStat(true);
        if (st != null) {
            s.srcCpu = root && !canReadProcStat() ? "su /proc/stat" : "/proc/stat";
            int pct = -1;
            if (lastTotal >= 0 && st[0] > lastTotal) {
                float dT = st[0] - lastTotal, dI = st[1] - lastIdle;
                pct = Math.max(0, Math.min(100, Math.round((dT - dI) * 100f / dT)));
            }
            lastTotal = st[0];
            lastIdle = st[1];
            if (pct >= 0) return pct;
            return -1; // erster Wert nach dem Start
        }
        // 2) dumpsys cpuinfo
        if (hasDump(ctx) || root) {
            long now = System.currentTimeMillis();
            if (now - dumpCpuAt >= 3000) {
                dumpCpuAt = now;
                String out = exec(!hasDump(ctx), "dumpsys cpuinfo");
                dumpCpuCache = -1;
                if (out != null) {
                    Matcher m = CPUINFO_TOTAL.matcher(out);
                    if (m.find()) {
                        try {
                            dumpCpuCache = Math.min(100, Math.round(Float.parseFloat(m.group(1))));
                        } catch (NumberFormatException ignored) { }
                    }
                }
            }
            if (dumpCpuCache >= 0) s.srcCpu = "dumpsys cpuinfo";
            return dumpCpuCache;
        }
        return -1;
    }

    private static boolean canReadProcStat() {
        return readFile(new File("/proc/stat")) != null;
    }

    private static long[] readProcStat(boolean viaRoot) {
        String txt = viaRoot ? exec(true, "head -n 1 /proc/stat") : readFirstLine("/proc/stat");
        if (txt == null) return null;
        String line = txt.split("\n")[0].trim();
        if (!line.startsWith("cpu")) return null;
        String[] p = line.split("\\s+");
        if (p.length < 5) return null;
        try {
            long total = 0;
            for (int i = 1; i < p.length && i <= 8; i++) total += Long.parseLong(p[i]);
            long idle = Long.parseLong(p[4]) + (p.length > 5 ? Long.parseLong(p[5]) : 0);
            return new long[]{total, idle};
        } catch (NumberFormatException e) {
            return null;
        }
    }

    // ------------------------------------------------------------------ GPU-Last

    private static final String[] GPU_FILES = {
            "/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage",   // Qualcomm Adreno
            "/sys/kernel/ged/hal/gpu_utilization",            // MediaTek (Mali) – auch Dimensity 8400
            "/sys/kernel/debug/ged/hal/gpu_utilization",
            "/sys/module/ged/parameters/gpu_loading",
            "/sys/kernel/gpu/gpu_busy",
            "/sys/class/misc/mali0/device/utilisation",
            "/sys/devices/platform/soc/soc:mali/utilisation",
    };

    private static int readGpuLoad(Snapshot s, boolean root) {
        for (String path : GPU_FILES) {
            String t = readFile(new File(path));
            int v = firstInt(t);
            if (v >= 0) { s.srcGpu = path; return Math.min(100, v); }
        }
        // devfreq-Knoten mit "mali" im Namen
        File[] dev = new File("/sys/class/devfreq").listFiles();
        if (dev != null) {
            for (File d : dev) {
                if (!d.getName().toLowerCase(Locale.ROOT).contains("mali")) continue;
                int v = firstInt(readFile(new File(d, "load")));
                if (v >= 0) { s.srcGpu = d.getName(); return Math.min(100, v); }
            }
        }
        if (root) {
            for (String path : GPU_FILES) {
                int v = firstInt(exec(true, "cat " + path));
                if (v >= 0) { s.srcGpu = "su " + path; return Math.min(100, v); }
            }
        }
        return -1;
    }

    private static int firstInt(String t) {
        if (t == null) return -1;
        Matcher m = Pattern.compile("\\d+").matcher(t);
        if (!m.find()) return -1;
        try { return Integer.parseInt(m.group()); } catch (NumberFormatException e) { return -1; }
    }

    // ------------------------------------------------------------------ RAM / Swap

    private static long[] readSwap() {
        try (BufferedReader r = new BufferedReader(new FileReader0("/proc/meminfo"))) {
            long total = -1, free = -1;
            String line;
            while ((line = r.readLine()) != null) {
                if (line.startsWith("SwapTotal:")) total = kb(line);
                else if (line.startsWith("SwapFree:")) free = kb(line);
            }
            if (total >= 0 && free >= 0) return new long[]{total, free};
        } catch (Exception ignored) { }
        return null;
    }

    private static long kb(String line) {
        Matcher m = Pattern.compile("(\\d+)").matcher(line);
        return m.find() ? Long.parseLong(m.group()) * 1024L : -1;
    }

    /** InputStreamReader auf eine Datei, ohne java.io.FileReader (wegen Zeichensatz-Warnungen). */
    private static final class FileReader0 extends InputStreamReader {
        FileReader0(String path) throws java.io.IOException {
            super(new FileInputStream(path));
        }
    }

    // ------------------------------------------------------------------ Hilfen

    static String readFile(File f) {
        try (InputStream in = new FileInputStream(f)) {
            ByteArrayOutputStream bo = new ByteArrayOutputStream();
            byte[] buf = new byte[512];
            int n;
            while ((n = in.read(buf)) > 0 && bo.size() < 8192) bo.write(buf, 0, n);
            return bo.toString("UTF-8");
        } catch (Exception e) {
            return null;
        }
    }

    private static String readFirstLine(String path) {
        try (BufferedReader r = new BufferedReader(new FileReader0(path))) {
            return r.readLine();
        } catch (Exception e) {
            return null;
        }
    }

    /** Führt einen Shell-Befehl aus (optional per su). Gibt null bei Fehler/Timeout zurück. */
    static String exec(boolean viaRoot, String cmd) {
        Process p = null;
        try {
            String[] argv = viaRoot ? new String[]{"su", "-c", cmd} : new String[]{"sh", "-c", cmd};
            p = new ProcessBuilder(argv).redirectErrorStream(true).start();
            ByteArrayOutputStream bo = new ByteArrayOutputStream();
            try (InputStream in = p.getInputStream()) {
                byte[] buf = new byte[8192];
                int n;
                while ((n = in.read(buf)) > 0 && bo.size() < 1_000_000) bo.write(buf, 0, n);
            }
            if (!p.waitFor(3, TimeUnit.SECONDS)) { p.destroyForcibly(); return null; }
            return bo.toString("UTF-8");
        } catch (Exception e) {
            return null;
        } finally {
            if (p != null) p.destroy();
        }
    }
}
