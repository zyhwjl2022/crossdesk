package cn.zyhwjl.crossdeskhost;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Bundle;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.List;

/** Trusted controllers allowed to operate this phone when the restriction is on. */
public final class TrustedDevicesActivity extends Activity {
    private MobileUi ui;
    private LinearLayout list;
    private HostTrust trust;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        ui = new MobileUi(this);
        trust = new HostTrust(this);
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(MobileUi.BACKGROUND);
        LinearLayout page = ui.pageColumn(720);
        page.setPadding(dp(20), dp(8), dp(20), dp(36));

        LinearLayout toolbar = ui.row();
        toolbar.setLayoutParams(new LinearLayout.LayoutParams(-1, dp(48)));
        toolbar.addView(ui.iconButton("back", "返回", this::finish), ui.size(40, 40));
        TextView title = ui.text("可信设备", 20, true);
        title.setGravity(Gravity.CENTER);
        toolbar.addView(title, new LinearLayout.LayoutParams(0, -1, 1));
        TextView add = ui.text("添加", 16, true);
        add.setTextColor(MobileUi.BLUE);
        add.setGravity(Gravity.CENTER);
        add.setPadding(dp(12), 0, dp(8), 0);
        add.setOnClickListener(v -> showAddDialog());
        toolbar.addView(add, ui.size(-2, 40));
        page.addView(toolbar);

        TextView hint = ui.text(
                "把控制端“本机配对信息”中的内容粘贴到这里。开启“仅允许可信设备控制”后，只有列表中的设备能连接本机。",
                13, false);
        hint.setTextColor(MobileUi.SECONDARY);
        hint.setLineSpacing(dp(3), 1f);
        hint.setPadding(dp(4), dp(6), dp(4), dp(16));
        page.addView(hint);

        list = ui.column();
        page.addView(list, new LinearLayout.LayoutParams(-1, -2));

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setClipToPadding(false);
        scroll.addView(page, new ScrollView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        root.addView(scroll, new FrameLayout.LayoutParams(-1, -1));
        setContentView(root);
        refresh();
    }

    private void refresh() {
        list.removeAllViews();
        List<HostTrust.Device> devices = trust.list();
        if (devices.isEmpty()) {
            LinearLayout empty = ui.column();
            empty.setGravity(Gravity.CENTER);
            empty.setPadding(dp(20), dp(40), dp(20), dp(40));
            ui.card(empty, 22);
            FrameLayout badge = new FrameLayout(this);
            badge.setBackground(ui.background(0xFFEAF1FB, 26));
            MobileUi.Icon icon = ui.icon("key", MobileUi.BLUE);
            badge.addView(icon, new FrameLayout.LayoutParams(dp(24), dp(24), Gravity.CENTER));
            LinearLayout.LayoutParams badgeParams = ui.size(52, 52);
            badgeParams.gravity = Gravity.CENTER;
            empty.addView(badge, badgeParams);
            TextView emptyTitle = ui.text("还没有可信设备", 17, true);
            emptyTitle.setGravity(Gravity.CENTER);
            emptyTitle.setPadding(0, dp(14), 0, 0);
            empty.addView(emptyTitle);
            TextView emptyHint = ui.text("点右上角“添加”，粘贴控制端的配对信息", 13, false);
            emptyHint.setTextColor(MobileUi.SECONDARY);
            emptyHint.setGravity(Gravity.CENTER);
            emptyHint.setPadding(0, dp(6), 0, 0);
            empty.addView(emptyHint);
            list.addView(empty);
            return;
        }

        LinearLayout card = ui.column();
        ui.card(card, 22);
        for (int i = 0; i < devices.size(); i++) {
            HostTrust.Device device = devices.get(i);
            card.addView(deviceRow(device));
            if (i + 1 < devices.size()) ui.divider(card);
        }
        list.addView(card);
        ui.gap(list, 18);
        TextView footer = ui.text("移除后，该设备再次连接需要重新配对。", 12, false);
        footer.setTextColor(MobileUi.SECONDARY);
        footer.setGravity(Gravity.CENTER);
        footer.setPadding(0, 0, 0, dp(8));
        list.addView(footer);
    }

    private LinearLayout deviceRow(HostTrust.Device device) {
        LinearLayout row = ui.row();
        row.setPadding(dp(16), dp(14), dp(10), dp(14));
        FrameLayout badge = new FrameLayout(this);
        badge.setBackground(ui.background(0xFFEAF1FB, 22));
        badge.addView(ui.icon("key", MobileUi.BLUE),
                new FrameLayout.LayoutParams(dp(20), dp(20), Gravity.CENTER));
        row.addView(badge, ui.size(40, 40));
        LinearLayout text = ui.column();
        LinearLayout.LayoutParams textParams = new LinearLayout.LayoutParams(0, -2, 1);
        textParams.leftMargin = dp(12);
        String name = device.name.isEmpty() ? device.deviceId : device.name;
        text.addView(ui.text(name, 16, true));
        String fingerprint = HostTrust.fingerprint(device.publicKey);
        TextView detail = ui.text("ID " + device.deviceId + " · " + fingerprint.substring(
                0, Math.min(12, fingerprint.length())), 12, false);
        detail.setTextColor(MobileUi.SECONDARY);
        detail.setPadding(0, dp(3), 0, 0);
        text.addView(detail);
        row.addView(text, textParams);
        TextView remove = ui.text("移除", 14, true);
        remove.setTextColor(MobileUi.RED);
        remove.setGravity(Gravity.CENTER);
        remove.setPadding(dp(12), 0, dp(6), 0);
        remove.setOnClickListener(v -> {
            trust.remove(device.publicKey);
            HostService.refreshTrustPolicy();
            refresh();
        });
        row.addView(remove, ui.size(-2, 40));
        return row;
    }

    private void showAddDialog() {
        LinearLayout content = ui.column();
        content.setPadding(dp(20), dp(4), dp(20), 0);
        TextView label = ui.text("配对信息", 13, true);
        label.setTextColor(MobileUi.SECONDARY);
        content.addView(label);
        EditText input = new EditText(this);
        input.setHint("{\"type\":\"crossdesk-pairing\", ...}");
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        input.setTextSize(13);
        input.setTypeface(Typeface.MONOSPACE);
        input.setMinLines(5);
        input.setGravity(Gravity.TOP | Gravity.START);
        input.setPadding(dp(12), dp(10), dp(12), dp(10));
        input.setBackground(ui.background(0xFFF7F7FA, 12));
        LinearLayout.LayoutParams inputParams = ui.size(-1, -2);
        inputParams.topMargin = dp(8);
        content.addView(input, inputParams);
        AlertDialog dialog = new AlertDialog.Builder(this)
                .setTitle("添加可信设备")
                .setView(content)
                .setNegativeButton("取消", null)
                .setPositiveButton("添加", null)
                .create();
        dialog.setOnShowListener(ignored -> dialog.getButton(AlertDialog.BUTTON_POSITIVE)
                .setOnClickListener(v -> {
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
                    dialog.dismiss();
                    refresh();
                }));
        dialog.show();
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }
}
