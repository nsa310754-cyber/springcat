/*
 * pwshwin: Wine の中の powershell.exe / pwsh.exe (Windows 用・x86_64)。
 *
 * Windows 版の PowerShell を Wine の中で動かすのではなく、この端末に入れた PowerShell (Linux 版) を
 * Wine の外で動かして、その結果を返す。Wine に付いている __wine_unix_spawnvp (Wine の外のプログラムを
 * 起動する仕組み。winebrowser などが使う) を使う。
 *
 * - 引数の C:\… などの Windows の場所は、Wine の外の場所 (/root/Windows/… など) に直して渡す
 * - 今いるフォルダも直して渡す
 * - PowerShell の場所は環境変数 BR_PWSH (Wine の起動スクリプトが入れる)
 * - 終了コードは、起動スクリプトが一時ファイルに書いたものを読む
 * - 表示は Wine の外へ直接出る (Windows のプログラムがパイプで受け取ることはできない)
 */
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef LONG (WINAPI *spawnvp_fn)(char *const argv[], int wait);
typedef char *(CDECL *unix_name_fn)(LPCWSTR dos);

static char *utf8(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = malloc(n > 0 ? (size_t) n : 1);
    if (!s) exit(1);
    if (n <= 0) s[0] = 0;
    else WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    return s;
}

static unix_name_fn unix_name;

/* Windows の場所を Wine の外の場所に (直せなければ NULL) */
static char *to_unix(const wchar_t *dos) {
    if (!unix_name) return NULL;
    char *u = unix_name(dos);
    if (!u) return NULL;
    char *r = _strdup(u);
    HeapFree(GetProcessHeap(), 0, u);
    return r;
}

static int is_dos_path(const wchar_t *a) {
    return ((a[0] >= L'A' && a[0] <= L'Z') || (a[0] >= L'a' && a[0] <= L'z')) && a[1] == L':'
           && (a[2] == L'\\' || a[2] == L'/' || a[2] == 0);
}

int wmain(void) {
    int argc;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    spawnvp_fn spawn = ntdll ? (spawnvp_fn) GetProcAddress(ntdll, "__wine_unix_spawnvp") : NULL;
    unix_name = (unix_name_fn) GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "wine_get_unix_file_name");
    if (!spawn || !argv) {
        fprintf(stderr, "powershell: Wine の外の PowerShell を起動できません (Wine の中でだけ使えます)\n");
        return 1;
    }
    wchar_t ps[4096];
    DWORD n = GetEnvironmentVariableW(L"BR_PWSH", ps, 4096);
    if (n == 0 || n >= 4096) {
        fprintf(stderr, "powershell: PowerShell が入っていません。Bionic Runner の「追加機能」から入れてください\n");
        return 1;
    }
    char *script = to_unix(ps); /* BR_PWSH は Wine の外の場所のまま入っている (/data/… など) */
    if (!script || ps[0] == L'/') script = utf8(ps);

    wchar_t cwd[4096];
    char *ucwd = NULL;
    if (GetCurrentDirectoryW(4096, cwd)) ucwd = to_unix(cwd);

    /* 終了コードを受け取る一時ファイル */
    wchar_t tmp[MAX_PATH], st[MAX_PATH];
    char *ust = NULL;
    if (GetTempPathW(MAX_PATH, tmp) && GetTempFileNameW(tmp, L"bps", 0, st)) ust = to_unix(st);

    char **a = calloc((size_t) argc + 8, sizeof(char *));
    if (!a) return 1;
    int k = 0;
    a[k++] = "/system/bin/sh";
    a[k++] = script;
    a[k++] = "--br-wine";
    a[k++] = ucwd ? ucwd : "";
    a[k++] = ust ? ust : "";
    for (int i = 1; i < argc; i++) {
        char *u = is_dos_path(argv[i]) ? to_unix(argv[i]) : NULL;
        a[k++] = u ? u : utf8(argv[i]);
    }
    a[k] = NULL;
    fflush(stdout);
    fflush(stderr);
    LONG r = spawn(a, 1);
    if (r != 0 && !ust) return 1;
    int code = r == 0 ? 0 : 1;
    if (ust) {
        FILE *f = _wfopen(st, L"rb");
        if (f) {
            int c;
            if (fscanf(f, "%d", &c) == 1) code = c;
            else if (r != 0) code = 1;
            fclose(f);
        } else if (r != 0) {
            fprintf(stderr, "powershell: 起動できませんでした\n");
        }
        DeleteFileW(st);
    }
    return code;
}
