package io.github.shmargus.gsrecomp;

import android.Manifest;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Process;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.text.InputFilter;
import android.text.InputType;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLControllerManager;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.CompletableFuture;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

// LauncherActivity, SessionActivity and GameActivity each run in their
// own process (AndroidManifest.xml.in). All start at SDL_main in
// libmain.so. The first argument selects the role. android_host.cpp calls
// these methods from native code.
public abstract class GsrActivity extends SDLActivity {
    private static final int REQUEST_CHILD = 1;
    private static final int REQUEST_PICK = 2;
    private static final int REQUEST_FILES = 3;
    private static final int REQUEST_NOTIFY = 4;
    private static final int REQUEST_PICK_SYNC = 5;
    // If a child exits without reporting a code, use 128 + SIGKILL.
    private static final int KILLED = 137;

    static native void nativeChildExited(int code);
    static native void nativeFilePicked(String path);

    private String pickDestination;
    private String pickSyncDestination;
    private CompletableFuture<String> pendingPick;
    private CompletableFuture<byte[]> pendingText;
    private AlertDialog textDialog;
    private boolean destroying;

    protected abstract String part();

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL2", "main" };
    }

    @Override
    protected String[] getArguments() {
        if (getPackageName().endsWith(".mali")) nativeSetenv("GSR_MALI_TEST", "1");
        String[] extra = getIntent().getStringArrayExtra("args");
        if (extra == null) extra = new String[0];
        String[] args = new String[extra.length + 1];
        args[0] = part();
        System.arraycopy(extra, 0, args, 1, extra.length);
        return args;
    }

    @Override
    protected void onDestroy() {
        // SDL waits for its native thread in onDestroy. Release an editor
        // wait even if the activity closes before its dialog can be shown.
        synchronized (this) {
            destroying = true;
            if (pendingText != null) pendingText.complete(null);
            if (pendingPick != null) pendingPick.complete("");
        }
        if (textDialog != null) textDialog.dismiss();
        super.onDestroy();
        // Each part runs once per process, like a program on a PC: the next
        // start gets a fresh process (the engine is not made to restart).
        if (isFinishing()) System.exit(0);
    }

    // SDL's Android joystick handler maps both KEYCODE_BUTTON_SELECT and
    // KEYCODE_BACK on a gamepad to SDL_CONTROLLER_BUTTON_BACK. When a
    // controller advertises a dedicated Select key (e.g. AYN Thor's Odin
    // Controller), keep Select on the gamepad path and route KEYCODE_BACK
    // straight to SDL's keyboard path so it acts as Android Back.
    private static boolean isSeparateControllerBack(KeyEvent event) {
        if (event.getKeyCode() != KeyEvent.KEYCODE_BACK) return false;
        if ((event.getSource() & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE)
            return false;
        int deviceId = event.getDeviceId();
        if (!SDLControllerManager.isDeviceSDLJoystick(deviceId)) return false;
        InputDevice device = event.getDevice();
        if (device == null) device = InputDevice.getDevice(deviceId);
        if (device == null) return false;
        boolean[] hasSelect = device.hasKeys(KeyEvent.KEYCODE_BUTTON_SELECT);
        return hasSelect != null && hasSelect.length > 0 && hasSelect[0];
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (!SDLActivity.mBrokenLibraries && textDialog == null &&
                isSeparateControllerBack(event)) {
            int action = event.getAction();
            if (action == KeyEvent.ACTION_DOWN) {
                SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_BACK);
                return true;
            } else if (action == KeyEvent.ACTION_UP) {
                SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_BACK);
                return true;
            }
        }
        return super.dispatchKeyEvent(event);
    }

    // ---- called from native code (android_host.cpp) ----

    // The native caller waits on the SDL thread. The editor and keyboard
    // are owned by the UI thread and also work with hardware keyboards.
    public byte[] editText(byte[][] strings, int limit, int mode) {
        CompletableFuture<byte[]> result = new CompletableFuture<>();
        synchronized (this) {
            if (destroying || pendingText != null) return null;
            pendingText = result;
        }
        runOnUiThread(() -> {
            if (isFinishing() || isDestroyed()) {
                result.complete(null);
                return;
            }
            String[] text = new String[strings.length];
            for (int i = 0; i < text.length; ++i)
                text[i] = new String(strings[i], StandardCharsets.UTF_8);

            boolean multiline = mode == 1;
            boolean seed = mode == 2;
            EditText field = new EditText(this);
            field.setSingleLine(!multiline);
            field.setInputType(InputType.TYPE_CLASS_TEXT |
                (multiline ? InputType.TYPE_TEXT_FLAG_MULTI_LINE :
                 seed ? InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS |
                        InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS : 0));
            field.setImeOptions(EditorInfo.IME_FLAG_NO_EXTRACT_UI |
                (multiline ? EditorInfo.IME_ACTION_NONE : EditorInfo.IME_ACTION_DONE));
            field.setFilters(new InputFilter[]{new InputFilter.LengthFilter(limit)});
            field.setText(text[2]);
            field.setSelection(field.length());

            byte[][] accepted = new byte[1][];
            AlertDialog.Builder builder = new AlertDialog.Builder(this)
                .setTitle(text[0]).setView(field)
                .setPositiveButton(text[3], (dialog, which) ->
                    accepted[0] = field.getText().toString().getBytes(StandardCharsets.UTF_8))
                .setNegativeButton(text[4], null);
            if (!text[1].isEmpty()) builder.setMessage(text[1]);
            AlertDialog dialog = builder.create();
            textDialog = dialog;
            dialog.setOnDismissListener(dismissed -> {
                textDialog = null;
                result.complete(accepted[0]);
            });
            dialog.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE |
                WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
            field.requestFocus();
            if (!multiline) {
                field.setOnEditorActionListener((view, action, event) -> {
                    if (action != EditorInfo.IME_ACTION_DONE) return false;
                    dialog.getButton(AlertDialog.BUTTON_POSITIVE).performClick();
                    return true;
                });
            }
            dialog.show();
        });
        try {
            return result.join();
        } finally {
            synchronized (this) {
                pendingText = null;
            }
        }
    }

    public String nativeLibraryDir() {
        return getApplicationInfo().nativeLibraryDir;
    }

    public String appVersion() {
        try {
            PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            return info.versionName + " " + info.lastUpdateTime;
        } catch (Exception e) {
            return "unknown";
        }
    }

    public String systemName() {
        return Build.MANUFACTURER + " " + Build.MODEL + ", Android " + Build.VERSION.RELEASE;
    }

    // Unpack payload.zip into `destination`. Return an error or an empty
    // string on success.
    public String unpackPayload(String destination) {
        File root = new File(destination);
        // The check reads the names as written, not where links lead: Music
        // may be the app's link to the visible folder (android_host.cpp
        // link_shared_folders), and Music/README.txt belongs there.
        java.nio.file.Path base = root.toPath().toAbsolutePath().normalize();
        try (ZipInputStream zip = new ZipInputStream(getAssets().open("payload.zip"))) {
            byte[] buffer = new byte[1 << 16];
            ZipEntry entry;
            while ((entry = zip.getNextEntry()) != null) {
                File out = new File(root, entry.getName());
                java.nio.file.Path at = out.toPath().toAbsolutePath().normalize();
                if (!at.startsWith(base) || at.equals(base))
                    return "bad path in payload: " + entry.getName();
                if (entry.isDirectory()) {
                    out.mkdirs();
                    continue;
                }
                out.getParentFile().mkdirs();
                try (OutputStream o = new FileOutputStream(out)) {
                    int n;
                    while ((n = zip.read(buffer)) > 0) o.write(buffer, 0, n);
                }
            }
            return "";
        } catch (Exception e) {
            return e.toString();
        }
    }

    // Starts "session" or "game" in its own process; nativeChildExited
    // reports how it ended.
    public void startChild(final String kind, final String[] args) {
        runOnUiThread(new Runnable() {
            public void run() {
                Class<?> target = "game".equals(kind) ? GameActivity.class : SessionActivity.class;
                Intent intent = new Intent(GsrActivity.this, target);
                intent.putExtra("args", args);
                startActivityForResult(intent, REQUEST_CHILD);
            }
        });
    }

    // While a game build runs: keep this process and its compilers at full
    // speed in the background (BuildService). Any thread.
    public void keepAwake(final boolean on) {
        // Android 13+ shows the build's notification only with permission;
        // the system asks once (or twice if the first answer is No).
        if (on && Build.VERSION.SDK_INT >= 33
            && checkSelfPermission("android.permission.POST_NOTIFICATIONS") != PackageManager.PERMISSION_GRANTED) {
            runOnUiThread(new Runnable() {
                public void run() {
                    requestPermissions(new String[] { "android.permission.POST_NOTIFICATIONS" }, REQUEST_NOTIFY);
                }
            });
        }
        Class<?> service = this instanceof SessionActivity ? SessionBuildService.class : BuildService.class;
        Intent intent = new Intent(this, service).putExtra("on", on);
        try {
            // Stopping goes through the service too (BuildService.onStartCommand).
            if (Build.VERSION.SDK_INT >= 26) startForegroundService(intent);
            else startService(intent);
        } catch (Exception ignored) {
            // Not allowed now (Android 12+ from the background): the build
            // runs as before; nothing was started that needs stopping.
        }
    }

    // The build's step and count for its notification (BuildService). Any thread.
    public void buildProgress(String step, int done, int total) {
        BuildService.progress(this, step, done, total);
    }

    // Request a display rate that matches the frame rate on Android 11+.
    // FIXED_SOURCE + CHANGE_FRAME_RATE_ALWAYS lets non-seamless 90 Hz LCD
    // panels (such as Galaxy Tab A9+) switch cleanly to 60 Hz instead of
    // staying at 90 Hz with 45/90 judder. On resume, host_window reapplies it.
    public void setFrameRate(float hz) {
        if (Build.VERSION.SDK_INT < 30) return;
        try {
            android.view.Surface surface = getNativeSurface();
            if (surface != null && surface.isValid()) {
                if (Build.VERSION.SDK_INT >= 31) {
                    surface.setFrameRate(hz,
                        android.view.Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE,
                        android.view.Surface.CHANGE_FRAME_RATE_ALWAYS);
                } else {
                    surface.setFrameRate(hz,
                        android.view.Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
                }
            }
        } catch (Throwable ignored) {
        }
    }

    // Report the exit code before SDL_main returns and SDL closes the
    // activity. setResult can be called from any thread.
    public void setExitCode(int code) {
        Intent data = new Intent();
        data.putExtra("exit", code);
        data.putExtra("pid", Process.myPid());
        setResult(RESULT_OK, data);
    }

    // A child that reported its code has finished SDL_main, but Android
    // destroys its activity (and onDestroy ends its process) only later. A
    // child started before that, as Soft Reset and the handover to The Lost
    // Age do at once, ran in the old process: the engine crashed on the last
    // run's state or the late exit closed the new game. End the old process
    // and wait until the system has noticed.
    private void endChildProcess(int pid) {
        Process.killProcess(pid);
        ActivityManager manager = (ActivityManager) getSystemService(Context.ACTIVITY_SERVICE);
        for (;;) {
            boolean running = false;
            java.util.List<ActivityManager.RunningAppProcessInfo> all = manager.getRunningAppProcesses();
            if (all != null)
                for (ActivityManager.RunningAppProcessInfo process : all)
                    if (process.pid == pid) running = true;
            if (!running) return;
            try {
                Thread.sleep(10);
            } catch (InterruptedException e) {
                return;
            }
        }
    }

    private static Intent openDocumentIntent() {
        Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        pick.addCategory(Intent.CATEGORY_OPENABLE);
        pick.setType("*/*");
        return pick;
    }

    public boolean hasSystemFilePicker() {
        return openDocumentIntent().resolveActivity(getPackageManager()) != null;
    }

    public void pickFile(final String title, final String destination) {
        runOnUiThread(new Runnable() {
            public void run() {
                pickDestination = destination;
                // The caller labels the choice because the system picker has no title.
                try {
                    startActivityForResult(openDocumentIntent(), REQUEST_PICK);
                } catch (Exception e) {
                    new Thread(new Runnable() {
                        public void run() {
                            nativeFilePicked("");
                        }
                    }).start();
                }
            }
        });
    }

    // Synchronous file picker for native worker threads (e.g. game save import).
    // Returns the copied path, "" when cancelled, or null on error / no picker.
    public String pickFileSync(final String destination) {
        if (!hasSystemFilePicker()) return null;
        CompletableFuture<String> result = new CompletableFuture<>();
        synchronized (this) {
            if (destroying || pendingPick != null) return null;
            pendingPick = result;
            pickSyncDestination = destination;
        }
        runOnUiThread(new Runnable() {
            public void run() {
                if (isFinishing() || isDestroyed()) {
                    result.complete("");
                    return;
                }
                try {
                    startActivityForResult(openDocumentIntent(), REQUEST_PICK_SYNC);
                } catch (Exception e) {
                    result.complete(null);
                }
            }
        });
        try {
            return result.join();
        } finally {
            synchronized (this) {
                pendingPick = null;
                pickSyncDestination = null;
            }
        }
    }

    // ---- the visible app folder (ROMs, Saves, Music) ----

    public String sharedFolder() {
        String label = getApplicationInfo().loadLabel(getPackageManager()).toString();
        return new File(Environment.getExternalStorageDirectory(), label).getPath();
    }

    public boolean hasFileAccess() {
        if (Build.VERSION.SDK_INT >= 30) return Environment.isExternalStorageManager();
        return checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE)
            == PackageManager.PERMISSION_GRANTED;
    }

    public boolean canAskFileAccess() {
        if (Build.VERSION.SDK_INT < 30) return true;
        PackageManager pm = getPackageManager();
        Intent appIntent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                      Uri.parse("package:" + getPackageName()));
        if (appIntent.resolveActivity(pm) != null) return true;
        Intent allIntent = new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION);
        return allIntent.resolveActivity(pm) != null;
    }

    // Android 11+: the system's All files access page for this app; the
    // launcher checks again when it comes back to the front.
    public void askFileAccess() {
        runOnUiThread(new Runnable() {
            public void run() {
                if (Build.VERSION.SDK_INT >= 30) {
                    try {
                        startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                                 Uri.parse("package:" + getPackageName())));
                    } catch (Exception e) {
                        try {
                            startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                        } catch (Exception ignored) {
                        }
                    }
                } else {
                    requestPermissions(new String[] { Manifest.permission.READ_EXTERNAL_STORAGE,
                                                      Manifest.permission.WRITE_EXTERNAL_STORAGE },
                                       REQUEST_FILES);
                }
            }
        });
    }

    // Opens the folder in the phone's own Files app (the system document
    // browser), falling back to any app that opens folders.
    public void openSharedFolder() {
        runOnUiThread(new Runnable() {
            public void run() {
                Uri folder = DocumentsContract.buildDocumentUri(
                    "com.android.externalstorage.documents", "primary:" + new File(sharedFolder()).getName());
                Intent view = new Intent(Intent.ACTION_VIEW);
                view.setDataAndType(folder, DocumentsContract.Document.MIME_TYPE_DIR);
                view.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                try {
                    startActivity(view);
                } catch (Exception e) {
                    try {
                        view.setDataAndType(folder, "resource/folder");
                        startActivity(view);
                    } catch (Exception ignored) {
                    }
                }
            }
        });
    }

    public void openUrl(final String url) {
        runOnUiThread(new Runnable() {
            public void run() {
                try {
                    startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
                } catch (Exception ignored) {
                }
            }
        });
    }

    // One HTTPS request on the caller's (native) thread. Returns
    // {status, reply}; status "0" when there was no connection.
    public String[] httpRequest(String url, String[] headers, String bodyFile) {
        HttpURLConnection connection = null;
        try {
            connection = (HttpURLConnection) new URL(url).openConnection();
            connection.setConnectTimeout(15000);
            connection.setReadTimeout(300000);
            for (String header : headers) {
                int colon = header.indexOf(':');
                if (colon > 0)
                    connection.setRequestProperty(header.substring(0, colon).trim(),
                                                  header.substring(colon + 1).trim());
            }
            if (bodyFile != null && !bodyFile.isEmpty()) {
                File body = new File(bodyFile);
                connection.setRequestMethod("POST");
                connection.setDoOutput(true);
                connection.setFixedLengthStreamingMode(body.length());
                try (InputStream in = new FileInputStream(body);
                     OutputStream out = connection.getOutputStream()) {
                    copy(in, out);
                }
            }
            int status = connection.getResponseCode();
            InputStream in = status >= 400 ? connection.getErrorStream() : connection.getInputStream();
            ByteArrayOutputStream reply = new ByteArrayOutputStream();
            if (in != null) {
                try (InputStream stream = in) {
                    copy(stream, reply);
                }
            }
            return new String[] { Integer.toString(status), reply.toString("UTF-8") };
        } catch (Exception e) {
            return new String[] { "0", e.toString() };
        } finally {
            if (connection != null) connection.disconnect();
        }
    }

    // ---- results ----

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == REQUEST_CHILD) {
            final int code = data != null ? data.getIntExtra("exit", KILLED) : KILLED;
            final int pid = data != null ? data.getIntExtra("pid", 0) : 0;
            new Thread(new Runnable() {
                public void run() {
                    if (pid != 0) endChildProcess(pid);
                    nativeChildExited(code);
                }
            }).start();
        } else if (request == REQUEST_PICK) {
            final Uri uri = (result == RESULT_OK && data != null) ? data.getData() : null;
            final String destination = pickDestination;
            new Thread(new Runnable() {
                public void run() {
                    nativeFilePicked(uri != null && copy(uri, destination) ? destination : "");
                }
            }).start();
        } else if (request == REQUEST_PICK_SYNC) {
            final Uri uri = (result == RESULT_OK && data != null) ? data.getData() : null;
            final String destination = pickSyncDestination;
            final CompletableFuture<String> pending;
            synchronized (this) {
                pending = pendingPick;
            }
            new Thread(new Runnable() {
                public void run() {
                    String picked = (uri != null && destination != null && copy(uri, destination))
                        ? destination : "";
                    if (pending != null) pending.complete(picked);
                }
            }).start();
        }
    }

    private boolean copy(Uri from, String to) {
        File target = new File(to);
        target.getParentFile().mkdirs();
        try (InputStream in = getContentResolver().openInputStream(from);
             OutputStream out = new FileOutputStream(target)) {
            if (in == null) return false;
            copy(in, out);
            return true;
        } catch (Exception e) {
            target.delete();
            return false;
        }
    }

    private static void copy(InputStream in, OutputStream out) throws java.io.IOException {
        byte[] buffer = new byte[1 << 16];
        int n;
        while ((n = in.read(buffer)) > 0) out.write(buffer, 0, n);
    }
}
