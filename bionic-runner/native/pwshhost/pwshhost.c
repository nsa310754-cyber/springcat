/*
 * pwshhost: PowerShell (pwsh) を、アプリの glibc のローダ経由で起動するための小さな入口 (glibc 用)。
 *
 * PowerShell に付いている起動用の pwsh は、自分の場所を /proc/self/exe から調べる。ローダ
 * (ld-linux-aarch64.so.1 / libbrld.so) 経由で動かすと、そこがローダの場所になってしまい pwsh.dll が
 * 見つからない。そこで .NET の公式の起動の API (libhostfxr.so の hostfxr_main_startupinfo) を
 * 直接呼び、PowerShell の場所をはっきり渡す。
 *
 * 使い方: ローダ --library-path … pwshhost PowerShellのフォルダ [pwsh の引数…]
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int (*main_startupinfo_fn)(int argc, const char **argv, const char *host_path,
                                   const char *dotnet_root, const char *app_path);

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "使い方: pwshhost PowerShellのフォルダ [引数…]\n");
        return 2;
    }
    const char *dir = argv[1];
    size_t n = strlen(dir) + 32;
    char *fxr = malloc(n), *host = malloc(n), *app = malloc(n);
    if (!fxr || !host || !app) return 1;
    snprintf(fxr, n, "%s/libhostfxr.so", dir);
    snprintf(host, n, "%s/pwsh", dir);
    snprintf(app, n, "%s/pwsh.dll", dir);
    void *h = dlopen(fxr, RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        fprintf(stderr, "pwsh: %s を読み込めません: %s\n", fxr, dlerror());
        return 1;
    }
    main_startupinfo_fn f = (main_startupinfo_fn) dlsym(h, "hostfxr_main_startupinfo");
    if (!f) {
        fprintf(stderr, "pwsh: hostfxr_main_startupinfo が見つかりません\n");
        return 1;
    }
    /* .NET に渡す引数: 先頭は「起動したもの」(pwsh)、残りは pwsh への引数 */
    const char **a = malloc(sizeof(char *) * (size_t) argc);
    if (!a) return 1;
    a[0] = host;
    for (int i = 2; i < argc; i++) a[i - 1] = argv[i];
    a[argc - 1] = NULL;
    return f(argc - 1, a, host, dir, app);
}
