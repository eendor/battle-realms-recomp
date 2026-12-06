package org.battlerealms.recomp;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import java.io.File;
import java.io.FileNotFoundException;

/**
 * Serves only the downloaded in-app update APK ({@code cacheDir/update.apk})
 * to Android's package installer without requiring AndroidX FileProvider.
 */
public final class UpdateApkProvider extends ContentProvider {
    static final String AUTHORITY = "org.battlerealms.recomp.updateprovider";
    static final String APK_NAME = "update.apk";
    static final Uri CONTENT_URI = Uri.parse("content://" + AUTHORITY + "/" + APK_NAME);
    private static final String MIME_APK = "application/vnd.android.package-archive";

    private File updateFile() {
        return new File(getContext().getCacheDir(), APK_NAME);
    }

    @Override
    public boolean onCreate() {
        return true;
    }

    @Override
    public String getType(Uri uri) {
        return MIME_APK;
    }

    @Override
    public Cursor query(Uri uri, String[] projection, String selection,
                        String[] selectionArgs, String sortOrder) {
        File file = updateFile();
        String[] cols = projection != null ? projection
            : new String[]{OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
        MatrixCursor cursor = new MatrixCursor(cols, 1);
        Object[] row = new Object[cols.length];
        for (int i = 0; i < cols.length; ++i) {
            if (OpenableColumns.DISPLAY_NAME.equals(cols[i])) {
                row[i] = "BattleRealmsRecomp-update.apk";
            } else if (OpenableColumns.SIZE.equals(cols[i])) {
                row[i] = file.isFile() ? file.length() : 0L;
            }
        }
        cursor.addRow(row);
        return cursor;
    }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        File file = updateFile();
        if (!file.isFile()) {
            throw new FileNotFoundException("Update APK not found");
        }
        return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        throw new UnsupportedOperationException();
    }

    @Override
    public int delete(Uri uri, String selection, String[] selectionArgs) {
        throw new UnsupportedOperationException();
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) {
        throw new UnsupportedOperationException();
    }
}
