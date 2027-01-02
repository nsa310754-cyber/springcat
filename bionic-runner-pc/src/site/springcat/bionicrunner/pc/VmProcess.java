package site.springcat.bionicrunner.pc;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.net.StandardProtocolFamily;
import java.net.UnixDomainSocketAddress;
import java.nio.ByteBuffer;
import java.nio.channels.SocketChannel;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.function.Consumer;

/** 動いている仮想マシン (QEMU のプロセス) */
final class VmProcess {

    private static final Map<String, VmProcess> RUNNING = new ConcurrentHashMap<>();

    final Vm vm;
    private final Process process;
    private final String monitor;

    private VmProcess(Vm vm, Process process, String monitor) {
        this.vm = vm;
        this.process = process;
        this.monitor = monitor;
    }

    static VmProcess get(String name) {
        VmProcess p = RUNNING.get(name);
        if (p != null && !p.process.isAlive()) {
            RUNNING.remove(name);
            return null;
        }
        return p;
    }

    /**
     * 起動する。log には QEMU の出力 (エラーなど) を 1 行ずつ渡す。onExit は終わったとき (終了コード)
     */
    static VmProcess start(Vm vm, Consumer<String> log, Consumer<Integer> onExit) throws IOException {
        if (get(vm.name) != null) throw new IOException(vm.name + " はもう動いています");
        vm.prepare();
        String name = Vm.newMonitorName();
        String monitor = Paths.windows() ? name : new File(vm.dir(), "qmp.sock").getAbsolutePath();
        if (!Paths.windows()) new File(monitor).delete();
        boolean accel = !"0".equals(System.getenv("BRPC_ACCEL"));
        List<String> cmd = vm.command(monitor, accel);
        // 試すとき用: 環境変数 BRPC_EXTRA_ARGS に書いたもの (空白で区切る) を QEMU に足す
        String extra = System.getenv("BRPC_EXTRA_ARGS");
        if (extra != null && !extra.trim().isEmpty()) cmd.addAll(java.util.Arrays.asList(extra.trim().split("\\s+")));
        log.accept("起動: " + String.join(" ", cmd));
        Process p = new ProcessBuilder(cmd).directory(vm.dir()).redirectErrorStream(true).start();
        p.getOutputStream().close();
        VmProcess vp = new VmProcess(vm, p, monitor);
        RUNNING.put(vm.name, vp);
        Thread t = new Thread(() -> {
            StringBuilder line = new StringBuilder();
            try (InputStream in = p.getInputStream()) {
                byte[] buf = new byte[4096];
                int n;
                while ((n = in.read(buf)) > 0) {
                    String s = new String(buf, 0, n, StandardCharsets.UTF_8);
                    for (char c : s.toCharArray()) {
                        if (c == '\n') {
                            log.accept(line.toString().replace("\r", ""));
                            line.setLength(0);
                        } else {
                            line.append(c);
                        }
                    }
                }
            } catch (IOException ignored) {
            }
            if (line.length() > 0) log.accept(line.toString());
            int code;
            try {
                code = p.waitFor();
            } catch (InterruptedException e) {
                code = -1;
            }
            RUNNING.remove(vm.name, vp);
            onExit.accept(code);
        }, "qemu-" + vm.name);
        t.setDaemon(true);
        t.start();
        return vp;
    }

    boolean alive() {
        return process.isAlive();
    }

    /** 電源ボタンを押したのと同じ (中の OS が終わる処理をする) */
    void powerButton() throws IOException {
        qmp("{\"execute\":\"system_powerdown\"}");
    }

    /** すぐに止める (保存していないものは消える) */
    void kill() {
        process.destroyForcibly();
    }

    /** QMP で命令を 1 つ送り、返事を確かめる。QEMU がはねたら IOException */
    private void qmp(String command) throws IOException {
        String msg = "{\"execute\":\"qmp_capabilities\"}\n" + command + "\n";
        // 返事は 1 行ずつ: あいさつ → qmp_capabilities の返事 → 命令の返事 (途中に知らせ (event) が入ることもある)
        if (Paths.windows()) {
            try (RandomAccessFile f = new RandomAccessFile("\\\\.\\pipe\\" + monitor, "rw")) {
                readLine(f);
                f.write(msg.getBytes(StandardCharsets.UTF_8));
                check(f::read);
            }
        } else {
            try (SocketChannel ch = SocketChannel.open(StandardProtocolFamily.UNIX)) {
                ch.connect(UnixDomainSocketAddress.of(monitor));
                ByteBuffer one = ByteBuffer.allocate(1);
                Reader r = () -> {
                    one.clear();
                    return ch.read(one) <= 0 ? -1 : one.get(0) & 0xff;
                };
                readLine(r);
                ch.write(ByteBuffer.wrap(msg.getBytes(StandardCharsets.UTF_8)));
                check(r);
            }
        }
    }

    private interface Reader {
        int read() throws IOException;
    }

    /** 返事を 2 つ (qmp_capabilities と命令の分) 読み、どちらかが error ならはねる */
    private static void check(Reader r) throws IOException {
        int answers = 0;
        for (int i = 0; i < 20 && answers < 2; i++) {
            String line = readLine(r);
            if (line == null) throw new IOException("QEMU が返事をしません");
            if (line.contains("\"error\"")) throw new IOException(line);
            if (line.contains("\"return\"")) answers++;
        }
        if (answers < 2) throw new IOException("QEMU の返事が足りません");
    }

    private static String readLine(Reader r) throws IOException {
        StringBuilder sb = new StringBuilder();
        int c;
        while ((c = r.read()) >= 0 && c != '\n') {
            if (sb.length() < 65536) sb.append((char) c);
        }
        return c < 0 && sb.length() == 0 ? null : sb.toString();
    }

    private static String readLine(RandomAccessFile f) throws IOException {
        return readLine(f::read);
    }
}
