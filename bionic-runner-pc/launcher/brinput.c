/*
 * brinput.exe: スマホから打った文字を、Windows に「キーを打った」として入れる小さなプログラム。
 * Bionic Runner PC の「スマホとつなぐ」(スマホでパソコンを操作する) が使う。
 * 標準入力から 1 行ずつ「U 16進 16進 …」(UTF-16 の文字) を読み、SendInput (KEYEVENTF_UNICODE) で入れる。
 * 日本語などの、キーボードに無い文字も入る。クリップボードは使わない。受け取った文字は、どこにも残さない。
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void key(WORD vk) {
    INPUT in[2];
    ZeroMemory(in, sizeof(in));
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = vk;
    in[1] = in[0];
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

static void unit(WORD u) {
    if (u == '\n' || u == '\r') {
        key(VK_RETURN);
        return;
    }
    if (u == '\t') {
        key(VK_TAB);
        return;
    }
    INPUT in[2];
    ZeroMemory(in, sizeof(in));
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wScan = u;
    in[0].ki.dwFlags = KEYEVENTF_UNICODE;
    in[1] = in[0];
    in[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

int main(void) {
    static char line[1 << 16];
    while (fgets(line, sizeof(line), stdin)) {
        if (line[0] != 'U') continue;
        char *p = line + 1;
        for (;;) {
            char *end;
            unsigned long v = strtoul(p, &end, 16);
            if (end == p) break;
            if (v <= 0xFFFF) unit((WORD) v);
            p = end;
        }
        SecureZeroMemory(line, sizeof(line));
    }
    return 0;
}
