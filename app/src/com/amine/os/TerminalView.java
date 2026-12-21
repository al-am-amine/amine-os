package com.amine.os;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.util.AttributeSet;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;

import java.io.OutputStream;

/**
 * AMINE OS terminal view — a compact VT100/ANSI emulator + renderer, ours.
 * Covers what interactive Kali tools use: cursor moves, erase, SGR colors,
 * scroll region, autowrap. Good enough for bash, apt, nmap, msfconsole, vim.
 */
public class TerminalView extends View {
    private int cols = 80, rows = 24;
    private char[][] screen;
    private int[][] fg, bg;
    private boolean[][] bold;
    private int cx, cy;
    private int curFg = 7, curBg = 0, scrTop, scrBot;
    private boolean curBoldAttr = false, autowrap = true;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private float chW, chH, baseline;
    private OutputStream pty;
    private boolean localEcho = false; // true in pipe fallback (no PTY echoes input)
    private final Handler ui = new Handler(Looper.getMainLooper());

    // xterm 16-color palette
    private static final int[] PAL = {
        0xff000000, 0xffcc0000, 0xff4e9a06, 0xffc4a000, 0xff3465a4, 0xff75507b,
        0xff06989a, 0xffd3d7cf, 0xff555753, 0xffef2929, 0xff8ae234, 0xfffce94f,
        0xff729fcf, 0xffad7fa8, 0xff34e2e2, 0xffeeeeec
    };

    public TerminalView(Context c) { super(c); init(); }
    public TerminalView(Context c, AttributeSet a) { super(c, a); init(); }

    private void init() {
        setFocusable(true); setFocusableInTouchMode(true);
        setBackgroundColor(Color.rgb(8, 8, 10));
        paint.setTypeface(Typeface.MONOSPACE);
        paint.setTextSize(28f);
        chW = paint.measureText("M");
        Paint.FontMetrics fm = paint.getFontMetrics();
        chH = fm.descent - fm.ascent; baseline = -fm.ascent;
        alloc();
    }

    public void attach(OutputStream ptyOut) { this.pty = ptyOut; }
    public void setLocalEcho(boolean v) { this.localEcho = v; }

    private void alloc() {
        screen = new char[rows][cols]; fg = new int[rows][cols];
        bg = new int[rows][cols]; bold = new boolean[rows][cols];
        for (int y = 0; y < rows; y++) clearLine(y);
        cx = cy = 0; scrTop = 0; scrBot = rows - 1;
    }

    private void clearLine(int y) {
        for (int x = 0; x < cols; x++) { screen[y][x] = ' '; fg[y][x] = 7; bg[y][x] = 0; bold[y][x] = false; }
    }

    @Override protected void onSizeChanged(int w, int h, int ow, int oh) {
        int nc = Math.max(8, (int) (w / chW));
        int nr = Math.max(4, (int) (h / chH));
        if (nc != cols || nr != rows) {
            cols = nc; rows = nr; alloc();
            if (session != null) session.setSize(cols, rows);
        }
    }

    private TermSession session;
    public void setSession(TermSession s) { session = s; if (s != null) s.setSize(cols, rows); }
    public int cols() { return cols; } public int rows() { return rows; }

    // ---- feed bytes from the PTY ----
    private int state = 0;            // 0 normal, 1 esc, 2 csi
    private final StringBuilder parm = new StringBuilder();

    public void feed(byte[] data, int len) {
        for (int i = 0; i < len; i++) put((char) (data[i] & 0xff));
        ui.post(this::invalidate);
    }

    private void put(char ch) {
        switch (state) {
            case 0:
                if (ch == 0x1b) { state = 1; return; }
                ctrlOrPrint(ch); return;
            case 1:
                if (ch == '[') { state = 2; parm.setLength(0); }
                else if (ch == ']') { state = 3; parm.setLength(0); } // OSC, swallow to BEL
                else { state = 0; if (ch == 'c') reset(); }
                return;
            case 2:
                if ((ch >= '0' && ch <= '9') || ch == ';' || ch == '?') { parm.append(ch); return; }
                csi(ch); state = 0; return;
            case 3:
                if (ch == 7 || ch == 0x1b) state = 0; return;
        }
    }

    private void ctrlOrPrint(char ch) {
        switch (ch) {
            case '\r': cx = 0; return;
            case '\n': lf(); return;
            case '\b': if (cx > 0) cx--; return;
            case '\t': cx = Math.min(cols - 1, (cx + 8) & ~7); return;
            case 7: return;
            default:
                if (ch < 32) return;
                if (cx >= cols) { if (autowrap) { cx = 0; lf(); } else cx = cols - 1; }
                screen[cy][cx] = ch; fg[cy][cx] = curFg; bg[cy][cx] = curBg; bold[cy][cx] = curBoldAttr;
                cx++;
        }
    }

    private void lf() {
        if (cy == scrBot) scrollUp();
        else if (cy < rows - 1) cy++;
    }

    private void scrollUp() {
        for (int y = scrTop; y < scrBot; y++) {
            screen[y] = screen[y + 1]; fg[y] = fg[y + 1]; bg[y] = bg[y + 1]; bold[y] = bold[y + 1];
        }
        screen[scrBot] = new char[cols]; fg[scrBot] = new int[cols]; bg[scrBot] = new int[cols]; bold[scrBot] = new boolean[cols];
        clearLine(scrBot);
    }

    private int[] args(int def) {
        String[] p = parm.toString().replace("?", "").split(";");
        int[] r = new int[Math.max(1, p.length)];
        for (int i = 0; i < r.length; i++) {
            try { r[i] = (i < p.length && !p[i].isEmpty()) ? Integer.parseInt(p[i]) : def; }
            catch (Exception e) { r[i] = def; }
        }
        return r;
    }

    private void csi(char cmd) {
        int[] a = args(0);
        switch (cmd) {
            case 'A': cy = Math.max(scrTop, cy - Math.max(1, a[0])); break;
            case 'B': cy = Math.min(scrBot, cy + Math.max(1, a[0])); break;
            case 'C': cx = Math.min(cols - 1, cx + Math.max(1, a[0])); break;
            case 'D': cx = Math.max(0, cx - Math.max(1, a[0])); break;
            case 'G': cx = clamp(a[0] - 1, 0, cols - 1); break;
            case 'H': case 'f':
                cy = clamp((a.length > 0 ? a[0] : 1) - 1, 0, rows - 1);
                cx = clamp((a.length > 1 ? a[1] : 1) - 1, 0, cols - 1); break;
            case 'J': eraseDisplay(a[0]); break;
            case 'K': eraseLine(a[0]); break;
            case 'm': sgr(a); break;
            case 'r': scrTop = clamp((a.length > 0 ? a[0] : 1) - 1, 0, rows - 1);
                      scrBot = clamp((a.length > 1 ? a[1] : rows) - 1, 0, rows - 1); cx = cy = 0; break;
            case 'd': cy = clamp(a[0] - 1, 0, rows - 1); break;
            default: break;
        }
    }

    private void eraseDisplay(int m) {
        if (m == 2 || m == 3) { for (int y = 0; y < rows; y++) clearLine(y); cx = cy = 0; }
        else if (m == 0) { for (int x = cx; x < cols; x++) screen[cy][x] = ' '; for (int y = cy + 1; y < rows; y++) clearLine(y); }
        else { for (int x = 0; x <= cx; x++) screen[cy][x] = ' '; for (int y = 0; y < cy; y++) clearLine(y); }
    }

    private void eraseLine(int m) {
        if (m == 0) for (int x = cx; x < cols; x++) blank(cy, x);
        else if (m == 1) for (int x = 0; x <= cx; x++) blank(cy, x);
        else clearLine(cy);
    }

    private void blank(int y, int x) { screen[y][x] = ' '; fg[y][x] = 7; bg[y][x] = 0; bold[y][x] = false; }

    private void sgr(int[] a) {
        for (int v : a) {
            if (v == 0) { curFg = 7; curBg = 0; curBoldAttr = false; }
            else if (v == 1) curBoldAttr = true;
            else if (v == 22) curBoldAttr = false;
            else if (v >= 30 && v <= 37) curFg = v - 30;
            else if (v >= 90 && v <= 97) curFg = v - 90 + 8;
            else if (v >= 40 && v <= 47) curBg = v - 40;
            else if (v >= 100 && v <= 107) curBg = v - 100 + 8;
            else if (v == 39) curFg = 7; else if (v == 49) curBg = 0;
        }
    }

    private void reset() { curFg = 7; curBg = 0; curBoldAttr = false; for (int y = 0; y < rows; y++) clearLine(y); cx = cy = 0; }
    private int clamp(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

    @Override protected void onDraw(Canvas c) {
        for (int y = 0; y < rows; y++) {
            float yp = y * chH;
            for (int x = 0; x < cols; x++) {
                if (bg[y][x] != 0) { paint.setColor(PAL[bg[y][x] & 15]); c.drawRect(x * chW, yp, (x + 1) * chW, yp + chH, paint); }
            }
            for (int x = 0; x < cols; x++) {
                char ch = screen[y][x];
                if (ch != ' ' && ch != 0) {
                    paint.setColor(PAL[fg[y][x] & 15]);
                    paint.setFakeBoldText(bold[y][x]);
                    c.drawText(String.valueOf(ch), x * chW, yp + baseline, paint);
                }
            }
        }
        // cursor
        paint.setColor(0x9900e678);
        c.drawRect(cx * chW, cy * chH, (cx + 1) * chW, cy * chH + chH, paint);
    }

    // ---- input ----
    @Override public boolean onCheckIsTextEditor() { return true; }

    @Override public InputConnection onCreateInputConnection(EditorInfo o) {
        o.inputType = EditorInfo.TYPE_NULL;
        o.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN;
        return new TermInput(this);
    }

    @Override public boolean onKeyDown(int code, KeyEvent e) {
        byte[] b = null;
        switch (code) {
            case KeyEvent.KEYCODE_ENTER: b = new byte[]{'\r'}; break;
            case KeyEvent.KEYCODE_DEL: b = new byte[]{127}; break;
            case KeyEvent.KEYCODE_TAB: b = new byte[]{9}; break;
            case KeyEvent.KEYCODE_DPAD_UP: b = esc("A"); break;
            case KeyEvent.KEYCODE_DPAD_DOWN: b = esc("B"); break;
            case KeyEvent.KEYCODE_DPAD_RIGHT: b = esc("C"); break;
            case KeyEvent.KEYCODE_DPAD_LEFT: b = esc("D"); break;
            default:
                int u = e.getUnicodeChar(e.getMetaState());
                if (e.isCtrlPressed()) { int c = Character.toUpperCase(u); if (c >= '@' && c <= '_') b = new byte[]{(byte) (c - '@')}; }
                else if (u != 0) b = new String(Character.toChars(u)).getBytes();
        }
        if (b != null) { send(b); return true; }
        return super.onKeyDown(code, e);
    }

    private byte[] esc(String s) { return ("\u001b[" + s).getBytes(); }

    void send(byte[] b) {
        if (pty == null) return;
        if (localEcho) { byte[] e = b; if (e.length == 1 && e[0] == '\r') e = new byte[]{'\r', '\n'}; feed(e, e.length); }
        try { pty.write(b); pty.flush(); } catch (Exception ignored) {}
    }
}
