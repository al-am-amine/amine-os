package com.amine.os;

import android.content.Context;

import java.io.File;
import java.util.ArrayList;
import java.util.List;
import javax.crypto.SecretKey;

/**
 * AMINE OS vault: PIN-locked, AES-256-GCM encrypted notes in app-private storage.
 * Supports a duress PIN that silently wipes the vault then shows it empty
 * (panic code). Top-level helper class (no inner classes, for d8).
 *
 * vault.cfg lines: salt=<b64>  verify=<blob>  [dsalt=<b64> dverify=<blob>]
 * vault.dat: one encrypted note blob per line.
 */
final class Vault {
    private static final String TOKEN = "AMINE-OS-VAULT-OK";
    static final int R_WRONG = 0, R_OK = 1, R_DURESS = 2;

    private static File cfg(Context c) { return new File(c.getFilesDir(), "vault.cfg"); }
    private static File dat(Context c) { return new File(c.getFilesDir(), "vault.dat"); }

    static boolean isInitialized(Context c) { return cfg(c).exists(); }

    private static String get(String txt, String key) {
        for (String ln : txt.split("\n")) if (ln.startsWith(key + "=")) return ln.substring(key.length() + 1);
        return null;
    }

    static void setup(Context c, char[] pin, char[] duress) throws Exception {
        byte[] salt = Crypto.newSalt();
        SecretKey k = Crypto.deriveKey(pin, salt);
        StringBuilder sb = new StringBuilder();
        sb.append("salt=").append(Crypto.b64(salt)).append('\n');
        sb.append("verify=").append(Crypto.encrypt(k, TOKEN)).append('\n');
        if (duress != null && duress.length > 0) {
            byte[] ds = Crypto.newSalt();
            SecretKey dk = Crypto.deriveKey(duress, ds);
            sb.append("dsalt=").append(Crypto.b64(ds)).append('\n');
            sb.append("dverify=").append(Crypto.encrypt(dk, TOKEN)).append('\n');
        }
        writeFile(cfg(c), sb.toString());
    }

    /** Returns R_OK (key filled), R_DURESS (wiped, key filled to a fresh empty vault), or R_WRONG. */
    static int unlock(Context c, char[] pin, SecretKey[] outKey) {
        try {
            String t = readFile(cfg(c));
            String salt = get(t, "salt"), verify = get(t, "verify");
            if (salt != null && verify != null) {
                SecretKey k = Crypto.deriveKey(pin, Crypto.unb64(salt));
                if (tokenOk(k, verify)) { outKey[0] = k; return R_OK; }
            }
            String ds = get(t, "dsalt"), dv = get(t, "dverify");
            if (ds != null && dv != null) {
                SecretKey dk = Crypto.deriveKey(pin, Crypto.unb64(ds));
                if (tokenOk(dk, dv)) { wipe(c); outKey[0] = dk; return R_DURESS; }
            }
        } catch (Exception ignored) {}
        return R_WRONG;
    }

    private static boolean tokenOk(SecretKey k, String verify) {
        try { return TOKEN.equals(Crypto.decrypt(k, verify)); } catch (Exception e) { return false; }
    }

    static void addNote(Context c, SecretKey k, String text) throws Exception {
        String line = Crypto.encrypt(k, text) + "\n";
        java.io.FileOutputStream fo = new java.io.FileOutputStream(dat(c), true);
        fo.write(line.getBytes("UTF-8")); fo.close();
    }

    static List<String> listNotes(Context c, SecretKey k) {
        List<String> out = new ArrayList<>();
        File f = dat(c);
        if (!f.exists()) return out;
        try {
            for (String ln : readFile(f).split("\n")) {
                if (ln.isEmpty()) continue;
                try { out.add(Crypto.decrypt(k, ln)); } catch (Exception e) { /* skip unreadable */ }
            }
        } catch (Exception ignored) {}
        return out;
    }

    /** Overwrite then delete the note store (best-effort secure wipe). */
    static void wipe(Context c) {
        File f = dat(c);
        try {
            if (f.exists()) {
                long n = f.length();
                java.io.FileOutputStream fo = new java.io.FileOutputStream(f);
                byte[] z = new byte[4096];
                for (long w = 0; w < n; w += z.length) fo.write(z);
                fo.getFD().sync(); fo.close();
            }
        } catch (Exception ignored) {}
        f.delete();
    }

    private static void writeFile(File f, String s) throws Exception {
        java.io.FileOutputStream fo = new java.io.FileOutputStream(f);
        fo.write(s.getBytes("UTF-8")); fo.close();
    }
    private static String readFile(File f) throws Exception {
        byte[] b = new byte[(int) f.length()];
        java.io.FileInputStream fi = new java.io.FileInputStream(f);
        int off = 0, r; while (off < b.length && (r = fi.read(b, off, b.length - off)) > 0) off += r;
        fi.close();
        return new String(b, 0, off, "UTF-8");
    }
}
