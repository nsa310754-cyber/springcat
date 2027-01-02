/*
 * BionicRunnerPC.exe: Bionic Runner PC を開く小さなプログラム (Windows 用)。
 * 自分と同じフォルダの jre\bin\javaw.exe (同梱の Java) で BionicRunnerPC.jar を開く。
 * 同梱の Java が無ければ、PATH の javaw.exe を使う。どちらも無ければ、知らせを出して終わる。
 */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <wchar.h>

static void message(const wchar_t *text) {
    MessageBoxW(NULL, text, L"Bionic Runner PC", MB_OK | MB_ICONERROR);
}

static int start(const wchar_t *java, const wchar_t *jar, const wchar_t *dir) {
    wchar_t cmd[4096];
    /* 引用符で囲む (場所に空白があってもよいように) */
    if (_snwprintf(cmd, 4096, L"\"%ls\" -Dfile.encoding=UTF-8 -jar \"%ls\"", java, jar) < 0) return 0;
    cmd[4095] = 0;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessW(java[0] ? java : NULL, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) return 0;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}

int WINAPI wWinMain(HINSTANCE h, HINSTANCE prev, PWSTR args, int show) {
    (void) h;
    (void) prev;
    (void) args;
    (void) show;
    wchar_t self[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, self, MAX_PATH * 2);
    if (n == 0 || n >= MAX_PATH * 2) {
        message(L"自分の場所が分かりません。");
        return 1;
    }
    /* 自分のフォルダ */
    wchar_t *slash = wcsrchr(self, L'\\');
    if (!slash) return 1;
    *slash = 0;
    wchar_t jar[MAX_PATH * 2 + 64], java[MAX_PATH * 2 + 64];
    _snwprintf(jar, MAX_PATH * 2 + 64, L"%ls\\BionicRunnerPC.jar", self);
    jar[MAX_PATH * 2 + 63] = 0;
    if (GetFileAttributesW(jar) == INVALID_FILE_ATTRIBUTES) {
        message(L"BionicRunnerPC.jar が見つかりません。zip の中身をすべて同じフォルダに出してください。");
        return 1;
    }
    _snwprintf(java, MAX_PATH * 2 + 64, L"%ls\\jre\\bin\\javaw.exe", self);
    java[MAX_PATH * 2 + 63] = 0;
    if (GetFileAttributesW(java) != INVALID_FILE_ATTRIBUTES && start(java, jar, self)) return 0;
    /* PATH の javaw.exe (CreateProcessW の 1 つ目を NULL にすると、PATH から探す) */
    wchar_t found[MAX_PATH * 2];
    if (SearchPathW(NULL, L"javaw.exe", NULL, MAX_PATH * 2, found, NULL) > 0 && start(found, jar, self)) return 0;
    message(L"Java が見つかりません。zip の中の jre フォルダも、同じ場所に出してください。");
    return 1;
}
