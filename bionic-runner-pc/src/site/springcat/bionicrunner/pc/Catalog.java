package site.springcat.bionicrunner.pc;

/**
 * 取ってくるものの表。値はすべて、配布元の公式の照合の値と、実際に取ってきたものの SHA-256 が
 * 一致することを確かめてから写した (2026-12-27)。
 *
 *  - QEMU (Windows 用): QEMU の公式サイト (qemu.org の Windows のページ) が案内している
 *    Stefan Weil さんのビルド (qemu.weilnetz.de)。配布元の .sha512 と一致することを確かめ、SHA-256 を写した。
 *  - Alpine Linux: 各 CPU の公式の latest-releases.yaml (HTTPS) の値。aarch64 の値は Android 版の表とも同じ。
 *  - virtio-win (Windows 用のドライバ): Android 版 (WinVm.java) と同じもの。確かめ方は WinVm.java を参照。
 *  - adb (Android SDK Platform-Tools): Google の公式の一覧 (dl.google.com/android/repository/repository2-3.xml) の
 *    SHA-1 と大きさが一致することを確かめ、SHA-256 を写した (2026-12-29)。
 *
 * Windows の ISO はここに入れない。利用者が Microsoft の公式サイトから自分で取ってきて選ぶ。
 */
final class Catalog {

    private Catalog() {
    }

    static final Fetch.Item QEMU = new Fetch.Item("QEMU 11 (Windows 用、2026-12-18 版)",
            "qemu-w64-setup-20261218.exe", 199224856L,
            "43314f79211c787b33cbee2647fd7dadeb95d805643c34613279663177a1e64a",
            "https://qemu.weilnetz.de/w64/qemu-w64-setup-20261218.exe");

    static final Fetch.Item VIRTIO_WIN = new Fetch.Item("virtio-win 0.1.302 (Windows 用のドライバ)",
            "virtio-win-0.1.302.iso", 877373440L,
            "303f7ae40dad495d6ae474fdc571df58958a4dbc5c37a522d80f9a203867949d",
            "https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/archive-virtio/"
                    + "virtio-win-0.1.302-1/virtio-win-0.1.302.iso");

    /** adb (スマホとつなぐ)。Google の Android SDK Platform-Tools 37.0.4 (Windows 用) */
    static final Fetch.Item PLATFORM_TOOLS = new Fetch.Item("Android SDK Platform-Tools 37.0.4 (adb)",
            "platform-tools_r37.0.4-win.zip", 8186951L,
            "03970b47fa3fa4115287c1ed1a47226bbee4d7af467abf42b31ddcdbac02722a",
            "https://dl.google.com/android/repository/platform-tools_r37.0.4-win.zip");

    /** Linux の ISO。arch は Arch の名前 */
    static final class LinuxIso {
        final Arch arch;
        final String label;
        final Fetch.Item item;

        LinuxIso(Arch arch, String label, Fetch.Item item) {
            this.arch = arch;
            this.label = label;
            this.item = item;
        }

        @Override
        public String toString() {
            return label;
        }
    }

    private static LinuxIso alpine(Arch a, String alpineArch, String flavor, long size, String sha) {
        String f = "alpine-" + flavor + "-3.24.4-" + alpineArch + ".iso";
        return new LinuxIso(a, "Alpine Linux 3.24.4 (" + flavor + "・文字だけ)",
                new Fetch.Item("Alpine Linux 3.24.4 " + flavor + " (" + alpineArch + ")", f, size, sha,
                        "https://dl-cdn.alpinelinux.org/alpine/v3.24/releases/" + alpineArch + "/" + f));
    }

    static final LinuxIso[] LINUX = {
            alpine(Arch.X86_64, "x86_64", "virt", 70254592L,
                    "157d353f8e54252cad2d9812a0d56bb7fa2231fc154a110e1d180d7480ef8b4f"),
            alpine(Arch.X86_64, "x86_64", "standard", 370147328L,
                    "92e3e4e4c6b8e265a889278de2a633c0f1456ca52820952666ecb395c3d23582"),
            alpine(Arch.X86, "x86", "virt", 51380224L,
                    "cccf118b601128c81007b98260b9778be077c586c1fd12e04023cb975cc7f4a1"),
            alpine(Arch.X86, "x86", "standard", 290455552L,
                    "426bf774f9b311e2c86839fdc482242a74be841d6f70c55f87ea86af998488b2"),
            alpine(Arch.AARCH64, "aarch64", "virt", 93464576L,
                    "cf88d8ba67389d20d9ed307366b52e487c15d7d3ee3233b62b95f709daa1d430"),
            alpine(Arch.AARCH64, "aarch64", "standard", 394668032L,
                    "c0e2e9a8cb2f4848c5dc56ba26f58fbe4fdabdd35780b25a6c36f217ef67359f"),
            alpine(Arch.RISCV64, "riscv64", "standard", 58312704L,
                    "0975261d6bbedd200e256b66edb9eeb9e2db5547ff5b51087e3e00aebbb802d5"),
            alpine(Arch.PPC64LE, "ppc64le", "standard", 254189568L,
                    "f332c1367e9304f55b1c027c39b576d803d1a5ee13ad668bc03150b37a28f20d"),
            alpine(Arch.S390X, "s390x", "standard", 92260352L,
                    "27dc93c8025802035cf755aaf3c4950b31b1ca22ea412a0c840a46d7b78eed3c"),
    };
}
