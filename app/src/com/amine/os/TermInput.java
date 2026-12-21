package com.amine.os;

import android.view.KeyEvent;
import android.view.inputmethod.BaseInputConnection;

/**
 * Keyboard bridge for TerminalView. Top-level (not an inner class) on purpose:
 * build-tools 34 d8 (8.2.2-dev) NPEs when dexing inner classes here.
 */
final class TermInput extends BaseInputConnection {
    private final TerminalView term;

    TermInput(TerminalView v) { super(v, false); this.term = v; }

    @Override public boolean commitText(CharSequence t, int n) { term.send(t.toString().getBytes()); return true; }
    @Override public boolean sendKeyEvent(KeyEvent e) { return term.onKeyDown(e.getKeyCode(), e); }
    @Override public boolean deleteSurroundingText(int a, int b) { term.send(new byte[]{127}); return true; }
}
