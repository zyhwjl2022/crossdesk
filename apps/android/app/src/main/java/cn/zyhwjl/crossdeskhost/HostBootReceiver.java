package cn.zyhwjl.crossdeskhost;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/** Logs the host peer in after boot; capture authorization is handled by the root script. */
public final class HostBootReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        if (intent != null && Intent.ACTION_BOOT_COMPLETED.equals(intent.getAction())) {
            HostService.start(context);
        }
    }
}
