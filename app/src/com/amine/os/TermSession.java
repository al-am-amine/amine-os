package com.amine.os;

import android.os.ParcelFileDescriptor;
import java.io.FileInputStream;
import java.io.FileOutputStream;

/** Thin wrapper over the native PTY (libamineterm.so). */
public class TermSession {
    static { System.loadLibrary("amineterm"); }

    private static native long nStart(String cmd, String[] argv, String[] env, int cols, int rows);
    private static native void nSetSize(int fd, int cols, int rows);
    private static native void nClose(int fd, int pid);

    private int fd = -1, pid = -1;
    private ParcelFileDescriptor pfd;
    public FileInputStream in;
    public FileOutputStream out;

    public boolean start(String cmd, String[] argv, String[] env, int cols, int rows) {
        long r = nStart(cmd, argv, env, cols, rows);
        android.util.Log.e("AMINEterm", "nStart r=" + r + " cmd=" + cmd + " cols=" + cols + " rows=" + rows);
        if (r < 0) return false;
        pid = (int) (r >> 32);
        fd = (int) (r & 0xffffffffL);
        pfd = ParcelFileDescriptor.adoptFd(fd);
        in = new FileInputStream(pfd.getFileDescriptor());
        out = new FileOutputStream(pfd.getFileDescriptor());
        return true;
    }

    public void setSize(int cols, int rows) { if (fd >= 0) nSetSize(fd, cols, rows); }

    public void close() {
        try { if (pfd != null) pfd.close(); } catch (Exception ignored) {}
        nClose(fd, pid); fd = -1; pid = -1;
    }
}
