package com.amine.os;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.os.Bundle;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

/** AMINE OS home: brand + system identity + entry to the Linux terminal. */
public class MainActivity extends Activity {
    static final int GOLD = Color.rgb(212, 175, 55);
    static final int ORANGE = Color.rgb(255, 120, 20);
    static final int BG = Color.rgb(10, 10, 12);

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER);
        root.setBackgroundColor(BG);
        int pad = dp(24);
        root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("AMINE OS");
        title.setTextColor(GOLD);
        title.setTextSize(40);
        title.setGravity(Gravity.CENTER);
        root.addView(title);

        TextView sub = new TextView(this);
        sub.setText(prop("persist.amine.version", "0.1.0") + "   •   ANE / Kirin 659");
        sub.setTextColor(ORANGE);
        sub.setTextSize(14);
        sub.setGravity(Gravity.CENTER);
        sub.setPadding(0, dp(8), 0, dp(32));
        root.addView(sub);

        root.addView(info("Android", android.os.Build.VERSION.RELEASE
                + " (SDK " + android.os.Build.VERSION.SDK_INT + ")"));
        root.addView(info("Device", android.os.Build.MODEL + " / " + android.os.Build.DEVICE));
        root.addView(info("Kernel", System.getProperty("os.version", "?")));

        Button term = new Button(this);
        term.setText("Open Linux Terminal");
        term.setAllCaps(false);
        term.setTextColor(Color.BLACK);
        term.setBackgroundColor(GOLD);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(32);
        term.setLayoutParams(lp);
        term.setOnClickListener(v ->
                startActivity(new Intent(MainActivity.this, TerminalActivity.class)));
        root.addView(term);

        Button wall = new Button(this);
        wall.setText("Set Live Wallpaper");
        wall.setAllCaps(false);
        wall.setTextColor(GOLD);
        wall.setBackgroundColor(Color.rgb(30, 30, 36));
        LinearLayout.LayoutParams wlp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        wlp.topMargin = dp(12);
        wall.setLayoutParams(wlp);
        wall.setOnClickListener(v -> {
            Intent i = new Intent(android.app.WallpaperManager.ACTION_CHANGE_LIVE_WALLPAPER)
                    .putExtra(android.app.WallpaperManager.EXTRA_LIVE_WALLPAPER_COMPONENT,
                            new android.content.ComponentName(this, LiveWallpaper.class));
            startActivity(i);
        });
        root.addView(wall);

        Button vault = new Button(this);
        vault.setText("Vault");
        vault.setAllCaps(false);
        vault.setTextColor(GOLD);
        vault.setBackgroundColor(Color.rgb(30, 30, 36));
        LinearLayout.LayoutParams vlp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        vlp.topMargin = dp(12); vault.setLayoutParams(vlp);
        vault.setOnClickListener(v -> startActivity(new Intent(MainActivity.this, VaultActivity.class)));
        root.addView(vault);

        setContentView(root);
    }

    private TextView info(String k, String val) {
        TextView t = new TextView(this);
        t.setText(k + ":  " + val);
        t.setTextColor(Color.rgb(200, 200, 205));
        t.setTextSize(14);
        t.setPadding(0, dp(4), 0, dp(4));
        return t;
    }

    private int dp(int v) { return (int) (v * getResources().getDisplayMetrics().density); }

    static String prop(String key, String def) {
        try {
            Process p = new ProcessBuilder("/system/bin/getprop", key).start();
            java.io.BufferedReader r = new java.io.BufferedReader(
                    new java.io.InputStreamReader(p.getInputStream()));
            String line = r.readLine();
            p.waitFor();
            return (line != null && !line.isEmpty()) ? line : def;
        } catch (Exception e) { return def; }
    }
}
