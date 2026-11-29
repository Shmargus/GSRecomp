package io.github.shmargus.gsrecomp;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;

// Only the verified, app-private update APK is available, and only by URI grant.
public final class UpdateApkProvider extends ContentProvider {
    private static final String APK = "gsr-update.apk";

    static File file(android.content.Context context) {
        return new File(context.getCacheDir(), APK);
    }

    static Uri uri(android.content.Context context) {
        return Uri.parse("content://" + context.getPackageName() + ".update/" + APK);
    }

    @Override public boolean onCreate() { return true; }

    @Override public String getType(Uri uri) {
        return uri.equals(uri(getContext())) ? "application/vnd.android.package-archive" : null;
    }

    @Override public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        if (!uri.equals(uri(getContext())) || !"r".equals(mode)) throw new FileNotFoundException();
        return ParcelFileDescriptor.open(file(getContext()), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override public Cursor query(Uri uri, String[] projection, String selection,
                                  String[] selectionArgs, String sortOrder) {
        if (!uri.equals(uri(getContext()))) return null;
        if (projection == null)
            projection = new String[] { OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE };
        MatrixCursor cursor = new MatrixCursor(projection, 1);
        Object[] row = new Object[projection.length];
        for (int i = 0; i < row.length; i++) {
            if (OpenableColumns.DISPLAY_NAME.equals(projection[i])) row[i] = APK;
            if (OpenableColumns.SIZE.equals(projection[i])) row[i] = file(getContext()).length();
        }
        cursor.addRow(row);
        return cursor;
    }

    @Override public Uri insert(Uri uri, ContentValues values) { throw new UnsupportedOperationException(); }
    @Override public int delete(Uri uri, String selection, String[] args) { throw new UnsupportedOperationException(); }
    @Override public int update(Uri uri, ContentValues values, String selection, String[] args) {
        throw new UnsupportedOperationException();
    }
}
