package site.springcat.bionicrunner.pc;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.concurrent.TimeUnit;

/** ほかのプログラムを動かす小さな部品 */
final class Run {

    private Run() {
    }

    /** 動かして、出力 (標準出力と標準エラー) を返す。終わらなければ止める。0 以外で終われば IOException */
    static String capture(List<String> cmd, int seconds) throws IOException {
        Process p = new ProcessBuilder(cmd).redirectErrorStream(true).start();
        p.getOutputStream().close();
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        Thread t = new Thread(() -> {
            try (InputStream in = p.getInputStream()) {
                byte[] buf = new byte[8192];
                int n;
                while ((n = in.read(buf)) > 0) b.write(buf, 0, n);
            } catch (IOException ignored) {
            }
        });
        t.start();
        try {
            if (!p.waitFor(seconds, TimeUnit.SECONDS)) {
                p.destroyForcibly();
                throw new IOException(cmd.get(0) + " が終わりません");
            }
            t.join(2000);
        } catch (InterruptedException e) {
            p.destroyForcibly();
            throw new IOException("やめました");
        }
        String out = new String(b.toByteArray(), StandardCharsets.UTF_8);
        if (p.exitValue() != 0) throw new IOException(out.trim().isEmpty() ? "失敗しました (" + p.exitValue() + ")" : out.trim());
        return out;
    }
}
