package site.springcat.bionicrunner;

import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract.Document;
import android.provider.DocumentsContract.Root;
import android.provider.DocumentsProvider;
import android.webkit.MimeTypeMap;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.util.Arrays;
import java.util.Locale;

/**
 * 作業領域 (files/home) を Android のファイルの仕組み (Storage Access Framework) でほかのアプリに見せる。
 * 読み書きのたびに、呼んだアプリの許可 ({@link WorkspaceAccess}) を確かめる。
 *
 * 文書の ID は「home:」+ files/home からの場所 (例: home:docs/a.txt。いちばん上は「home:」)。
 */
public class WorkspaceProvider extends DocumentsProvider {

    private static final String[] ROOT_COLUMNS = {Root.COLUMN_ROOT_ID, Root.COLUMN_FLAGS, Root.COLUMN_TITLE,
            Root.COLUMN_SUMMARY, Root.COLUMN_DOCUMENT_ID, Root.COLUMN_ICON, Root.COLUMN_AVAILABLE_BYTES};
    private static final String[] DOC_COLUMNS = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME,
            Document.COLUMN_MIME_TYPE, Document.COLUMN_FLAGS, Document.COLUMN_SIZE, Document.COLUMN_LAST_MODIFIED};

    /** 利用者が自分で操作している、Android のファイルの画面 (許可の対象にしない) */
    private static final String[] SYSTEM_UI = {"com.android.documentsui", "com.google.android.documentsui",
            "com.android.providers.downloads.ui", "com.google.android.providers.media.module"};

    @Override
    public boolean onCreate() {
        return true;
    }

    private Context ctx() {
        return getContext();
    }

    // ------------------------------------------------------------------ 許可

    /**
     * 呼んだアプリを確かめる。だめなら SecurityException。
     * 戻り値: 作業領域の外・隠しファイルにも触れてよいか (権限の制限を外したアプリ・利用者自身の操作)
     */
    private boolean check(String op, String docId, boolean write) {
        Context c = ctx();
        if (!WorkspaceAccess.enabled(c)) throw new SecurityException("Bionic Runner の作業領域は公開していません");
        String pkg;
        try {
            pkg = getCallingPackage();
        } catch (SecurityException e) {
            pkg = null;
        }
        boolean outside = docId != null && docId.startsWith(WorkspaceAccess.FULL_ROOT + ":");
        if (pkg == null || pkg.equals(c.getPackageName())) return true;
        if (Arrays.asList(SYSTEM_UI).contains(pkg)) {
            // 利用者が「ファイル」アプリで操作している。作業領域の外は、制限なしのアプリがあるときだけ見せる
            if (outside && !anyUnrestricted(c)) throw new SecurityException("権限の制限を外したアプリがありません");
            return outside;
        }
        if (outside || hidden(docId)) {
            boolean full = WorkspaceAccess.unrestricted(c, pkg);
            WorkspaceAccess.log(c, pkg, op, path(docId), full ? "許可 (制限なし)" : "拒否 (権限の制限)");
            if (!full) throw new SecurityException("Bionic Runner: 作業領域の外・隠しファイルには、"
                    + "設定で「権限の制限」を外したアプリだけが触れます");
            return true;
        }
        String g = WorkspaceAccess.grant(c, pkg);
        if (g == null) {
            // 初めてのアプリ: 確認の画面で聞く (答えを待つ)
            g = WorkspaceAccess.ask(c, pkg, write);
        }
        boolean ok = WorkspaceAccess.allows(g, write);
        WorkspaceAccess.log(c, pkg, op, path(docId), ok ? "許可" : g == null ? "拒否 (未回答)" : "拒否");
        if (!ok) {
            throw new SecurityException(write && WorkspaceAccess.READ.equals(g)
                    ? "Bionic Runner: このアプリには読み取りだけが許可されています"
                    : "Bionic Runner: 作業領域へのアクセスが許可されていません");
        }
        return false;
    }

    private static boolean anyUnrestricted(Context c) {
        for (String p : WorkspaceAccess.grants(c).keySet()) if (WorkspaceAccess.unrestricted(c, p)) return true;
        return false;
    }

    /** 作業領域の中の、隠しファイル・フォルダを指しているか */
    private static boolean hidden(String docId) {
        if (docId == null || !docId.startsWith(WorkspaceAccess.ROOT + ":")) return false;
        for (String part : docId.substring(WorkspaceAccess.ROOT.length() + 1).split("/")) {
            if (part.startsWith(".")) return true;
        }
        return false;
    }

    private static String path(String docId) {
        if (docId == null) return "";
        if (docId.startsWith(WorkspaceAccess.FULL_ROOT + ":")) return docId.substring(docId.indexOf(':') + 1);
        return "~/" + docId.substring(docId.indexOf(':') + 1);
    }

    // ------------------------------------------------------------------ 場所

    private File home() {
        return WorkspaceAccess.home(ctx());
    }

    /**
     * 文書の ID → ファイル。files/home の外や、隠しファイルなら FileNotFoundException
     * (full なら、隠しファイルと「all:」の端末全体も使える)
     */
    private File file(String docId, boolean full) throws FileNotFoundException {
        if (docId != null && docId.startsWith(WorkspaceAccess.FULL_ROOT + ":")) {
            if (!full) throw new FileNotFoundException("権限の制限があります");
            String abs = docId.substring(WorkspaceAccess.FULL_ROOT.length() + 1);
            if (!abs.startsWith("/")) throw new FileNotFoundException(docId);
            return new File(abs);
        }
        if (docId == null || !docId.startsWith(WorkspaceAccess.ROOT + ":")) throw new FileNotFoundException(docId);
        String rel = docId.substring(WorkspaceAccess.ROOT.length() + 1);
        for (String part : rel.split("/")) {
            if (part.isEmpty()) continue;
            if (part.startsWith(".") && !full) throw new FileNotFoundException("隠しファイルは使えません");
        }
        File home = home();
        home.mkdirs();
        File f = rel.isEmpty() ? home : new File(home, rel);
        try {
            String base = home.getCanonicalPath();
            String p = f.getCanonicalPath();
            // リンクで外を指していても、作業領域の外へは出さない
            if (!p.equals(base) && !p.startsWith(base + "/")) throw new FileNotFoundException("作業領域の外です");
        } catch (IOException e) {
            throw new FileNotFoundException(e.getMessage());
        }
        return f;
    }

    /** full の場所 (「all:」) のファイルなら、その形の ID にする */
    private String docId(File f, String like) {
        if (like != null && like.startsWith(WorkspaceAccess.FULL_ROOT + ":")) {
            return WorkspaceAccess.FULL_ROOT + ":" + f.getAbsolutePath();
        }
        return docId(f);
    }

    private String docId(File f) {
        String base = home().getAbsolutePath();
        String p = f.getAbsolutePath();
        return WorkspaceAccess.ROOT + ":" + (p.equals(base) ? "" : p.substring(base.length() + 1));
    }

    private static String mime(File f) {
        if (f.isDirectory()) return Document.MIME_TYPE_DIR;
        String n = f.getName();
        int dot = n.lastIndexOf('.');
        if (dot > 0) {
            String m = MimeTypeMap.getSingleton().getMimeTypeFromExtension(n.substring(dot + 1).toLowerCase(Locale.ROOT));
            if (m != null) return m;
        }
        return "application/octet-stream";
    }

    private void row(MatrixCursor c, File f, String id) {
        boolean top = f.equals(home()) || id.equals(WorkspaceAccess.FULL_ROOT + ":/");
        int flags = 0;
        if (f.isDirectory()) {
            if (f.canWrite()) flags |= Document.FLAG_DIR_SUPPORTS_CREATE;
        } else if (f.canWrite()) {
            flags |= Document.FLAG_SUPPORTS_WRITE;
        }
        if (!top && f.getParentFile() != null && f.getParentFile().canWrite()) {
            flags |= Document.FLAG_SUPPORTS_DELETE | Document.FLAG_SUPPORTS_RENAME;
        }
        MatrixCursor.RowBuilder r = c.newRow();
        r.add(Document.COLUMN_DOCUMENT_ID, id);
        r.add(Document.COLUMN_DISPLAY_NAME, f.equals(home()) && id.startsWith(WorkspaceAccess.ROOT + ":")
                ? "Bionic Runner の作業領域" : top ? "端末全体 (制限なし)" : f.getName());
        r.add(Document.COLUMN_MIME_TYPE, mime(f));
        r.add(Document.COLUMN_FLAGS, flags);
        r.add(Document.COLUMN_SIZE, f.isFile() ? f.length() : null);
        r.add(Document.COLUMN_LAST_MODIFIED, f.lastModified());
    }

    /** 新しく作る名前として使えるか */
    private static String safeName(String name, boolean full) throws FileNotFoundException {
        String n = name == null ? "" : name.trim();
        if (n.isEmpty() || n.contains("/") || n.contains("\0") || n.equals(".") || n.equals("..")
                || (n.startsWith(".") && !full)) {
            throw new FileNotFoundException("使えない名前です (「/」を含む・「.」で始まる名前は使えません)");
        }
        return n;
    }

    // ------------------------------------------------------------------ DocumentsProvider

    @Override
    public Cursor queryRoots(String[] projection) {
        MatrixCursor c = new MatrixCursor(projection != null ? projection : ROOT_COLUMNS);
        if (!WorkspaceAccess.enabled(ctx())) return c;
        MatrixCursor.RowBuilder r = c.newRow();
        r.add(Root.COLUMN_ROOT_ID, WorkspaceAccess.ROOT);
        r.add(Root.COLUMN_FLAGS, Root.FLAG_SUPPORTS_CREATE | Root.FLAG_SUPPORTS_IS_CHILD | Root.FLAG_LOCAL_ONLY);
        r.add(Root.COLUMN_TITLE, "Bionic Runner");
        r.add(Root.COLUMN_SUMMARY, "アプリの作業領域");
        r.add(Root.COLUMN_DOCUMENT_ID, WorkspaceAccess.ROOT + ":");
        r.add(Root.COLUMN_ICON, R.drawable.ic_launcher);
        r.add(Root.COLUMN_AVAILABLE_BYTES, home().getUsableSpace());
        // 権限の制限を外したアプリがあるときだけ、端末全体も出す
        if (anyUnrestricted(ctx())) {
            MatrixCursor.RowBuilder f = c.newRow();
            f.add(Root.COLUMN_ROOT_ID, WorkspaceAccess.FULL_ROOT);
            f.add(Root.COLUMN_FLAGS, Root.FLAG_SUPPORTS_CREATE | Root.FLAG_SUPPORTS_IS_CHILD | Root.FLAG_LOCAL_ONLY);
            f.add(Root.COLUMN_TITLE, "Bionic Runner (制限なし)");
            f.add(Root.COLUMN_SUMMARY, "端末全体 (権限の制限を外したアプリだけ)");
            f.add(Root.COLUMN_DOCUMENT_ID, WorkspaceAccess.FULL_ROOT + ":/");
            f.add(Root.COLUMN_ICON, R.drawable.ic_launcher);
        }
        return c;
    }

    @Override
    public Cursor queryDocument(String documentId, String[] projection) throws FileNotFoundException {
        boolean full = check("情報", documentId, false);
        MatrixCursor c = new MatrixCursor(projection != null ? projection : DOC_COLUMNS);
        File f = file(documentId, full);
        if (!f.exists()) throw new FileNotFoundException(documentId);
        row(c, f, documentId);
        return c;
    }

    @Override
    public Cursor queryChildDocuments(String parentDocumentId, String[] projection, String sortOrder)
            throws FileNotFoundException {
        boolean full = check("一覧", parentDocumentId, false);
        MatrixCursor c = new MatrixCursor(projection != null ? projection : DOC_COLUMNS);
        File[] kids = file(parentDocumentId, full).listFiles();
        if (kids != null) {
            Arrays.sort(kids);
            for (File k : kids) {
                if (k.getName().startsWith(".") && !full) continue;
                row(c, k, docId(k, parentDocumentId));
            }
        }
        return c;
    }

    @Override
    public ParcelFileDescriptor openDocument(String documentId, String mode, CancellationSignal signal)
            throws FileNotFoundException {
        boolean write = mode != null && (mode.contains("w") || mode.contains("a"));
        boolean full = check(write ? "書き込み" : "読み取り", documentId, write);
        File f = file(documentId, full);
        if (f.isDirectory()) throw new FileNotFoundException("フォルダは開けません");
        return ParcelFileDescriptor.open(f, ParcelFileDescriptor.parseMode(mode == null ? "r" : mode));
    }

    @Override
    public String createDocument(String parentDocumentId, String mimeType, String displayName)
            throws FileNotFoundException {
        boolean full = check("作成", parentDocumentId + "/" + displayName, true);
        File dir = file(parentDocumentId, full);
        String name = safeName(displayName, full);
        boolean folder = Document.MIME_TYPE_DIR.equals(mimeType);
        // 拡張子が無ければ、種類から付ける
        if (!folder && !name.contains(".") && mimeType != null) {
            String ext = MimeTypeMap.getSingleton().getExtensionFromMimeType(mimeType);
            if (ext != null) name = name + "." + ext;
        }
        File f = new File(dir, name);
        // 同じ名前があれば「名前 (1).txt」のようにする
        for (int i = 1; f.exists() && i < 1000; i++) {
            int dot = name.lastIndexOf('.');
            String n = folder || dot <= 0 ? name + " (" + i + ")" : name.substring(0, dot) + " (" + i + ")" + name.substring(dot);
            f = new File(dir, n);
        }
        try {
            boolean ok = folder ? f.mkdir() : f.createNewFile();
            if (!ok) throw new FileNotFoundException("作れませんでした: " + f.getName());
        } catch (IOException e) {
            throw new FileNotFoundException(e.getMessage());
        }
        String id = docId(f, parentDocumentId);
        file(id, full); // 決まった場所の中に作れたかを確かめる
        return id;
    }

    @Override
    public void deleteDocument(String documentId) throws FileNotFoundException {
        boolean full = check("削除", documentId, true);
        File f = file(documentId, full);
        if (f.equals(home()) || f.getPath().equals("/")) throw new FileNotFoundException("いちばん上は消せません");
        StdFolders.ensure(home());
        String why = StdFolders.protectedReason(f.getAbsolutePath());
        if (why != null) throw new FileNotFoundException(why);
        if (!deleteTree(f)) throw new FileNotFoundException("消せませんでした");
    }

    private static boolean deleteTree(File f) {
        if (f.isDirectory() && !Archive.isSymlink(f)) {
            File[] kids = f.listFiles();
            if (kids != null) for (File k : kids) deleteTree(k);
        }
        return f.delete();
    }

    @Override
    public String renameDocument(String documentId, String displayName) throws FileNotFoundException {
        boolean full = check("名前の変更", documentId, true);
        File f = file(documentId, full);
        if (f.equals(home()) || f.getPath().equals("/")) throw new FileNotFoundException("いちばん上の名前は変えられません");
        StdFolders.ensure(home());
        String why = StdFolders.protectedReason(f.getAbsolutePath());
        if (why != null) throw new FileNotFoundException(why);
        File to = new File(f.getParentFile(), safeName(displayName, full));
        if (to.exists()) throw new FileNotFoundException("同じ名前があります");
        if (!f.renameTo(to)) throw new FileNotFoundException("名前を変えられませんでした");
        return docId(to, documentId);
    }

    @Override
    public boolean isChildDocument(String parentDocumentId, String documentId) {
        try {
            if (parentDocumentId.startsWith(WorkspaceAccess.FULL_ROOT + ":") != documentId.startsWith(WorkspaceAccess.FULL_ROOT + ":")) {
                return false;
            }
            String p = file(parentDocumentId, true).getCanonicalPath();
            String d = file(documentId, true).getCanonicalPath();
            return d.equals(p) || d.startsWith(p.equals("/") ? "/" : p + "/");
        } catch (IOException e) {
            return false;
        }
    }

    @Override
    public String getDocumentType(String documentId) throws FileNotFoundException {
        // 種類を聞くだけでも、作業領域の外は制限なしのアプリ (と利用者の操作) にだけ答える
        String pkg;
        try {
            pkg = getCallingPackage();
        } catch (SecurityException e) {
            pkg = null;
        }
        boolean full = pkg == null || pkg.equals(ctx().getPackageName()) || Arrays.asList(SYSTEM_UI).contains(pkg)
                || WorkspaceAccess.unrestricted(ctx(), pkg);
        return mime(file(documentId, full));
    }
}
