package io.github.shmargus.gsrecomp;

import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.graphics.Rect;
import android.net.Uri;
import android.os.Bundle;
import android.view.View;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.IOException;
import java.net.URL;
import java.security.MessageDigest;

import javax.net.ssl.HttpsURLConnection;

// Collection window. Runs in its own process (see GsrActivity).
public class LauncherActivity extends CompanionActivity<View> {
    @Override
    protected String part() { return "launcher"; }

    @Override
    protected boolean canUsePane(Rect bounds, Attachment size) {
        return settingsFit(bounds.width(), bounds.height(), size.density, size.fontScale);
    }

    // Whether the collection's Settings form fits a pane this size (collection_main.cpp).
    private static native boolean settingsFit(int widthPx, int heightPx, float density, float fontScale);

    @Override
    protected View createCompanionContent(Context context, Attachment size) { return new View(context); }

    @Override
    protected boolean onUnhandledMessage(int command, Object param) {
        if (command == REQUEST_COMPANION) {
            boolean requested = (Integer)param != 0;
            requestCompanion(requested);
            if (requested && !hasCompanion()) CompanionMenu.refuse(); // The form opens on this screen now.
            return true;
        }
        return super.onUnhandledMessage(command, param);
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        File apk = UpdateApkProvider.file(this);
        try {
            if (apk.isFile() && apk.lastModified() <=
                    getPackageManager().getPackageInfo(getPackageName(), 0).lastUpdateTime)
                apk.delete();
        } catch (android.content.pm.PackageManager.NameNotFoundException ignored) {}
    }

    // Called by the native update worker. Keep large downloads off both UI threads.
    public String downloadUpdate(String address, long size, String sha256, int timeoutMs) {
        File destination = UpdateApkProvider.file(this);
        File part = null;
        HttpsURLConnection connection = null;
        try {
            part = File.createTempFile("gsr-update-", ".apk", getCacheDir());
            URL url = new URL(address);
            for (;;) {
                if (!"https".equals(url.getProtocol())) throw new IOException("The update requires HTTPS.");
                connection = (HttpsURLConnection) url.openConnection();
                connection.setInstanceFollowRedirects(false);
                connection.setConnectTimeout(timeoutMs);
                connection.setReadTimeout(timeoutMs);
                connection.setRequestProperty("User-Agent", "GoldenSunLauncher");
                int status = connection.getResponseCode();
                if (status == 200) break;
                String location = connection.getHeaderField("Location");
                connection.disconnect();
                connection = null;
                // GitHub sends from its download endpoint to the asset host.
                if (status < 300 || status >= 400 || location == null || !"github.com".equals(url.getHost()))
                    throw new IOException("GitHub did not send the update (HTTP " + status + ").");
                url = new URL(url, location);
                if (!"release-assets.githubusercontent.com".equals(url.getHost()))
                    throw new IOException("GitHub sent an unrecognized download address.");
            }
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            long total = 0;
            try (InputStream input = connection.getInputStream(); FileOutputStream output = new FileOutputStream(part)) {
                byte[] buffer = new byte[8192];
                int count;
                while ((count = input.read(buffer)) != -1) {
                    if (count > size - total) throw new IOException("The downloaded file has the wrong size.");
                    output.write(buffer, 0, count);
                    digest.update(buffer, 0, count);
                    total += count;
                }
            }
            if (total != size) throw new IOException("The downloaded file has the wrong size.");
            byte[] expected = new byte[sha256.length() / 2];
            for (int i = 0; i < expected.length; i++)
                expected[i] = (byte) Integer.parseInt(sha256.substring(2 * i, 2 * i + 2), 16);
            if (!MessageDigest.isEqual(expected, digest.digest()))
                throw new IOException("Could not verify the downloaded file.");

            PackageInfo update = getPackageManager().getPackageArchiveInfo(part.getAbsolutePath(), 0);
            PackageInfo installed = getPackageManager().getPackageInfo(getPackageName(), 0);
            if (update == null || !getPackageName().equals(update.packageName) ||
                    update.getLongVersionCode() <= installed.getLongVersionCode())
                throw new IOException("The APK is incompatible with this installation.");
            if (!part.renameTo(destination)) throw new IOException("Could not save the verified APK.");
            return "";
        } catch (Exception error) {
            return "Could not prepare the Android update. " + error.getMessage();
        } finally {
            if (connection != null) connection.disconnect();
            if (part != null) part.delete();
        }
    }

    public void installUpdate() {
        runOnUiThread(() -> {
            try {
                Uri apk = UpdateApkProvider.uri(this);
                startActivity(new Intent(Intent.ACTION_VIEW)
                    .setDataAndType(apk, "application/vnd.android.package-archive")
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
            } catch (RuntimeException failure) {
                new AlertDialog.Builder(this).setTitle("Golden Sun Recompiled update")
                    .setMessage("Could not open the Android installer. You can download the update from GitHub.")
                    .setPositiveButton("OK", null).show();
            }
        });
    }
}
