package com.kiiwoom8.aimon;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.graphics.Bitmap;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;

/* The last snip as one read-only file, so it can be on the clipboard as an image and be shared even when `snip_save` is off:
   a clip names a content address, never a bitmap. cache/snip/last.png is overwritten by the next one; Android may clear it. */
public final class SnipProvider extends ContentProvider {
    private static final String AUTH = "com.kiiwoom8.aimon.snip";
    static final Uri URI = Uri.parse("content://" + AUTH + "/last.png");

    private static File file(Context c) {
        File dir = new File(c.getCacheDir(), "snip");
        dir.mkdirs();
        return new File(dir, "last.png");
    }

    /** writes the picture as the one file and returns its address */
    static Uri write(Context c, Bitmap bmp) throws IOException {
        File f = file(c), part = new File(f.getPath() + ".part");   // an app that is reading the last one never gets half of this one
        try (FileOutputStream o = new FileOutputStream(part)) {
            if (!bmp.compress(Bitmap.CompressFormat.PNG, 100, o)) throw new IOException("png");
        }
        if (!part.renameTo(f)) throw new IOException("png");
        return URI;
    }

    @Override public boolean onCreate() { return true; }

    @Override public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        if (getContext() == null || !"r".equals(mode)) throw new FileNotFoundException(uri.toString());
        File f = file(getContext());
        if (!f.exists()) throw new FileNotFoundException(uri.toString());
        return ParcelFileDescriptor.open(f, ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override public String getType(Uri uri) { return "image/png"; }

    @Override public Cursor query(Uri uri, String[] projection, String selection, String[] args, String order) {
        MatrixCursor c = new MatrixCursor(new String[]{OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE}, 1);
        File f = getContext() == null ? null : file(getContext());
        c.addRow(new Object[]{"Aimon.png", f == null ? 0L : f.length()});
        return c;
    }

    @Override public Uri insert(Uri uri, ContentValues values) { return null; }

    @Override public int delete(Uri uri, String selection, String[] args) { return 0; }

    @Override public int update(Uri uri, ContentValues values, String selection, String[] args) { return 0; }
}
