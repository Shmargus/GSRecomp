package io.github.shmargus.gsrecomp;

import android.hardware.display.DisplayManager;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Display;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.WindowManager;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;

// Game window. Runs in its own process (see GsrActivity).
public class GameActivity extends GsrActivity {
    private static final int MAX_TRACE_BYTES = 512 * 1024;

    // ---- the second screen (a dual-screen handheld's other display) ----
    // The engine's side (companion_bridge.cpp), there from companionReady() on.
    static native byte[] nativeCompanionPoll();
    static native byte[] nativeCompanionPicture(String key);
    static native byte[] nativeCompanionText(String english);
    static native void nativeCompanionAction(String kind, int arg);
    // Tells the engine what second display there is; true while the player
    // wants the screen there (F1 > Video > Screen > Second screen).
    static native boolean nativeCompanionWanted(boolean display, boolean touch);

    // All on the main thread.
    private boolean companionLive, started;
    private CompanionPresentation companion;
    private final Handler mainThread = new Handler(Looper.getMainLooper());
    private final DisplayManager.DisplayListener displayListener = new DisplayManager.DisplayListener() {
        @Override public void onDisplayAdded(int id) { updateCompanion(); }
        @Override public void onDisplayRemoved(int id) { updateCompanion(); }
        @Override public void onDisplayChanged(int id) { updateCompanion(); }
    };
    private final CompanionView.Host companionHost = new CompanionView.Host() {
        @Override public byte[] poll() { return nativeCompanionPoll(); }
        @Override public void action(String kind, int arg) { nativeCompanionAction(kind, arg); }
        @Override public byte[] picture(String key) { return nativeCompanionPicture(key); }
        @Override public String text(String english) {
            byte[] utf8 = nativeCompanionText(english);
            return utf8 == null ? english : new String(utf8, StandardCharsets.UTF_8);
        }
    };

    // Called by the engine on its own thread: the natives are there, and the
    // player changed the setting.
    public void companionReady() {
        mainThread.post(() -> {
            companionLive = true;
            updateCompanion();
        });
    }
    public void companionChanged() { mainThread.post(this::updateCompanion); }

    // Two touch panels: the other display is one the player can tap, and not
    // a TV or monitor.
    private static boolean secondTouchScreen() {
        int count = 0;
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice device = InputDevice.getDevice(id);
            if (device != null && device.supportsSource(InputDevice.SOURCE_TOUCHSCREEN)) ++count;
        }
        return count >= 2;
    }

    // Shows the second screen while the game is on screen, another display is
    // there and the player wants it; takes it away otherwise.
    private void updateCompanion() {
        Display target = null;
        if (started) {
            int own = getWindowManager().getDefaultDisplay().getDisplayId();
            for (Display d : getSystemService(DisplayManager.class)
                    .getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION)) {
                if (target == null && d.getDisplayId() != own) target = d;
            }
        }
        if (!companionLive || !nativeCompanionWanted(target != null, secondTouchScreen())) target = null;
        if (companion != null && (target == null || !companion.isShowing()
                || companion.getDisplay().getDisplayId() != target.getDisplayId())) {
            companion.dismiss();
            companion = null;
        }
        if (target == null || companion != null || isFinishing()) return;
        CompanionPresentation shown = new CompanionPresentation(this, target, companionHost);
        // Android closed it (the display went away or changed): look again.
        shown.setOnCancelListener(dialog -> companionChanged());
        try {
            shown.show();
            companion = shown;
            Log.i("GSRCompanion", "second screen on display " + target.getDisplayId() + " (" + target.getName() + ")");
        } catch (WindowManager.InvalidDisplayException | WindowManager.BadTokenException e) {
            Log.w("GSRCompanion", "could not show the second screen", e);
        }
    }

    @Override
    protected void onStart() {
        super.onStart();
        started = true;
        getSystemService(DisplayManager.class).registerDisplayListener(displayListener, mainThread);
        updateCompanion();
    }

    @Override
    protected void onStop() {
        started = false;
        getSystemService(DisplayManager.class).unregisterDisplayListener(displayListener);
        updateCompanion();
        super.onStop();
    }

    private volatile boolean traceController;
    private final Object traceLock = new Object();
    private FileOutputStream traceStream;
    private int traceBytesWritten;

    private void traceLog(String message) {
        Log.i("GSRController", message);
        synchronized (traceLock) {
            if (traceStream == null || traceBytesWritten >= MAX_TRACE_BYTES) return;
            try {
                byte[] bytes = (message + "\n").getBytes(StandardCharsets.UTF_8);
                traceStream.write(bytes);
                traceStream.flush();
                traceBytesWritten += bytes.length;
            } catch (IOException ignored) {
                // Logging must never interrupt gameplay.
            }
        }
    }

    private void openTraceFile() {
        String[] extra = getIntent().getStringArrayExtra("args");
        if (extra == null) return;
        String outputPath = null;
        for (int i = 0; i + 1 < extra.length; ++i) {
            if ("--".equals(extra[i])) break;
            if ("--output".equals(extra[i])) {
                outputPath = extra[i + 1];
                break;
            }
        }
        if (outputPath == null || outputPath.isEmpty()) return;
        String tracePath = outputPath.endsWith(".log")
                ? outputPath.substring(0, outputPath.length() - 4) + ".controller.log"
                : outputPath + ".controller.log";
        synchronized (traceLock) {
            try {
                File file = new File(tracePath);
                File parent = file.getParentFile();
                if (parent != null) parent.mkdirs();
                traceStream = new FileOutputStream(file, true);
                traceBytesWritten = 0;
            } catch (IOException ignored) {
                traceStream = null;
            }
        }
    }

    private void logInputDevices() {
        int[] keys = new int[] {
            KeyEvent.KEYCODE_BUTTON_A,
            KeyEvent.KEYCODE_BUTTON_B,
            KeyEvent.KEYCODE_BUTTON_X,
            KeyEvent.KEYCODE_BUTTON_Y,
            KeyEvent.KEYCODE_BUTTON_SELECT,
            KeyEvent.KEYCODE_BUTTON_START,
            KeyEvent.KEYCODE_BACK,
        };
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice device = InputDevice.getDevice(id);
            if (device == null) continue;
            int sources = device.getSources();
            if ((sources & (InputDevice.SOURCE_GAMEPAD | InputDevice.SOURCE_JOYSTICK |
                    InputDevice.SOURCE_DPAD)) == 0) {
                continue;
            }
            boolean[] has = device.hasKeys(keys);
            StringBuilder bits = new StringBuilder(has.length);
            for (boolean b : has) bits.append(b ? '1' : '0');
            traceLog("android device=" + id + " name=" + device.getName() +
                    " vid=0x" + Integer.toHexString(device.getVendorId()) +
                    " pid=0x" + Integer.toHexString(device.getProductId()) +
                    " sources=0x" + Integer.toHexString(sources) +
                    " hasKeys[A,B,X,Y,Sel,Start,Back]=" + bits);
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (traceController) {
            InputDevice device = event.getDevice();
            int key = event.getKeyCode();
            if (key == KeyEvent.KEYCODE_BACK || key == KeyEvent.KEYCODE_ESCAPE ||
                    KeyEvent.isGamepadButton(key) || event.isFromSource(InputDevice.SOURCE_DPAD)) {
                traceLog("android time=" + event.getEventTime() +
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
        if (traceController) traceLog("android back navigation");
        super.onBackPressed();
    }

    @Override
    protected void onDestroy() {
        companionLive = false;
        synchronized (traceLock) {
            if (traceStream != null) {
                try {
                    traceStream.close();
                } catch (IOException ignored) {
                }
                traceStream = null;
            }
        }
        super.onDestroy();
    }

    @Override
    protected String part() { return "game"; }

    @Override
    protected String[] getArguments() {
        // SDL calls this after loading its libraries and before SDL_main.
        traceController = new File(getFilesDir(), "collection/local/controller-log.enabled").isFile();
        if (traceController) {
            nativeSetenv("GSR_CONTROLLER_LOG", "1");
            openTraceFile();
            traceLog("Android controller logging enabled");
            logInputDevices();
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
