package com.amine.os;

import android.app.Activity;
import android.graphics.Color;
import android.os.Bundle;
import android.view.WindowManager;
import android.widget.LinearLayout;

import java.io.File;

/**
 * AMINE OS terminal — real PTY terminal (native forkpty via libamineterm.so)
 * with our own VT100/ANSI view. Runs interactive tools: bash, apt, nmap, vim,
 * msfconsole. Launches the Kali/Linux chroot when root is available (see
 * docs/TERMINAL.md), otherwise the Android shell.
 */
public class TerminalActivity extends Activity {
    private TermSession session;
    private TerminalView term;
    private Process proc;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.rgb(8, 8, 10));
        term = new TerminalView(this);
        root.addView(term, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.MATCH_PARENT));
        setContentView(root);
        term.post(this::startShell);
    }

    private void startShell() {
        session = new TermSession();
        term.setSession(session);
        term.attach(null); // set after start

        String cmd; String[] argv;
        if (new File("/data/amine/kali/bin/bash").exists() || new File("/data/amine/linux/bin/sh").exists()) {
            // root launcher does the chroot; falls through to Android sh if not root
            cmd = "/system/bin/sh";
            argv = new String[]{"sh", "-c",
                "if [ -w /dev/kmsg ] && [ -x /data/amine/amine-linux.sh ]; then exec sh /data/amine/amine-linux.sh; "
                + "else echo '[AMINE OS] Android shell (root bridge not active — Kali needs root).'; exec /system/bin/sh; fi"};
        } else {
            cmd = "/system/bin/sh";
            argv = new String[]{"sh"};
        }
        String[] env = {
            "TERM=xterm-256color", "HOME=/data/local/tmp", "PATH=/system/bin:/system/xbin",
            "PS1=amine:$ "
        };
        boolean ok = session.start(cmd, argv, env, term.cols(), term.rows());
        final java.io.InputStream in; final java.io.OutputStream out;
        if (ok) {
            in = session.in; out = session.out;
        } else {
            // EMUI blocks /dev/ptmx for non-system apps; fall back to a pipe shell.
            // Works for command output (apt, nmap, ls); raw-mode TUIs need the PTY
            // (available when this runs as a system app / under AMINE OS root).
            session = null;
            byte[] m = ("[AMINE OS] PTY unavailable on this ROM (EMUI restricts it for\r\n"
                + " non-system apps). Pipe shell active — commands run, output streams.\r\n"
                + " Full PTY works under AMINE OS (system app / root).\r\n\r\n").getBytes();
            term.feed(m, m.length);
            term.setLocalEcho(true);
            try {
                ProcessBuilder pb = new ProcessBuilder("/system/bin/sh", "-i");
                pb.redirectErrorStream(true);
                proc = pb.start();
                in = proc.getInputStream(); out = proc.getOutputStream();
            } catch (Exception e) {
                byte[] f = ("failed: " + e.getMessage() + "\r\n").getBytes(); term.feed(f, f.length); return;
            }
        }
        term.attach(out);
        Thread reader = new Thread(() -> {
            byte[] buf = new byte[4096];
            try {
                int n;
                while ((n = in.read(buf)) > 0) term.feed(buf, n);
            } catch (Exception ignored) {}
        });
        reader.setDaemon(true);
        reader.start();
        term.requestFocus();
    }

    @Override protected void onDestroy() {
        super.onDestroy();
        if (session != null) session.close();
        if (proc != null) proc.destroy();
    }
}
