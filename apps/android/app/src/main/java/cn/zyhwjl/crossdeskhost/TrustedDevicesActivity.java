package cn.zyhwjl.crossdeskhost;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.graphics.Color;
import android.os.Bundle;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.List;

/** Trusted controllers that may take over this phone when the restriction is on. */
public final class TrustedDevicesActivity extends Activity {
    private LinearLayout list;
    private HostTrust trust;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        trust = new HostTrust(this);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(20), dp(16), dp(20), dp(16));
        root.setBackgroundColor(Color.WHITE);

        LinearLayout header = new LinearLayout(this);
        header.setGravity(Gravity.CENTER_VERTICAL);
        TextView title = new TextView(this);
        title.setText("管理可信设备");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22);
        title.setTextColor(Color.BLACK);
        header.addView(title, new LinearLayout.LayoutParams(0, -2, 1));
        Button add = new Button(this);
        add.setText("添加");
        add.setOnClickListener(v -> showAddDialog());
        header.addView(add);
        root.addView(header);

        TextView hint = new TextView(this);
        hint.setText("把控制端“本机配对信息”里的内容粘贴到这里。只有列表中的设备在开启“仅允许可信设备控制”后才能操作本机。");
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        hint.setTextColor(Color.DKGRAY);
        hint.setPadding(0, dp(8), 0, dp(12));
        root.addView(hint);

        list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(list, new ScrollView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        root.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        setContentView(root);
        refresh();
    }

    private void refresh() {
        list.removeAllViews();
        List<HostTrust.Device> devices = trust.list();
        if (devices.isEmpty()) {
            TextView empty = new TextView(this);
            empty.setText("还没有可信设备");
            empty.setTextColor(Color.GRAY);
            empty.setPadding(0, dp(16), 0, 0);
            list.addView(empty);
            return;
        }
        for (HostTrust.Device device : devices) {
            LinearLayout row = new LinearLayout(this);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(0, dp(10), 0, dp(10));
            LinearLayout text = new LinearLayout(this);
            text.setOrientation(LinearLayout.VERTICAL);
            TextView name = new TextView(this);
            name.setText(device.name.isEmpty() ? device.deviceId : device.name);
            name.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
            name.setTextColor(Color.BLACK);
            text.addView(name);
            TextView detail = new TextView(this);
            String fingerprint = HostTrust.fingerprint(device.publicKey);
            detail.setText("ID " + device.deviceId + " · " + fingerprint.substring(0, Math.min(16, fingerprint.length())));
            detail.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            detail.setTextColor(Color.GRAY);
            text.addView(detail);
            row.addView(text, new LinearLayout.LayoutParams(0, -2, 1));
            Button remove = new Button(this);
            remove.setText("移除");
            remove.setOnClickListener(v -> {
                trust.remove(device.publicKey);
                HostService.refreshTrustPolicy();
                refresh();
            });
            row.addView(remove);
            list.addView(row);
            android.view.View divider = new android.view.View(this);
            divider.setBackgroundColor(0xFFE6E6E6);
            list.addView(divider, new LinearLayout.LayoutParams(-1, dp(1)));
        }
    }

    private void showAddDialog() {
        EditText input = new EditText(this);
        input.setHint("粘贴 crossdesk-pairing 配对信息");
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        input.setMinLines(4);
        new AlertDialog.Builder(this)
                .setTitle("添加可信设备")
                .setView(input)
                .setNegativeButton("取消", null)
                .setPositiveButton("添加", (dialog, which) -> {
                    HostTrust.Device device = HostTrust.parsePairing(input.getText().toString());
                    if (device == null) {
                        Toast.makeText(this, "配对信息无效", Toast.LENGTH_SHORT).show();
                        return;
                    }
                    if (!trust.add(device)) {
                        Toast.makeText(this, "无法保存可信设备", Toast.LENGTH_SHORT).show();
                        return;
                    }
                    HostService.refreshTrustPolicy();
                    refresh();
                })
                .show();
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }
}