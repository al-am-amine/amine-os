package com.amine.os;

import android.util.Base64;

import java.security.SecureRandom;
import java.security.spec.KeySpec;
import javax.crypto.Cipher;
import javax.crypto.SecretKey;
import javax.crypto.SecretKeyFactory;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.PBEKeySpec;
import javax.crypto.spec.SecretKeySpec;

/**
 * AMINE OS crypto: PBKDF2(SHA-256) key from a PIN + AES-256-GCM.
 * Top-level helper (no inner classes — build-tools 34 d8 chokes on those).
 */
final class Crypto {
    private static final int ITER = 60000, KEYLEN = 256, IVLEN = 12, SALTLEN = 16, TAGBITS = 128;
    private static final SecureRandom RNG = new SecureRandom();

    static byte[] randomBytes(int n) { byte[] b = new byte[n]; RNG.nextBytes(b); return b; }
    static byte[] newSalt() { return randomBytes(SALTLEN); }

    static SecretKey deriveKey(char[] pin, byte[] salt) throws Exception {
        KeySpec spec = new PBEKeySpec(pin, salt, ITER, KEYLEN);
        byte[] k = SecretKeyFactory.getInstance("PBKDF2WithHmacSHA256").generateSecret(spec).getEncoded();
        return new SecretKeySpec(k, "AES");
    }

    /** IV(12) || ciphertext+tag, base64. */
    static String encrypt(SecretKey key, String plain) throws Exception {
        byte[] iv = randomBytes(IVLEN);
        Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
        c.init(Cipher.ENCRYPT_MODE, key, new GCMParameterSpec(TAGBITS, iv));
        byte[] ct = c.doFinal(plain.getBytes("UTF-8"));
        byte[] out = new byte[IVLEN + ct.length];
        System.arraycopy(iv, 0, out, 0, IVLEN);
        System.arraycopy(ct, 0, out, IVLEN, ct.length);
        return Base64.encodeToString(out, Base64.NO_WRAP);
    }

    /** Throws on wrong key / tampering (GCM tag check). */
    static String decrypt(SecretKey key, String blob) throws Exception {
        byte[] in = Base64.decode(blob, Base64.NO_WRAP);
        byte[] iv = new byte[IVLEN];
        System.arraycopy(in, 0, iv, 0, IVLEN);
        Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
        c.init(Cipher.DECRYPT_MODE, key, new GCMParameterSpec(TAGBITS, iv));
        byte[] pt = c.doFinal(in, IVLEN, in.length - IVLEN);
        return new String(pt, "UTF-8");
    }

    static String b64(byte[] b) { return Base64.encodeToString(b, Base64.NO_WRAP); }
    static byte[] unb64(String s) { return Base64.decode(s, Base64.NO_WRAP); }
}
