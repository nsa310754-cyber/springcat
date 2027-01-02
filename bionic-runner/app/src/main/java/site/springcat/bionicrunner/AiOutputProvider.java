package site.springcat.bionicrunner;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;

/**
 * 「AI に作らせる」で作ったもの (作業領域の ai/ の中) を、インストーラーなどに読ませるための入り口。
 * 外には公開せず (exported=false)、このアプリが URI の権限を渡した相手だけが読める。読み取りだけ。
 *
 *   content://site.springcat.bionicrunner.aiout/名前/名前.apk
 */
public class AiOutputProvider extends ContentProvider {

    static final String AUTHORITY = "site.springcat.bionicrunner.aiout";

    static Uri uri(Context c, File f) {
        String base = AiMake.dir(c).getAbsolutePath() + "/";
        String p = f.getAbsolutePath();
        if (!p.startsWith(base)) throw new IllegalArgumentException(p);
        return new Uri.Builder().scheme("content").authority(AUTHORITY).encodedPath("/" + Uri.encode(p.substring(base.length()), "/")).build();
    }

    private File file(Uri uri) throws FileNotFoundException {
        String rel = uri.getPath();
        if (rel == null || rel.contains("..")) throw new FileNotFoundException();
        File base = AiMake.dir(getContext());
        File f = new File(base, rel);
        try {
            if (!f.getCanonicalPath().startsWith(base.getCanonicalPath() + "/")) throw new FileNotFoundException();
        } catch (IOException e) {
            throw new FileNotFoundException();
        }
        if (!f.isFile()) throw new FileNotFoundException(rel);
        return f;
    }

    @Override
    public boolean onCreate() {
        return true;
    }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        if (mode != null && !mode.equals("r")) throw new SecurityException("読み取りだけです");
        return ParcelFileDescriptor.open(file(uri), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override
    public Cursor query(Uri uri, String[] projection, String selection, String[] selectionArgs, String sortOrder) {
        try {
            File f = file(uri);
            String[] cols = projection != null ? projection : new String[]{OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
            MatrixCursor c = new MatrixCursor(cols);
            Object[] row = new Object[cols.length];
            for (int i = 0; i < cols.length; i++) {
                if (OpenableColumns.DISPLAY_NAME.equals(cols[i])) row[i] = f.getName();
                else if (OpenableColumns.SIZE.equals(cols[i])) row[i] = f.length();
            }
            c.addRow(row);
            return c;
        } catch (FileNotFoundException e) {
            return null;
        }
    }

    @Override
    public String getType(Uri uri) {
        String p = uri.getPath() == null ? "" : uri.getPath();
        if (p.endsWith(".apk")) return "application/vnd.android.package-archive";
        return "application/octet-stream";
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        return null;
    }

    @Override
    public int delete(Uri uri, String selection, String[] selectionArgs) {
        return 0;
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) {
        return 0;
    }
}
