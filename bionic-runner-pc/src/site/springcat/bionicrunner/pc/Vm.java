package site.springcat.bionicrunner.pc;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Properties;

/**
 * 仮想マシン 1 台。vms/<名前>/ に、設定 (vm.properties)・ディスク (disk.qcow2)・UEFI の変数 (vars.fd) を置く。
 *
 * 種類:
 *  - WINDOWS_ARM64: Windows 11 の ARM64 版。この PC とは CPU が違うので、QEMU が CPU を真似る (とても遅い)
 *  - WINDOWS_X64:   Windows の x64 版。この PC と同じ CPU なので、Windows の仮想化の機能 (WHPX) で速く動かせる
 *  - LINUX:         いろいろな CPU の Linux (ISO を選ぶか、公式の Alpine Linux を取ってくる)
 *
 * ネットワークは既定で無し。付けると、仮想マシンの中からインターネットへ出られるようになる。
 * 画面は QEMU 自身の窓に出る。
 */
final class Vm {

    enum Kind {
        WINDOWS_ARM64("Windows 11 (ARM64 版)"),
        WINDOWS_X64("Windows (x64 版)"),
        LINUX("Linux など (CPU を選ぶ)");

        final String label;

        Kind(String label) {
            this.label = label;
        }

        @Override
        public String toString() {
            return label;
        }
    }

    final String name;
    Kind kind;
    Arch arch;
    int memoryMb;
    int cpus;
    int diskGb;
    /** インストールに使う ISO (無ければ null) */
    String iso;
    /** Windows のとき、ドライバ (virtio-win) の ISO もつなぐか */
    boolean virtio;
    boolean network;

    Vm(String name) {
        this.name = name;
    }

    File dir() {
        return new File(Paths.vms(), name);
    }

    File disk() {
        return new File(dir(), "disk.qcow2");
    }

    File vars() {
        return new File(dir(), "vars.fd");
    }

    /** 使える名前か (フォルダの名前にするので、記号は避ける) */
    static boolean validName(String n) {
        return n != null && n.matches("[\\p{L}\\p{N} _.-]{1,40}") && !n.startsWith(".") && !n.trim().isEmpty()
                && n.equals(n.trim());
    }

    // ------------------------------------------------------------------ 保存と読み込み

    static List<Vm> all() {
        List<Vm> r = new ArrayList<>();
        File[] ds = Paths.vms().listFiles();
        if (ds == null) return r;
        Arrays.sort(ds);
        for (File d : ds) {
            File f = new File(d, "vm.properties");
            if (!f.isFile()) continue;
            try {
                r.add(load(d.getName()));
            } catch (IOException | RuntimeException ignored) {
                // 壊れた設定は飛ばす
            }
        }
        return r;
    }

    static Vm load(String name) throws IOException {
        Properties p = new Properties();
        try (InputStream in = new FileInputStream(new File(new File(Paths.vms(), name), "vm.properties"))) {
            p.load(new java.io.InputStreamReader(in, StandardCharsets.UTF_8));
        }
        Vm v = new Vm(name);
        v.kind = Kind.valueOf(p.getProperty("kind"));
        v.arch = Arch.valueOf(p.getProperty("arch"));
        v.memoryMb = Integer.parseInt(p.getProperty("memoryMb", "2048"));
        v.cpus = Integer.parseInt(p.getProperty("cpus", "2"));
        v.diskGb = Integer.parseInt(p.getProperty("diskGb", "32"));
        String iso = p.getProperty("iso", "");
        v.iso = iso.isEmpty() ? null : iso;
        v.virtio = Boolean.parseBoolean(p.getProperty("virtio", "false"));
        v.network = Boolean.parseBoolean(p.getProperty("network", "false"));
        return v;
    }

    void save() throws IOException {
        dir().mkdirs();
        Properties p = new Properties();
        p.setProperty("kind", kind.name());
        p.setProperty("arch", arch.name());
        p.setProperty("memoryMb", String.valueOf(memoryMb));
        p.setProperty("cpus", String.valueOf(cpus));
        p.setProperty("diskGb", String.valueOf(diskGb));
        p.setProperty("iso", iso == null ? "" : iso);
        p.setProperty("virtio", String.valueOf(virtio));
        p.setProperty("network", String.valueOf(network));
        File tmp = new File(dir(), "vm.properties.tmp");
        try (OutputStream o = new FileOutputStream(tmp)) {
            p.store(new java.io.OutputStreamWriter(o, StandardCharsets.UTF_8), "Bionic Runner PC");
        }
        Files.move(tmp.toPath(), new File(dir(), "vm.properties").toPath(), StandardCopyOption.REPLACE_EXISTING);
    }

    /** ディスクと UEFI の変数を用意する (まだ無いときだけ) */
    void prepare() throws IOException {
        dir().mkdirs();
        if (!disk().isFile()) {
            Run.capture(Arrays.asList(Qemu.img(), "create", "-f", "qcow2", disk().getAbsolutePath(), diskGb + "G"), 120);
        }
        String varsTemplate = varsTemplate();
        if (varsTemplate != null && !vars().isFile()) {
            Files.copy(Qemu.firmware(varsTemplate).toPath(), vars().toPath());
        }
    }

    /** UEFI で起動する CPU のときの、変数の入れ物のひな形 (QEMU の share の中の名前)。BIOS のものは null */
    private String varsTemplate() {
        if (arch == Arch.AARCH64) return "edk2-aarch64-vars.fd";
        if (arch == Arch.RISCV64) return "edk2-riscv64-vars.fd";
        return null;
    }

    private String codeFirmware() {
        if (arch == Arch.AARCH64) return "edk2-aarch64-code.fd";
        if (arch == Arch.RISCV64) return "edk2-riscv64-code.fd";
        return null;
    }

    // ------------------------------------------------------------------ QEMU に渡すもの

    /**
     * QEMU の命令。monitor は止めるときに使う QMP (QEMU に命令を送る口) の場所
     * (Windows では名前付きパイプの名前、ほかでは UNIX ソケットのファイル)
     */
    List<String> command(String monitor, boolean hostAccel) throws IOException {
        List<String> a = new ArrayList<>();
        a.add(Qemu.system(arch));
        a.addAll(Arrays.asList("-name", name, "-m", String.valueOf(memoryMb), "-smp", String.valueOf(cpus)));
        // CPU の動かし方: 同じ CPU なら仮想化の機能、だめなら (使えなければ) QEMU が真似る
        if (arch.sameAsHost() && hostAccel) {
            if (Paths.windows()) a.addAll(Arrays.asList("-accel", "whpx,kernel-irqchip=off"));
            else a.addAll(Arrays.asList("-accel", "kvm"));
        }
        a.addAll(Arrays.asList("-accel", "tcg,thread=multi"));
        boolean win = kind != Kind.LINUX;
        switch (arch) {
            case X86_64:
            case X86:
                a.addAll(Arrays.asList("-M", arch == Arch.X86_64 ? "q35" : "pc", "-vga", "std",
                        "-device", "qemu-xhci,id=xhci", "-device", "usb-tablet,bus=xhci.0"));
                a.addAll(Arrays.asList("-drive", "if=none,id=d0,format=qcow2,discard=unmap,file=" + path(disk())));
                if (win) a.addAll(Arrays.asList("-device", "ide-hd,drive=d0,bus=ide.0,bootindex=0"));
                else a.addAll(Arrays.asList("-device", "virtio-blk-pci,drive=d0,bootindex=0"));
                if (iso != null) a.addAll(Arrays.asList(
                        "-drive", "if=none,id=cd0,media=cdrom,readonly=on,format=raw,file=" + path(new File(iso)),
                        "-device", "ide-cd,drive=cd0,bus=ide.1,bootindex=1"));
                if (win && virtio && arch == Arch.X86_64) a.addAll(Arrays.asList(
                        "-drive", "if=none,id=cd1,media=cdrom,readonly=on,format=raw,file=" + path(virtioIso()),
                        "-device", "ide-cd,drive=cd1,bus=ide.2"));
                break;
            case AARCH64:
            case RISCV64:
                a.addAll(Arrays.asList("-M", "virt", "-cpu", arch == Arch.AARCH64 ? "max" : "rv64",
                        "-drive", "if=pflash,unit=0,format=raw,readonly=on,file=" + path(Qemu.firmware(codeFirmware())),
                        "-drive", "if=pflash,unit=1,format=raw,file=" + path(vars()),
                        // Windows は、ドライバを入れるまで virtio-gpu を使えないので ramfb にする
                        "-device", win ? "ramfb" : "virtio-gpu-pci",
                        "-device", "qemu-xhci,id=xhci", "-device", "usb-kbd,bus=xhci.0", "-device", "usb-tablet,bus=xhci.0"));
                a.addAll(Arrays.asList("-drive", "if=none,id=d0,format=qcow2,discard=unmap,file=" + path(disk())));
                // Windows (ARM64) は NVMe ならドライバ無しでディスクが見える
                if (win) a.addAll(Arrays.asList("-device", "nvme,drive=d0,serial=BRPC0001,bootindex=0"));
                else a.addAll(Arrays.asList("-device", "virtio-blk-pci,drive=d0,bootindex=0"));
                if (iso != null) {
                    a.addAll(Arrays.asList("-drive", "if=none,id=cd0,media=cdrom,readonly=on,format=raw,file=" + path(new File(iso))));
                    // Windows のインストーラは USB の CD から起動できる。Linux は virtio-scsi の CD
                    if (win) a.addAll(Arrays.asList("-device", "usb-storage,bus=xhci.0,drive=cd0,removable=on,bootindex=1"));
                    else a.addAll(Arrays.asList("-device", "virtio-scsi-pci,id=scsi0", "-device", "scsi-cd,bus=scsi0.0,drive=cd0,bootindex=1"));
                }
                if (win && virtio) a.addAll(Arrays.asList(
                        "-drive", "if=none,id=cd1,media=cdrom,readonly=on,format=raw,file=" + path(virtioIso()),
                        "-device", "usb-storage,bus=xhci.0,drive=cd1,removable=on"));
                break;
            case PPC64LE:
                a.addAll(Arrays.asList("-M", "pseries",
                        "-drive", "if=none,id=d0,format=qcow2,discard=unmap,file=" + path(disk()),
                        "-device", "virtio-blk-pci,drive=d0,bootindex=0"));
                if (iso != null) a.addAll(Arrays.asList(
                        "-drive", "if=none,id=cd0,media=cdrom,readonly=on,format=raw,file=" + path(new File(iso)),
                        "-device", "virtio-scsi-pci,id=scsi0", "-device", "scsi-cd,bus=scsi0.0,drive=cd0,bootindex=1"));
                break;
            case S390X:
                a.addAll(Arrays.asList("-M", "s390-ccw-virtio",
                        "-drive", "if=none,id=d0,format=qcow2,discard=unmap,file=" + path(disk()),
                        "-device", "virtio-blk-ccw,drive=d0,bootindex=1"));
                if (iso != null) a.addAll(Arrays.asList(
                        "-drive", "if=none,id=cd0,media=cdrom,readonly=on,format=raw,file=" + path(new File(iso)),
                        "-device", "virtio-scsi-ccw,id=scsi0", "-device", "scsi-cd,bus=scsi0.0,drive=cd0,bootindex=0"));
                break;
            default:
                throw new IOException("この CPU には、まだ対応していません");
        }
        if (win) a.addAll(Arrays.asList("-rtc", "base=localtime"));
        if (network) {
            String nic;
            if (arch == Arch.S390X) nic = "virtio-net-ccw";
            // Windows (x64) は e1000e、Linux は e1000 なら、はじめからドライバがある
            else if (arch == Arch.X86_64 && win) nic = "e1000e";
            else if (arch.sameAsHost()) nic = "e1000";
            else nic = "virtio-net-pci";
            a.addAll(Arrays.asList("-netdev", "user,id=n0", "-device", nic + ",netdev=n0"));
        } else {
            a.addAll(Arrays.asList("-nic", "none"));
        }
        if (Paths.windows()) {
            a.addAll(Arrays.asList("-chardev", "pipe,id=qmp,path=" + monitor, "-mon", "chardev=qmp,mode=control"));
        } else {
            a.addAll(Arrays.asList("-qmp", "unix:" + monitor + ",server=on,wait=off"));
        }
        return a;
    }

    static File virtioIso() {
        return new File(Paths.downloads(), Catalog.VIRTIO_WIN.file);
    }

    /**
     * QEMU の -drive の file= に書く場所。「,」は「,,」と書く決まり
     */
    private static String path(File f) {
        return f.getAbsolutePath().replace(",", ",,");
    }

    /** QMP の口の名前 (毎回ちがう、推測できない名前) */
    static String newMonitorName() {
        byte[] b = new byte[12];
        new SecureRandom().nextBytes(b);
        StringBuilder sb = new StringBuilder("brpc-");
        for (byte x : b) sb.append(String.format("%02x", x & 0xff));
        return sb.toString();
    }

    @Override
    public String toString() {
        return name;
    }
}
