package com.amine.os;

import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RadialGradient;
import android.graphics.Shader;
import android.os.Handler;
import android.os.Looper;
import android.service.wallpaper.WallpaperService;
import android.view.SurfaceHolder;

/**
 * The live-wallpaper animation. Top-level (not an inner class) on purpose:
 * build-tools 34 d8 (8.2.2-dev) NPEs when dexing inner classes here. It extends
 * WallpaperService.Engine via a qualified super (service.super()).
 */
public class AmineEngine extends WallpaperService.Engine {
    private final Handler h = new Handler(Looper.getMainLooper());
    private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
    private boolean visible = false;
    private int w, hgt;
    private final long t0 = System.currentTimeMillis();
    private static final int N = 60;
    private final float[] px = new float[N], py = new float[N], pv = new float[N], pr = new float[N];
    private final Runnable frame = this::draw;

    AmineEngine(WallpaperService svc) {
        svc.super();
        java.util.Random rnd = new java.util.Random(7);
        for (int i = 0; i < N; i++) {
            px[i] = rnd.nextFloat(); py[i] = rnd.nextFloat();
            pv[i] = 0.02f + rnd.nextFloat() * 0.06f;
            pr[i] = 1.5f + rnd.nextFloat() * 3.5f;
        }
    }

    @Override public void onVisibilityChanged(boolean vis) {
        visible = vis;
        if (vis) h.post(frame); else h.removeCallbacks(frame);
    }
    @Override public void onSurfaceChanged(SurfaceHolder hld, int f, int ww, int hh) { w = ww; hgt = hh; }
    @Override public void onSurfaceDestroyed(SurfaceHolder hld) { visible = false; h.removeCallbacks(frame); }

    private void draw() {
        SurfaceHolder hld = getSurfaceHolder();
        Canvas c = null;
        try { c = hld.lockCanvas(); if (c != null) render(c); }
        finally { if (c != null) hld.unlockCanvasAndPost(c); }
        h.removeCallbacks(frame);
        if (visible) h.postDelayed(frame, 33); // ~30 fps
    }

    private void render(Canvas c) {
        float t = (System.currentTimeMillis() - t0) / 1000f;
        c.drawColor(Color.rgb(8, 8, 12));
        float pulse = 0.5f + 0.5f * (float) Math.sin(t * 0.6);
        float cx = w * 0.5f, cy = hgt * 0.42f;
        float rad = Math.max(w, hgt) * (0.35f + 0.08f * pulse);
        p.setShader(new RadialGradient(cx, cy, rad,
                Color.argb((int) (70 + 40 * pulse), 212, 175, 55), Color.argb(0, 212, 175, 55),
                Shader.TileMode.CLAMP));
        c.drawRect(0, 0, w, hgt, p);
        p.setShader(null);
        for (int i = 0; i < N; i++) {
            float y = (py[i] - (pv[i] * t)) % 1f; if (y < 0) y += 1f;
            float x = px[i] + 0.02f * (float) Math.sin(t * 0.5 + i);
            float a = 0.35f + 0.45f * (float) Math.sin(t * 1.3 + i * 0.7);
            p.setColor(Color.argb((int) (120 * Math.max(0.1f, a)), 212, 175, 55));
            c.drawCircle((x % 1f) * w, y * hgt, pr[i], p);
        }
        p.setColor(Color.argb(230, 212, 175, 55));
        p.setTextAlign(Paint.Align.CENTER);
        p.setFakeBoldText(true);
        p.setTextSize(w * 0.11f);
        c.drawText("AMINE OS", cx, cy, p);
        p.setFakeBoldText(false);
        p.setColor(Color.argb(170, 255, 120, 20));
        p.setTextSize(w * 0.035f);
        c.drawText("Kirin 659 \u00b7 Kali inside", cx, cy + w * 0.09f, p);
    }
}
