package de.darthridar.systemwidget;

import android.app.PendingIntent;
import android.appwidget.AppWidgetManager;
import android.appwidget.AppWidgetProvider;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.view.View;
import android.widget.RemoteViews;

import java.util.Locale;

public class SysWidgetProvider extends AppWidgetProvider {

    private static final int[] TROW = {R.id.trow0, R.id.trow1, R.id.trow2, R.id.trow3,
            R.id.trow4, R.id.trow5, R.id.trow6, R.id.trow7};
    private static final int[] TL = {R.id.tl0, R.id.tl1, R.id.tl2, R.id.tl3,
            R.id.tl4, R.id.tl5, R.id.tl6, R.id.tl7};
    private static final int[] TV = {R.id.tv0, R.id.tv1, R.id.tv2, R.id.tv3,
            R.id.tv4, R.id.tv5, R.id.tv6, R.id.tv7};

    static volatile Sensors.Snapshot last;

    @Override
    public void onEnabled(Context ctx) {
        WidgetService.start(ctx);
    }

    @Override
    public void onUpdate(Context ctx, AppWidgetManager mgr, int[] ids) {
        render(ctx, last);
        WidgetService.start(ctx);
    }

    @Override
    public void onDisabled(Context ctx) {
        ctx.stopService(new Intent(ctx, WidgetService.class));
    }

    /** Zeichnet das Widget neu (alle Instanzen). */
    static void render(Context ctx, Sensors.Snapshot s) {
        AppWidgetManager mgr = AppWidgetManager.getInstance(ctx);
        int[] ids = mgr.getAppWidgetIds(new ComponentName(ctx, SysWidgetProvider.class));
        if (ids == null || ids.length == 0) return;

        RemoteViews rv = new RemoteViews(ctx.getPackageName(), R.layout.widget);
        Intent open = new Intent(ctx, MainActivity.class);
        rv.setOnClickPendingIntent(R.id.root, PendingIntent.getActivity(
                ctx, 0, open, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT));

        if (s == null) {
            rv.setTextViewText(R.id.hdr, "System-Widget · lädt …");
            for (int i = 0; i < Sensors.SLOTS; i++) rv.setViewVisibility(TROW[i], View.GONE);
            setLoad(rv, R.id.lv_cpu, R.id.bar_cpu, -1);
            setLoad(rv, R.id.lv_gpu, R.id.bar_gpu, -1);
            setLoad(rv, R.id.lv_ram, R.id.bar_ram, -1);
            rv.setTextViewText(R.id.ram_detail, "");
            rv.setTextViewText(R.id.swap_detail, "");
        } else {
            rv.setTextViewText(R.id.hdr, s.batInfo.isEmpty() ? "System" : s.batInfo);
            for (int i = 0; i < Sensors.SLOTS; i++) {
                if (i < s.tCount) {
                    rv.setViewVisibility(TROW[i], View.VISIBLE);
                    rv.setTextViewText(TL[i], s.tLabel[i]);
                    rv.setTextViewText(TV[i], String.format(Locale.GERMANY, "%.1f °C", s.tValue[i]));
                } else {
                    rv.setViewVisibility(TROW[i], View.GONE);
                }
            }
            setLoad(rv, R.id.lv_cpu, R.id.bar_cpu, s.cpuPct);
            setLoad(rv, R.id.lv_gpu, R.id.bar_gpu, s.gpuPct);
            setLoad(rv, R.id.lv_ram, R.id.bar_ram, s.ramPct);
            rv.setTextViewText(R.id.ram_detail, s.ramText);
            rv.setTextViewText(R.id.swap_detail, s.swapText);
        }
        mgr.updateAppWidget(ids, rv);
    }

    private static void setLoad(RemoteViews rv, int textId, int barId, int pct) {
        rv.setTextViewText(textId, pct < 0 ? "–" : pct + " %");
        rv.setProgressBar(barId, 100, Math.max(0, pct), false);
    }
}
