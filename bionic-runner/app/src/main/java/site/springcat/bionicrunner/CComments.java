package site.springcat.bionicrunner;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

/**
 * C のソースから、コメント (// … と /* … *&#47;) を消す (「AI に作らせる」で、ビルドの前に)。
 *   ・文字列 ("…") と文字 ('…') の中の // や /* は消さない ("http://…" など)
 *   ・行の数は変えない (コメントの中の改行は残す)。エラーの行番号が、元のソースと同じになる
 *   ・/* … *&#47; は、前後の字がくっつかないように空白 1 つにする
 *   ・// の行の終わりの \ (次の行もコメントになる、C の決まり) も、そのとおりに扱う
 * 1 バイトずつ読むので、大きなファイルでもメモリを使わない。UTF-8 の日本語もそのまま通る。
 */
final class CComments {

    private CComments() {
    }

    static String strip(String s) {
        ByteArrayOutputStream out = new ByteArrayOutputStream(s.length());
        try {
            strip(new ByteArrayInputStream(s.getBytes(StandardCharsets.UTF_8)), out);
        } catch (IOException e) {
            return s;
        }
        return new String(out.toByteArray(), StandardCharsets.UTF_8);
    }

    static void strip(File from, File to) throws IOException {
        try (InputStream in = new BufferedInputStream(new FileInputStream(from), 1 << 16);
             OutputStream out = new BufferedOutputStream(new FileOutputStream(to), 1 << 16)) {
            strip(in, out);
        }
    }

    private static final int CODE = 0, SLASH = 1, LINE = 2, LINE_BS = 3, BLOCK = 4, BLOCK_STAR = 5,
            STR = 6, STR_BS = 7, CHR = 8, CHR_BS = 9;

    /** in を読んで、コメントを消したものを out に書く。消したコメントの数を返す */
    static int strip(InputStream in, OutputStream out) throws IOException {
        int st = CODE, count = 0, b;
        while ((b = in.read()) >= 0) {
            switch (st) {
                case CODE:
                    if (b == '/') st = SLASH;
                    else {
                        if (b == '"') st = STR;
                        else if (b == '\'') st = CHR;
                        out.write(b);
                    }
                    break;
                case SLASH:
                    if (b == '/') {
                        st = LINE;
                        count++;
                    } else if (b == '*') {
                        st = BLOCK;
                        count++;
                    } else {
                        out.write('/');
                        st = CODE;
                        if (b == '"') st = STR;
                        else if (b == '\'') st = CHR;
                        out.write(b);
                    }
                    break;
                case LINE:
                    if (b == '\n') {
                        out.write('\n');
                        st = CODE;
                    } else if (b == '\\') {
                        st = LINE_BS;
                    }
                    break;
                case LINE_BS:
                    // \ の次の改行 (\r\n も) は、コメントが次の行へ続く
                    if (b == '\n') out.write('\n');
                    if (b != '\r' && b != '\\') st = LINE;
                    break;
                case BLOCK:
                    if (b == '*') st = BLOCK_STAR;
                    else if (b == '\n') out.write('\n');
                    break;
                case BLOCK_STAR:
                    if (b == '/') {
                        out.write(' ');
                        st = CODE;
                    } else if (b != '*') {
                        if (b == '\n') out.write('\n');
                        st = BLOCK;
                    }
                    break;
                case STR:
                    out.write(b);
                    if (b == '\\') st = STR_BS;
                    else if (b == '"' || b == '\n') st = CODE;
                    break;
                case STR_BS:
                    out.write(b);
                    st = STR;
                    break;
                case CHR:
                    out.write(b);
                    if (b == '\\') st = CHR_BS;
                    else if (b == '\'' || b == '\n') st = CODE;
                    break;
                case CHR_BS:
                    out.write(b);
                    st = CHR;
                    break;
                default:
                    break;
            }
        }
        if (st == SLASH) out.write('/');
        return count;
    }
}
