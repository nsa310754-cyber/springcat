package site.springcat.bionicrunner.pc;

/** 仮想マシンの CPU の種類 */
enum Arch {
    X86_64("x86_64 (ふつうの PC と同じ)", "x86_64"),
    X86("x86 (32bit の PC)", "i386"),
    AARCH64("ARM64 (スマホ・Apple シリコン・Snapdragon の PC と同じ)", "aarch64"),
    RISCV64("RISC-V (64bit)", "riscv64"),
    PPC64LE("PowerPC (64bit・リトルエンディアン)", "ppc64"),
    S390X("IBM Z (s390x・メインフレーム)", "s390x");

    final String label;
    /** QEMU の qemu-system-○○ の ○○ */
    final String qemu;

    Arch(String label, String qemu) {
        this.label = label;
        this.qemu = qemu;
    }

    /** この PC (x86_64 の Windows) の CPU の仮想化 (WHPX) で速く動かせるか */
    boolean sameAsHost() {
        return this == X86_64 || this == X86;
    }

    @Override
    public String toString() {
        return label;
    }
}
