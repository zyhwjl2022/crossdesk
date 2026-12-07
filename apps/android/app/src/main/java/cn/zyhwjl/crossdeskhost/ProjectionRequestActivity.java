package cn.zyhwjl.crossdeskhost;

import android.app.Activity;
import android.content.Intent;
import android.media.projection.MediaProjectionManager;
import android.os.Build;
import android.os.Bundle;

/** Transparent consent trampoline required before an app may capture the screen. */
public final class ProjectionRequestActivity extends Activity {
    private static final int REQUEST = 0x4A11;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        MediaProjectionManager manager =
                (MediaProjectionManager) getSystemService(MEDIA_PROJECTION_SERVICE);
        startActivityForResult(manager.createScreenCaptureIntent(), REQUEST);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQUEST) { finish(); return; }
        if (resultCode == RESULT_OK && data != null) {
            Intent service = new Intent(this, HostService.class)
                    .setAction(HostService.ACTION_PROJECTION)
                    .putExtra(HostService.EXTRA_RESULT_CODE, resultCode)
                    .putExtra(HostService.EXTRA_RESULT_DATA, data);
            if (Build.VERSION.SDK_INT >= 26) startForegroundService(service);
            else startService(service);
        }
        finish();
    }
}
