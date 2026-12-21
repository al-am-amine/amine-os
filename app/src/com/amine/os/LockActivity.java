package com.amine.os;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.os.Bundle;
import android.text.InputType;
import android.view.Gravity;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import javax.crypto.SecretKey;

/** AMINE OS lock screen (launcher). Sets a PIN on first run (optional duress PIN
 * that silently wipes the vault), verifies it after. No inner classes (d8). */
public class LockActivity extends Activity {
    static final int GOLD = Color.rgb(212, 175, 55);

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER);
        root.setBackgroundColor(Color.rgb(10, 10, 12));
        int pad = dp(28); root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("AMINE OS");
        title.setTextColor(GOLD); title.setTextSize(34); title.setGravity(Gravity.CENTER);
        root.addView(title);

        boolean init = Vault.isInitialized(this);
        TextView hint = new TextView(this);
        hint.setText(init ? "Enter PIN" : "Create a PIN (4+ digits)");
        hint.setTextColor(Color.rgb(200, 200, 205)); hint.setGravity(Gravity.CENTER);
        hint.setPadding(0, dp(16), 0, dp(16));
        root.addView(hint);

        EditText pin = pinField(this, "PIN");
        root.addView(pin);

        EditText duress = init ? null : pinField(this, "Duress PIN (optional) — wipes vault");
        if (duress != null) root.addView(duress);

        Button go = new Button(this);
        go.setText(init ? "Unlock" : "Create");
        go.setAllCaps(false); go.setTextColor(Color.BLACK); go.setBackgroundColor(GOLD);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(20); go.setLayoutParams(lp);
        root.addView(go);

        go.setOnClickListener(v -> {
            char[] p = pin.getText().toString().toCharArray();
            if (init) tryUnlock(p);
            else create(p, duress != null ? duress.getText().toString().toCharArray() : null);
        });

        setContentView(root);
    }

    private void create(char[] pin, char[] duress) {
        if (pin.length < 4) { toast("PIN too short"); return; }
        if (duress != null && duress.length > 0 && java.util.Arrays.equals(pin, duress)) {
            toast("Duress PIN must differ"); return;
        }
        try {
            Vault.setup(this, pin, (duress != null && duress.length > 0) ? duress : null);
            tryUnlock(pin);
        } catch (Exception e) { toast("setup failed"); }
    }

    private void tryUnlock(char[] pin) {
        SecretKey[] out = new SecretKey[1];
        int r = Vault.unlock(this, pin, out);
        if (r == Vault.R_WRONG) { toast("Wrong PIN"); return; }
        Session.key = out[0]; // R_DURESS already wiped the vault silently
        startActivity(new Intent(this, MainActivity.class));
        finish();
    }

    private EditText pinField(Activity a, String hint) {
        EditText e = new EditText(a);
        e.setHint(hint); e.setTextColor(Color.WHITE); e.setHintTextColor(Color.rgb(120, 120, 125));
        e.setBackgroundColor(Color.rgb(24, 24, 28));
        e.setInputType(InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_VARIATION_PASSWORD);
        e.setPadding(dp(14), dp(14), dp(14), dp(14));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(8); e.setLayoutParams(lp);
        return e;
    }

    private void toast(String s) { Toast.makeText(this, s, Toast.LENGTH_SHORT).show(); }
    private int dp(int v) { return (int) (v * getResources().getDisplayMetrics().density); }
}
