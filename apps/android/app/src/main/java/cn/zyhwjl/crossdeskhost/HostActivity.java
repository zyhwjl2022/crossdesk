package cn.zyhwjl.crossdeskhost;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.graphics.Color;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

/** Minimal host settings: identity, start/stop and capture permission. */
public final class HostActivity extends Activity {
    private final Handler main = new Handler(Looper.getMainLooper());
    private TextView status;
    private TextView identity;
    private TextView idValue;
    private TextView passwordValue;
    private Button start;
    private Button stop;
    private Switch trustSwitch;
    private HostTrust trust;

    private final Runnable refresh = new Runnable() {
        @Override public void run() {
            if (status != null) status.setText(HostService.status);
            if (identity != null) identity.setText(identityText());
            if (idValue != null) idValue.setText("ID  " + idPart());
            if (passwordValue != null) passwordValue.setText("密码  " + passwordPart());
            if (start != null) start.setEnabled(!HostService.active);
            if (stop != null) stop.setEnabled(HostService.active);
            if (trustSwitch != null && trust != null) trustSwitch.setChecked(trust.required());
            main.postDelayed(this, 1000);
        }
    };

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        trust = new HostTrust(this);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(20), dp(20), dp(20), dp(20));
        root.setBackgroundColor(Color.WHITE);

        TextView title = new TextView(this);
        title.setText("被控端");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 24);
        title.setTextColor(Color.BLACK);
        root.addView(title);

        TextView hint = new TextView(this);
        hint.setText("开启后本机作为 CrossDesk 被控端，等待控制端通过设备 ID 连接。需要 root 注入输入。");
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        hint.setTextColor(Color.DKGRAY);
        hint.setPadding(0, dp(8), 0, dp(16));
        root.addView(hint);

        status = new TextView(this);
        status.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        status.setTextColor(Color.BLACK);
        status.setPadding(0, dp(4), 0, dp(4));
        root.addView(status);

        identity = new TextView(this);
        identity.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        identity.setTextColor(Color.DKGRAY);
        identity.setPadding(0, dp(4), 0, dp(12));
        identity.setTextIsSelectable(true);
        root.addView(identity);

        LinearLayout idRow = new LinearLayout(this);
        idRow.setOrientation(LinearLayout.HORIZONTAL);
        idRow.setGravity(Gravity.CENTER_VERTICAL);
        idValue = new TextView(this);
        idValue.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        idValue.setTextColor(Color.BLACK);
        idValue.setTextIsSelectable(true);
        idRow.addView(idValue, new LinearLayout.LayoutParams(0, -2, 1));
        Button copyId = new Button(this);
        copyId.setText("复制 ID");
        copyId.setOnClickListener(v -> copy(idValue.getText().toString()));
        idRow.addView(copyId);
        root.addView(idRow);

        LinearLayout passwordRow = new LinearLayout(this);
        passwordRow.setOrientation(LinearLayout.HORIZONTAL);
        passwordRow.setGravity(Gravity.CENTER_VERTICAL);
        passwordValue = new TextView(this);
        passwordValue.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        passwordValue.setTextColor(Color.BLACK);
        passwordValue.setTextIsSelectable(true);
        passwordRow.addView(passwordValue, new LinearLayout.LayoutParams(0, -2, 1));
        Button copyPassword = new Button(this);
        copyPassword.setText("复制密码");
        copyPassword.setOnClickListener(v -> copy(passwordValue.getText().toString()));
        passwordRow.addView(copyPassword);
        root.addView(passwordRow);

        LinearLayout trustRow = new LinearLayout(this);
        trustRow.setGravity(Gravity.CENTER_VERTICAL);
        trustRow.setPadding(0, dp(12), 0, dp(4));
        TextView trustLabel = new TextView(this);
        trustLabel.setText("仅允许可信设备控制");
        trustLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        trustLabel.setTextColor(Color.BLACK);
        trustRow.addView(trustLabel, new LinearLayout.LayoutParams(0, -2, 1));
        trustSwitch = new Switch(this);
        trustSwitch.setChecked(trust.required());
        trustSwitch.setOnCheckedChangeListener((button, checked) -> {
            if (checked && trust.list().isEmpty()) {
                button.setChecked(false);
                new android.app.AlertDialog.Builder(this)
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
        root.addView(trustRow);

        Button manageTrust = new Button(this);
        manageTrust.setText("管理可信设备");
        manageTrust.setOnClickListener(v ->
                startActivity(new Intent(this, TrustedDevicesActivity.class)));
        root.addView(manageTrust);

        start = new Button(this);
        start.setText("开启被控");
        start.setOnClickListener(v -> HostService.start(this));
        root.addView(start);

        stop = new Button(this);
        stop.setText("停止被控");
        stop.setOnClickListener(v -> HostService.stop(this));
        root.addView(stop);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(root, new ScrollView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        setContentView(scroll);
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

    private String identityText() {
        String value = HostService.identity;
        if (value.isEmpty()) return "尚未登录";
        return "ID " + idPart() + "　密码 " + passwordPart();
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
