package com.amine.os;

import javax.crypto.SecretKey;

/** Holds the vault key for the unlocked app session (cleared on lock/exit). */
final class Session {
    static volatile SecretKey key;
    static void clear() { key = null; }
}
