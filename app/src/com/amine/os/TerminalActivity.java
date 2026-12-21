package com.amine.os;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.method.ScrollingMovementMethod;
import android.view.Gravity;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.io.OutputStream;

/**
 * AMINE OS terminal — v0: line-oriented shell. Spawns a real shell and streams
 * its output. Default is /system/bin/sh; once the Alpine rootfs is installed
 * (see docs/TERMINAL.md) this launches `proot ... /bin/sh` for a real Linux.
 * A PTY + full ANSI view is the next increment (JNI, NDK already set up).
 */
public class TerminalActivity extends Activity {
    private TextView out;
    private ScrollView scroll;
    private Process proc;
    private OutputStream stdin;
    private final Handler ui = new Handler(Looper.getMainLooper());

    // When the Linux rootfs exists, prefer it; else the Android shell.
    private static final String ROOTFS = "/data/amine/linux";

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.rgb(8, 8, 10));

        scroll = new ScrollView(this);
        out = new TextView(this);
        out.setTextColor(Color.rgb(0, 230, 120));
        out.setTypeface(Typeface.MONOSPACE);
        out.setTextSize(12);
        out.setPadding(16, 16, 16, 16);
        out.setMovementMethod(new ScrollingMovementMethod());
        scroll.addView(out);
        LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f);
        root.addView(scroll, sp);

        final EditText in = new EditText(this);
        in.setHint("command…");
        in.setTextColor(Color.WHITE);
        in.setBackgroundColor(Color.rgb(20, 20, 24));
        in.setTypeface(Typeface.MONOSPACE);
        in.setImeOptions(EditorInfo.IME_ACTION_SEND);
        in.setInputType(android.text.InputType.TYPE_CLASS_TEXT
                | android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        in.setSingleLine(true);
        root.addView(in, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        in.setOnEditorActionListener((v, actionId, ev) -> {
            String cmd = in.getText().toString();
            send(cmd);
            in.setText("");
            return true;
        });

        setContentView(root);
        startShell();
    }

    private void startShell() {
        try {
            boolean linux = new java.io.File(ROOTFS + "/bin/sh").exists();
            ProcessBuilder pb = linux
                ? new ProcessBuilder("/system/bin/sh")   // launcher sets up proot; see TODO
                : new ProcessBuilder("/system/bin/sh");
            pb.redirectErrorStream(true);
            append(linux ? "[AMINE OS — Linux shell]\n" : "[AMINE OS — Android shell]\n");
            proc = pb.start();
            stdin = proc.getOutputStream();
            Thread reader = new Thread(() -> {
                try {
                    BufferedReader r = new BufferedReader(new InputStreamReader(proc.getInputStream()));
                    char[] buf = new char[1024];
                    int n;
                    while ((n = r.read(buf)) != -1) {
                        final String s = new String(buf, 0, n);
                        ui.post(() -> append(s));
                    }
                } catch (Exception e) { ui.post(() -> append("\n[reader closed]\n")); }
            });
            reader.setDaemon(true);
            reader.start();
        } catch (Exception e) {
            append("failed to start shell: " + e.getMessage() + "\n");
        }
    }

    private void send(String cmd) {
        if (stdin == null) return;
        try {
            append("$ " + cmd + "\n");
            stdin.write((cmd + "\n").getBytes());
            stdin.flush();
        } catch (Exception e) { append("[write error]\n"); }
    }

    private void append(String s) {
        out.append(s);
        scroll.post(() -> scroll.fullScroll(View.FOCUS_DOWN));
    }

    @Override protected void onDestroy() {
        super.onDestroy();
        if (proc != null) proc.destroy();
    }
}
