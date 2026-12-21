package com.amine.os;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Bundle;
import android.view.Gravity;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.List;
import javax.crypto.SecretKey;

/** AMINE OS vault UI: add + view AES-256-GCM encrypted notes. Needs Session.key. */
public class VaultActivity extends Activity {
    private TextView list;
    private ScrollView scroll;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        if (Session.key == null) { finish(); return; } // must come through the lock

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.rgb(10, 10, 12));
        int pad = dp(16); root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("Vault \u2014 encrypted notes");
        title.setTextColor(Color.rgb(212, 175, 55)); title.setTextSize(20);
        root.addView(title);

        scroll = new ScrollView(this);
        list = new TextView(this);
        list.setTextColor(Color.rgb(210, 210, 215)); list.setTypeface(Typeface.MONOSPACE);
        list.setTextSize(13); list.setPadding(0, dp(12), 0, dp(12));
        scroll.addView(list);
        root.addView(scroll, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        EditText in = new EditText(this);
        in.setHint("new note"); in.setTextColor(Color.WHITE);
        in.setHintTextColor(Color.rgb(120, 120, 125)); in.setBackgroundColor(Color.rgb(24, 24, 28));
        in.setPadding(dp(12), dp(12), dp(12), dp(12));
        root.addView(in, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        Button add = new Button(this);
        add.setText("Add (encrypt)"); add.setAllCaps(false);
        add.setTextColor(Color.BLACK); add.setBackgroundColor(Color.rgb(212, 175, 55));
        root.addView(add, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        add.setOnClickListener(v -> {
            String t = in.getText().toString().trim();
            if (t.isEmpty()) return;
            try { Vault.addNote(this, Session.key, t); in.setText(""); refresh(); }
            catch (Exception e) { list.append("\n[encrypt failed]"); }
        });

        setContentView(root);
        refresh();
    }

    private void refresh() {
        List<String> notes = Vault.listNotes(this, Session.key);
        StringBuilder sb = new StringBuilder();
        if (notes.isEmpty()) sb.append("(empty)");
        for (int i = 0; i < notes.size(); i++) sb.append(i + 1).append(". ").append(notes.get(i)).append("\n");
        list.setText(sb.toString());
    }

    @Override protected void onDestroy() { super.onDestroy(); }
    private int dp(int v) { return (int) (v * getResources().getDisplayMetrics().density); }
}
