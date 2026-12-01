package io.github.shmargus.gsrecomp;

import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import java.io.File;

// Game window. Runs in its own process (see GsrActivity).
public class GameActivity extends GsrActivity {
    private volatile boolean traceController;

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (traceController) {
            InputDevice device = event.getDevice();
            int key = event.getKeyCode();
            if (key == KeyEvent.KEYCODE_BACK || key == KeyEvent.KEYCODE_ESCAPE ||
                    KeyEvent.isGamepadButton(key) || event.isFromSource(InputDevice.SOURCE_DPAD)) {
                Log.i("GSRController", "android time=" + event.getEventTime() +
                        " device=" + event.getDeviceId() + " name=" +
                        (device == null ? "unknown" : device.getName()) +
                        " source=0x" + Integer.toHexString(event.getSource()) +
                        " scan=" + event.getScanCode() + " key=" + KeyEvent.keyCodeToString(key) +
                        " action=" + event.getAction() + " repeat=" + event.getRepeatCount());
            }
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public void onBackPressed() {
        if (traceController) Log.i("GSRController", "android back navigation");
        super.onBackPressed();
    }

    @Override
    protected String part() { return "game"; }

    @Override
    protected String[] getArguments() {
        // SDL calls this after loading its libraries and before SDL_main.
        traceController = new File(getFilesDir(), "collection/local/controller-log.enabled").isFile();
        if (traceController) {
            nativeSetenv("GSR_CONTROLLER_LOG", "1");
            Log.i("GSRController", "Android controller logging enabled");
        }
        if (getPackageName().endsWith(".mali")) {
            if (new File(getFilesDir(), "collection/local/mali-safe-gl.enabled").isFile()) {
                nativeSetenv("GSR_MALI_SAFE_GL", "1");
                Log.i("GSRMali", "Mali test: 0.9.1 graphics calls enabled");
            }
            if (new File(getFilesDir(), "collection/local/mali-direct-window.enabled").isFile()) {
                nativeSetenv("GSR_MALI_DIRECT_WINDOW", "1");
                Log.i("GSRMali", "Mali test: direct-to-window present enabled");
            }
            if (new File(getFilesDir(), "collection/local/mali-direct-blend.enabled").isFile()) {
                nativeSetenv("GSR_MALI_DIRECT_BLEND", "1");
                Log.i("GSRMali", "Mali test: direct blend settings enabled");
            }
            if (new File(getFilesDir(), "collection/local/mali-simple-shaders.enabled").isFile()) {
                nativeSetenv("GSR_MALI_SIMPLE_SHADERS", "1");
                Log.i("GSRMali", "Mali test: unbatched sprites & single BG shader enabled");
            }
        }
        return super.getArguments();
    }
}
