package cn.zyhwjl.crossdeskhost;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

/** Controlled-side settings, styled like the rest of the mobile app. */
public final class HostActivity extends Activity {
    private final Handler main = new Handler(Looper.getMainLooper());
    private MobileUi ui;
    private TextView status;
    private TextView statusDetail;
    private TextView idValue;
    private TextView passwordValue;
    private TextView start;
    private TextView stop;
    private Switch trustSwitch;
    private HostTrust trust;

    private final Runnable refresh = new Runnable() {
        @Override public void run() {
            if (status != null) {
                String text = HostService.status;
                status.setText(text);
                status.setTextColor(HostService.active
                        ? (HostService.connected ? MobileUi.GREEN : MobileUi.BLUE)
                        : MobileUi.SECONDARY);
                if (statusDetail != null) statusDetail.setText(detailText());
            }
            if (idValue != null) idValue.setText(idPart());
            if (passwordValue != null) passwordValue.setText(passwordPart());
            boolean active = HostService.active;
            if (start != null) start.setVisibility(active ? View.GONE : View.VISIBLE);
            if (stop != null) stop.setVisibility(active ? View.VISIBLE : View.GONE);
            if (trustSwitch != null && trust != null) trustSwitch.setChecked(trust.required());
            main.postDelayed(this, 1000);
        }
    };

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
        TextView title = ui.text("被控端", 20, true);
        title.setGravity(Gravity.CENTER);
        toolbar.addView(title, new LinearLayout.LayoutParams(0, -1, 1));
        toolbar.addView(new View(this), ui.size(40, 1));
        page.addView(toolbar);

        // Live state card: the first thing the user looks at.
        LinearLayout statusCard = ui.column();
        statusCard.setPadding(dp(18), dp(16), dp(18), dp(16));
        ui.card(statusCard, 22);
        LinearLayout statusRow = ui.row();
        status = ui.text(HostService.status, 19, true);
        statusRow.addView(status, new LinearLayout.LayoutParams(0, -2, 1));
        statusDetail = ui.text("", 12, false);
        statusDetail.setTextColor(MobileUi.SECONDARY);
        statusDetail.setGravity(Gravity.END);
        statusRow.addView(statusDetail);
        statusCard.addView(statusRow);
        TextView hint = ui.text(
                "开启后本机作为 CrossDesk 被控端。root 负责采集与输入，锁屏时也能保持连接。",
                13, false);
        hint.setTextColor(MobileUi.SECONDARY);
        hint.setPadding(0, dp(8), 0, 0);
        hint.setLineSpacing(dp(3), 1f);
        statusCard.addView(hint);
        page.addView(statusCard);
        ui.gap(page, 18);

        // Connection credentials.
        page.addView(sectionLabel("连接信息"));
        LinearLayout identityCard = ui.column();
        ui.card(identityCard, 22);
        idValue = credentialRow(identityCard, "ID", true);
        ui.divider(identityCard);
        passwordValue = credentialRow(identityCard, "密码", false);
        page.addView(identityCard);
        ui.gap(page, 18);

        // Trust policy.
        page.addView(sectionLabel("安全"));
        LinearLayout trustCard = ui.column();
        ui.card(trustCard, 22);
        LinearLayout trustRow = ui.row();
        trustRow.setPadding(dp(16), dp(14), dp(16), dp(14));
        LinearLayout trustText = ui.column();
        trustText.addView(ui.text("仅允许可信设备控制", 16, false));
        TextView trustHint = ui.text("未通过配对验证的控制端无法连接", 12, false);
        trustHint.setTextColor(MobileUi.SECONDARY);
        trustHint.setPadding(0, dp(3), 0, 0);
        trustText.addView(trustHint);
        trustRow.addView(trustText, new LinearLayout.LayoutParams(0, -2, 1));
        trustSwitch = new Switch(this);
        trustSwitch.setContentDescription("仅允许可信设备控制");
        trustSwitch.setChecked(trust.required());
        trustSwitch.setOnCheckedChangeListener((button, checked) -> {
            if (checked && trust.list().isEmpty()) {
                button.setChecked(false);
                new AlertDialog.Builder(this)
                        .setTitle("还没有可信设备")
                        .setMessage("打开后，列表为空会拒绝所有控制端。请先在“管理可信设备”导入控制端配对信息。")
                        .setNegativeButton("取消", null)
                        .setPositiveButton("仍然开启", (dialog, which) -> applyTrust(true))
                        .show();
                return;
            }
            applyTrust(checked);
        });
        trustRow.addView(trustSwitch);
        trustCard.addView(trustRow);
        ui.divider(trustCard);
        TextView manage = ui.action("管理可信设备", MobileUi.BLUE, () ->
                startActivity(new Intent(this, TrustedDevicesActivity.class)));
        manage.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
        manage.setTypeface(Typeface.DEFAULT);
        manage.setPadding(dp(16), 0, dp(16), 0);
        trustCard.addView(manage, ui.size(-1, 50));
        page.addView(trustCard);
        ui.gap(page, 26);

        start = ui.primary("开启被控", () -> HostService.start(this));
        page.addView(start, ui.size(-1, 50));

        stop = ui.action("停止被控", MobileUi.RED, () -> HostService.stop(this));
        stop.setBackground(ui.background(Color.WHITE, 12));
        stop.setVisibility(View.GONE);
        LinearLayout.LayoutParams stopParams = ui.size(-1, 50);
        stopParams.topMargin = dp(12);
        page.addView(stop, stopParams);

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setClipToPadding(false);
        scroll.addView(page, new ScrollView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        root.addView(scroll, new FrameLayout.LayoutParams(-1, -1));
        setContentView(root);
        main.post(refresh);
    }

    private LinearLayout sectionLabel(String text) {
        LinearLayout holder = ui.column();
        TextView label = ui.text(text, 13, true);
        label.setTextColor(MobileUi.SECONDARY);
        label.setPadding(dp(4), 0, 0, dp(8));
        holder.addView(label);
        return holder;
    }

    private TextView credentialRow(LinearLayout card, String label, boolean id) {
        LinearLayout row = ui.row();
        row.setPadding(dp(16), dp(12), dp(10), dp(12));
        TextView caption = ui.text(label, 13, false);
        caption.setTextColor(MobileUi.SECONDARY);
        caption.setMinWidth(dp(52));
        row.addView(caption);
        TextView value = ui.text("", 17, true);
        value.setTypeface(Typeface.MONOSPACE);
        value.setTextIsSelectable(true);
        value.setSingleLine(true);
        value.setEllipsize(android.text.TextUtils.TruncateAt.END);
        row.addView(value, new LinearLayout.LayoutParams(0, -2, 1));
        TextView copy = ui.text("复制", 14, true);
        copy.setTextColor(MobileUi.BLUE);
        copy.setGravity(Gravity.CENTER);
        copy.setPadding(dp(10), 0, dp(10), 0);
        copy.setOnClickListener(v -> copy(value.getText().toString()));
        row.addView(copy, ui.size(-2, 40));
        card.addView(row);
        return value;
    }

    private String detailText() {
        if (!HostService.active) return "未运行";
        if (HostService.connected) return "已连接";
        return "等待控制端";
    }

    @Override
    protected void onResume() {
        super.onResume();
        main.post(refresh);
    }

    @Override
    protected void onPause() {
        main.removeCallbacks(refresh);
        super.onPause();
    }

    private void applyTrust(boolean enabled) {
        trust.setRequired(enabled);
        if (trustSwitch != null && trustSwitch.isChecked() != enabled) trustSwitch.setChecked(enabled);
        HostService.refreshTrustPolicy();
    }

    private String idPart() {
        String value = HostService.identity;
        int at = value.indexOf('@');
        return at < 0 ? value : value.substring(0, at);
    }

    private String passwordPart() {
        String value = HostService.identity;
        int at = value.indexOf('@');
        return at < 0 || at + 1 >= value.length() ? "等待分配" : value.substring(at + 1);
    }

    private void copy(String value) {
        if (value == null || value.isEmpty() || value.equals("等待分配")) return;
        ((ClipboardManager) getSystemService(CLIPBOARD_SERVICE))
                .setPrimaryClip(ClipData.newPlainText("CrossDesk", value));
        android.widget.Toast.makeText(this, "已复制", android.widget.Toast.LENGTH_SHORT).show();
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }
}
