package app.ebac.ebachat.blood;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;

/** Lends one of the app's cached files to another app, to read only, and only the file it was given (the grant on the intent). */
public final class Files extends ContentProvider {
    static Uri uri(File f) { return new Uri.Builder().scheme("content").authority("app.ebac.ebachat.blood.files").path(f.getAbsolutePath()).build(); }
    private File file(Uri u) throws FileNotFoundException {
        try {
            File f = new File(String.valueOf(u.getPath())).getCanonicalFile();
            // The session's file lies in another folder than these.
            if (f.getPath().startsWith(getContext().getCacheDir().getCanonicalPath() + File.separator) && f.isFile()) return f;
        } catch (IOException e) { /* no such file */ }
        throw new FileNotFoundException(String.valueOf(u));
    }
    @Override public boolean onCreate() { return true; }
    @Override public String getType(Uri u) { return Host.mime(String.valueOf(u.getPath())); }
    @Override public ParcelFileDescriptor openFile(Uri u, String mode) throws FileNotFoundException {
        if (!"r".equals(mode)) throw new FileNotFoundException("to read only");
        return ParcelFileDescriptor.open(file(u), ParcelFileDescriptor.MODE_READ_ONLY);
    }
    @Override public Cursor query(Uri u, String[] want, String where, String[] args, String order) {
        File f;
        try { f = file(u); } catch (FileNotFoundException e) { return null; }
        String[] cols = want != null ? want : new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
        Object[] row = new Object[cols.length];
        for (int i = 0; i < cols.length; i++) row[i] = OpenableColumns.DISPLAY_NAME.equals(cols[i]) ? f.getName() : OpenableColumns.SIZE.equals(cols[i]) ? (Object) f.length() : null;
        MatrixCursor c = new MatrixCursor(cols, 1);
        c.addRow(row);
        return c;
    }
    @Override public Uri insert(Uri u, ContentValues v) { throw new UnsupportedOperationException(); }
    @Override public int update(Uri u, ContentValues v, String where, String[] args) { throw new UnsupportedOperationException(); }
    @Override public int delete(Uri u, String where, String[] args) { throw new UnsupportedOperationException(); }
}
