package site.springcat.bionicrunner.pc;

import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.Inet4Address;
import java.net.Inet6Address;
import java.net.InetAddress;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.KeyFactory;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.MessageDigest;
import java.security.PublicKey;
import java.security.SecureRandom;
import java.security.spec.ECGenParameterSpec;
import java.security.spec.X509EncodedKeySpec;

import javax.crypto.Cipher;
import javax.crypto.KeyAgreement;
import javax.crypto.Mac;
import javax.crypto.SecretKeyFactory;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.PBEKeySpec;
import javax.crypto.spec.SecretKeySpec;

/**
 * 「パソコンとつなぐ」を Wi-Fi (スマホのテザリング・同じ Wi-Fi) でつなぐときの、暗号と確認の決まり。
 * スマホと Bionic Runner PC で同じもの (スマホの版は site.springcat.bionicrunner.LinkCrypto。中身は同じにする)。
 *
 * USB (adb) と違って、同じネットワークのほかの機器からもつなごうとできるので:
 *   ・スマホの画面に出す「接続コード」(10 文字、約 50bit。1 回使うか間違えると変わる) を、パソコンで打ってもらう
 *   ・鍵の交換 (ECDH P-256) をして、その結果と接続コードから、その接続だけの鍵を作る。お互いに
 *     「同じコードを知っている」ことを確かめ合ってから、画面・打った文字・キーを送る
 *   ・そのあとは、すべて AES-256-GCM で暗号にして送る (盗み見・書き換えを防ぐ。パスワードも打つため)
 * 接続コードは、どちらも保存しない。インターネットには何も送らない (同じネットワークの中だけ)。
 * 外部のライブラリは使わない (Java と Android に入っている暗号だけ)。
 */
final class LinkCrypto {

    /** スマホが待ち受ける TCP の番号 */
    static final int TCP_PORT = 47631;
    /** パソコンがスマホを探すときの UDP の番号 (「BRLK?」に「BRLK!」+ 向き + 名前で答える) */
    static final int UDP_PORT = 47632;
    private static final int VERSION = 1;
    /** 見まちがえやすい文字 (0・O・1・I・L) は使わない */
    private static final String ALPHA = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";
    private static final int CODE_LEN = 10;
    private static final int ITER = 60000;
    private static final int MAX_RECORD = 24 << 20;
    private static final SecureRandom RNG = new SecureRandom();

    private LinkCrypto() {
    }

    /** 接続コードが違ったとき */
    static final class BadCodeException extends IOException {
        BadCodeException(String m) {
            super(m);
        }
    }

    /** 暗号にした流れ */
    static final class Channel {
        final InputStream in;
        final OutputStream out;

        Channel(InputStream in, OutputStream out) {
            this.in = in;
            this.out = out;
        }
    }

    static String newCode() {
        StringBuilder sb = new StringBuilder(CODE_LEN);
        for (int i = 0; i < CODE_LEN; i++) sb.append(ALPHA.charAt(RNG.nextInt(ALPHA.length())));
        return sb.toString();
    }

    /** 打ったコードを、比べる形にする (大文字にして、区切りの - や空白を外す。O は 0、I・L は 1 と打ちまちがえやすい) */
    static String normalize(String s) {
        StringBuilder sb = new StringBuilder();
        for (char ch : s.toUpperCase(java.util.Locale.ROOT).toCharArray()) {
            if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z')) sb.append(ch);
        }
        return sb.toString();
    }

    /** 見せる形 (ABCDE-FGHJK) */
    static String pretty(String code) {
        return code.length() == CODE_LEN ? code.substring(0, 5) + "-" + code.substring(5) : code;
    }

    /** 家庭・テザリングのネットワークの中の相手か (10.x・172.16〜31.x・192.168.x・169.254.x・IPv6 の fe80::・fc00::) */
    static boolean privateAddress(InetAddress a) {
        if (a == null) return false;
        if (a.isLoopbackAddress() || a.isSiteLocalAddress() || a.isLinkLocalAddress()) return true;
        if (a instanceof Inet6Address) return (a.getAddress()[0] & 0xfe) == 0xfc;
        if (a instanceof Inet4Address) {
            byte[] b = a.getAddress();
            return (b[0] & 255) == 100 && (b[1] & 0xc0) == 64; // 100.64.0.0/10 (一部の端末のテザリング)
        }
        return false;
    }

    // ------------------------------------------------------------------ あいさつ

    /** スマホの側。コードが違えば BadCodeException (相手には「違う」とだけ返す) */
    static Channel phone(InputStream rawIn, OutputStream rawOut, String code) throws IOException {
        DataInputStream in = new DataInputStream(rawIn);
        DataOutputStream out = new DataOutputStream(rawOut);
        try {
            KeyPair kp = keyPair();
            byte[] myPub = kp.getPublic().getEncoded();
            byte[] salt = new byte[16];
            RNG.nextBytes(salt);
            out.write(new byte[]{'B', 'R', 'W', 'F', VERSION});
            out.write(salt);
            out.writeShort(myPub.length);
            out.write(myPub);
            out.flush();
            byte[] head = new byte[5];
            in.readFully(head);
            checkHead(head);
            byte[] pcPub = readBytes(in, 4096);
            byte[] pcConfirm = new byte[32];
            in.readFully(pcConfirm);
            byte[] master = master(kp, pcPub, code, salt, myPub, pcPub);
            if (!MessageDigest.isEqual(pcConfirm, hmac(master, "confirm pc"))) {
                out.writeByte(0);
                out.flush();
                throw new BadCodeException("接続コードが違います");
            }
            out.writeByte(1);
            out.write(hmac(master, "confirm phone"));
            out.flush();
            return new Channel(new OpenIn(rawIn, hmac(master, "key pc->phone"), 'C'),
                    new SealOut(rawOut, hmac(master, "key phone->pc"), 'P'));
        } catch (GeneralSecurityException e) {
            throw new IOException("暗号を使えません: " + e.getMessage());
        }
    }

    /** パソコンの側。code は利用者が打ったもの */
    static Channel pc(InputStream rawIn, OutputStream rawOut, String code) throws IOException {
        DataInputStream in = new DataInputStream(rawIn);
        DataOutputStream out = new DataOutputStream(rawOut);
        try {
            byte[] head = new byte[5];
            in.readFully(head);
            checkHead(head);
            byte[] salt = new byte[16];
            in.readFully(salt);
            byte[] phonePub = readBytes(in, 4096);
            KeyPair kp = keyPair();
            byte[] myPub = kp.getPublic().getEncoded();
            byte[] master = master(kp, phonePub, code, salt, phonePub, myPub);
            out.write(new byte[]{'B', 'R', 'W', 'F', VERSION});
            out.writeShort(myPub.length);
            out.write(myPub);
            out.write(hmac(master, "confirm pc"));
            out.flush();
            int ok = in.read();
            if (ok != 1) throw new BadCodeException("接続コードが違います (スマホの画面に出ているコードを打ってください。"
                    + "間違えると、スマホのコードが新しくなります)");
            byte[] phoneConfirm = new byte[32];
            in.readFully(phoneConfirm);
            if (!MessageDigest.isEqual(phoneConfirm, hmac(master, "confirm phone"))) {
                throw new IOException("相手を確かめられませんでした (別の機器が割り込んでいるかもしれません)");
            }
            return new Channel(new OpenIn(rawIn, hmac(master, "key phone->pc"), 'P'),
                    new SealOut(rawOut, hmac(master, "key pc->phone"), 'C'));
        } catch (GeneralSecurityException e) {
            throw new IOException("暗号を使えません: " + e.getMessage());
        }
    }

    private static void checkHead(byte[] h) throws IOException {
        if (h[0] != 'B' || h[1] != 'R' || h[2] != 'W' || h[3] != 'F') throw new IOException("相手が Bionic Runner ではありません");
        if (h[4] != VERSION) throw new IOException("スマホの Bionic Runner と Bionic Runner PC の版が合いません (どちらも新しくしてください)");
    }

    private static byte[] readBytes(DataInputStream in, int max) throws IOException {
        int n = in.readUnsignedShort();
        if (n <= 0 || n > max) throw new IOException("おかしなデータ");
        byte[] b = new byte[n];
        in.readFully(b);
        return b;
    }

    private static KeyPair keyPair() throws GeneralSecurityException {
        KeyPairGenerator g = KeyPairGenerator.getInstance("EC");
        g.initialize(new ECGenParameterSpec("secp256r1"), RNG);
        return g.generateKeyPair();
    }

    /** 鍵の交換の結果・接続コード・やりとりした中身から、その接続だけの元の鍵を作る */
    private static byte[] master(KeyPair mine, byte[] otherPub, String code, byte[] salt, byte[] phonePub, byte[] pcPub)
            throws GeneralSecurityException {
        PublicKey other = KeyFactory.getInstance("EC").generatePublic(new X509EncodedKeySpec(otherPub));
        KeyAgreement ka = KeyAgreement.getInstance("ECDH");
        ka.init(mine.getPrivate());
        ka.doPhase(other, true);
        byte[] shared = ka.generateSecret();
        // コードから鍵を作るのに時間をかけて、盗み見たやりとりからコードを総当たりで探せないようにする
        // (PBKDF2WithHmacSHA1 は Android 7 (API 24) から使える)
        char[] cc = normalize(code).toCharArray();
        byte[] codeKey = SecretKeyFactory.getInstance("PBKDF2WithHmacSHA1")
                .generateSecret(new PBEKeySpec(cc, salt, ITER, 256)).getEncoded();
        java.util.Arrays.fill(cc, '\0');
        Mac m = Mac.getInstance("HmacSHA256");
        m.init(new SecretKeySpec(codeKey, "HmacSHA256"));
        m.update("BRWF1".getBytes(StandardCharsets.US_ASCII));
        m.update(shared);
        m.update(phonePub);
        m.update(pcPub);
        m.update(salt);
        byte[] master = m.doFinal();
        java.util.Arrays.fill(shared, (byte) 0);
        java.util.Arrays.fill(codeKey, (byte) 0);
        return master;
    }

    private static byte[] hmac(byte[] key, String label) throws GeneralSecurityException {
        Mac m = Mac.getInstance("HmacSHA256");
        m.init(new SecretKeySpec(key, "HmacSHA256"));
        return m.doFinal(label.getBytes(StandardCharsets.US_ASCII));
    }

    private static byte[] nonce(char dir, long counter) {
        byte[] n = new byte[12];
        n[0] = 'B';
        n[1] = 'R';
        n[2] = 'L';
        n[3] = (byte) dir;
        for (int i = 0; i < 8; i++) n[4 + i] = (byte) (counter >>> (56 - 8 * i));
        return n;
    }

    // ------------------------------------------------------------------ 暗号にした流れ

    /** 書いたものを flush のたびに 1 つのまとまり ([長さ 4 バイト][暗号 + 確認の印 16 バイト]) にして送る */
    private static final class SealOut extends OutputStream {
        private final DataOutputStream raw;
        private final SecretKeySpec key;
        private final char dir;
        private final ByteArrayOutputStream buf = new ByteArrayOutputStream(1 << 16);
        private long counter;

        SealOut(OutputStream raw, byte[] key, char dir) {
            this.raw = new DataOutputStream(raw);
            this.key = new SecretKeySpec(key, "AES");
            this.dir = dir;
        }

        @Override
        public synchronized void write(int b) throws IOException {
            buf.write(b);
            if (buf.size() >= (1 << 20)) seal();
        }

        @Override
        public synchronized void write(byte[] b, int off, int len) throws IOException {
            buf.write(b, off, len);
            if (buf.size() >= (1 << 20)) seal();
        }

        @Override
        public synchronized void flush() throws IOException {
            seal();
            raw.flush();
        }

        private void seal() throws IOException {
            if (buf.size() == 0) return;
            try {
                Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
                c.init(Cipher.ENCRYPT_MODE, key, new GCMParameterSpec(128, nonce(dir, counter++)));
                byte[] ct = c.doFinal(buf.toByteArray());
                buf.reset();
                raw.writeInt(ct.length);
                raw.write(ct);
            } catch (GeneralSecurityException e) {
                throw new IOException("暗号にできません: " + e.getMessage());
            }
        }

        @Override
        public void close() throws IOException {
            raw.close();
        }
    }

    /** SealOut のまとまりを読んで、確かめてから中身を返す (書き換えられていれば IOException) */
    private static final class OpenIn extends InputStream {
        private final DataInputStream raw;
        private final SecretKeySpec key;
        private final char dir;
        private byte[] cur = new byte[0];
        private int pos;
        private long counter;

        OpenIn(InputStream raw, byte[] key, char dir) {
            this.raw = new DataInputStream(raw);
            this.key = new SecretKeySpec(key, "AES");
            this.dir = dir;
        }

        private boolean fill() throws IOException {
            while (pos >= cur.length) {
                int len;
                try {
                    len = raw.readInt();
                } catch (EOFException e) {
                    return false;
                }
                if (len < 16 || len > MAX_RECORD) throw new IOException("おかしなデータ");
                byte[] ct = new byte[len];
                raw.readFully(ct);
                try {
                    Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
                    c.init(Cipher.DECRYPT_MODE, key, new GCMParameterSpec(128, nonce(dir, counter++)));
                    cur = c.doFinal(ct);
                    pos = 0;
                } catch (GeneralSecurityException e) {
                    throw new IOException("届いたデータが書き換えられています (接続を切りました)");
                }
            }
            return true;
        }

        @Override
        public int read() throws IOException {
            if (!fill()) return -1;
            return cur[pos++] & 255;
        }

        @Override
        public int read(byte[] b, int off, int len) throws IOException {
            if (len == 0) return 0;
            if (!fill()) return -1;
            int n = Math.min(len, cur.length - pos);
            System.arraycopy(cur, pos, b, off, n);
            pos += n;
            return n;
        }

        @Override
        public int available() {
            return cur.length - pos;
        }

        @Override
        public void close() throws IOException {
            raw.close();
        }
    }
}
