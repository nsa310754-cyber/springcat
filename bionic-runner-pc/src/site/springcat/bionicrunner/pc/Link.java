package site.springcat.bionicrunner.pc;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

/**
 * 「パソコンとつなぐ」の通信の決まり (スマホと Bionic Runner PC で同じもの。Android 版の PcLink.java と同じもの)。
 *
 * つなぎ方: USB ケーブル + USB デバッグ。PC が adb forward でスマホの中の名前付きソケット (SOCKET) につなぐ。
 * スマホは、つないできた相手が adb (シェルの権限 = uid 2000、root の adb なら 0) のときだけ受け付ける。
 * ほかのアプリからはつなげない (USB デバッグを許可したパソコンだけ)。インターネットには何も送らない。
 *
 * はじめに、スマホが「BRLK」・版・どちら向きか・端末の名前を送り、PC が「BRLK」・版を返す。
 * そのあとは [種類 1 バイト][長さ 4 バイト][中身] を両方向に送る。
 * 画面の絵は JPEG。受け取った側は描いたら ACK を返す (送る側は、返事の無い絵を 2 枚までにする)。
 * 打った文字とキーは、相手に渡すだけで、どちらの側でも保存も記録もしない (パスワードも打つため)。
 */
final class Link {

    static final String SOCKET = "site.springcat.bionicrunner.pclink";
    static final int VERSION = 1;
    /** スマホの画面をパソコンに出す (パソコンで操作する) */
    static final int MODE_PHONE_SCREEN = 1;
    /** パソコンの画面をスマホに出す (スマホで操作する) */
    static final int MODE_PC_SCREEN = 2;

    static final int T_FRAME = 1, T_ACK = 2, T_POINTER = 3, T_WHEEL = 4, T_TEXT = 5, T_KEY = 6, T_BYE = 7,
            T_PING = 8, T_INFO = 9;
    static final int MAX = 16 << 20;

    static final int DOWN = 0, MOVE = 1, UP = 2;
    static final int LEFT = 0, RIGHT = 1, MIDDLE = 2;
    static final int SHIFT = 1, CTRL = 2, ALT = 4, META = 8;

    /** キーの番号 (0x20 以上は、その文字のキー。Ctrl+C などに使う) */
    static final int K_ENTER = 1, K_BACKSPACE = 2, K_TAB = 3, K_ESC = 4, K_LEFT = 5, K_RIGHT = 6, K_UP = 7,
            K_DOWN = 8, K_DELETE = 9, K_HOME = 10, K_END = 11, K_PGUP = 12, K_PGDN = 13, K_F1 = 14,
            K_BACK = 40, K_HOMESCREEN = 41, K_RECENTS = 42, K_NOTIFY = 43;

    private Link() {
    }

    static final class Msg {
        final int type;
        final byte[] data;

        Msg(int type, byte[] data) {
            this.type = type;
            this.data = data;
        }

        int u8(int i) {
            return data[i] & 255;
        }

        int u16(int i) {
            return ((data[i] & 255) << 8) | (data[i + 1] & 255);
        }

        int s16(int i) {
            return (short) u16(i);
        }

        int s32(int i) {
            return (u16(i) << 16) | u16(i + 2);
        }

        String text() {
            return new String(data, StandardCharsets.UTF_8);
        }
    }

    static final class Conn {
        final DataInputStream in;
        final DataOutputStream out;

        Conn(InputStream i, OutputStream o) {
            in = new DataInputStream(new BufferedInputStream(i, 1 << 16));
            out = new DataOutputStream(new BufferedOutputStream(o, 1 << 16));
        }

        /** PC の側のあいさつ。スマホが送ってきた向き (MODE_…) と端末の名前を返す */
        Object[] helloAsPc() throws IOException {
            byte[] b = new byte[6];
            in.readFully(b);
            if (b[0] != 'B' || b[1] != 'R' || b[2] != 'L' || b[3] != 'K') throw new IOException("相手が Bionic Runner ではありません");
            String name = in.readUTF();
            out.write(new byte[]{'B', 'R', 'L', 'K', VERSION});
            out.flush();
            if (b[4] != VERSION) throw new IOException("スマホの Bionic Runner と版が合いません (どちらも新しくしてください)");
            return new Object[]{b[5] & 255, name};
        }

        /** スマホの側のあいさつ。相手が Bionic Runner PC でなければ IOException */
        void helloAsPhone(int mode, String name) throws IOException {
            out.write(new byte[]{'B', 'R', 'L', 'K', VERSION, (byte) mode});
            out.writeUTF(name);
            out.flush();
            byte[] b = new byte[5];
            in.readFully(b);
            if (b[0] != 'B' || b[1] != 'R' || b[2] != 'L' || b[3] != 'K') throw new IOException("相手が違います");
            if (b[4] != VERSION) throw new IOException("Bionic Runner PC の版が合いません (アプリとそろえてください)");
        }

        synchronized void send(int type, byte[] b, int off, int len) throws IOException {
            out.writeByte(type);
            out.writeInt(len);
            out.write(b, off, len);
            out.flush();
        }

        void send(int type, byte[] b) throws IOException {
            send(type, b, 0, b.length);
        }

        void send(int type) throws IOException {
            send(type, new byte[0]);
        }

        void text(int type, String s) throws IOException {
            send(type, s.getBytes(StandardCharsets.UTF_8));
        }

        void pointer(int action, int button, int x, int y) throws IOException {
            send(T_POINTER, new byte[]{(byte) action, (byte) button, (byte) (x >> 8), (byte) x, (byte) (y >> 8), (byte) y});
        }

        void wheel(int x, int y, int amount) throws IOException {
            send(T_WHEEL, new byte[]{(byte) (x >> 8), (byte) x, (byte) (y >> 8), (byte) y,
                    (byte) (amount >> 8), (byte) amount});
        }

        void key(int mods, int code) throws IOException {
            send(T_KEY, new byte[]{(byte) mods, (byte) (code >> 24), (byte) (code >> 16), (byte) (code >> 8), (byte) code});
        }

        Msg read() throws IOException {
            int type = in.read();
            if (type < 0) throw new EOFException();
            int len = in.readInt();
            if (len < 0 || len > MAX) throw new IOException("大きすぎるデータ");
            byte[] b = new byte[len];
            in.readFully(b);
            return new Msg(type, b);
        }
    }

    /** 0〜1 の位置を、送る形 (0〜65535) にする */
    static int norm(float f) {
        return Math.max(0, Math.min(65535, Math.round(f * 65535f)));
    }
}
