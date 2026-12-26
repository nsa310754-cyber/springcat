/*
 * brsocall: 共有ライブラリ (.so) を読み込んで、中の関数を 1 つ呼ぶ小さな道具。
 *   使い方: libbrsocall.so <ライブラリ> [関数の名前 [引数…]]
 *
 * 関数の名前を省くと、読み込むだけ (ライブラリの初期化の処理だけが動く)。
 * 関数は「int 関数(int argc, char **argv)」(main と同じ形) として呼び、戻った値を出す。
 * 引数を受け取らない関数を呼んでも、余分な引数は使われないだけなので問題ない。
 * それ以外の形の関数 (構造体を受け取るものなど) は、正しく動かないことがある。
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int (*entry_fn)(int, char **);

int main(int argc, char **argv)
{
    void *h;
    if (argc < 2) {
        fprintf(stderr, "使い方: %s <ライブラリ> [関数の名前 [引数…]]\n", argv[0]);
        return 2;
    }
    h = dlopen(argv[1], RTLD_NOW | RTLD_GLOBAL);
    if (!h) {
        fprintf(stderr, "読み込めません: %s\n", dlerror());
        return 3;
    }
    printf("読み込みました: %s\n", argv[1]);
    if (argc < 3) return 0;
    {
        entry_fn fn;
        int ret;
        dlerror();
        fn = (entry_fn)dlsym(h, argv[2]);
        if (!fn) {
            const char *e = dlerror();
            fprintf(stderr, "関数が見つかりません: %s (%s)\n", argv[2], e ? e : "?");
            return 4;
        }
        printf("呼び出します: %s(%d 個の引数)\n", argv[2], argc - 3);
        fflush(stdout);
        /* 呼ぶ関数には、関数の名前を 0 番目にした引数を渡す (main と同じ並び) */
        ret = fn(argc - 2, argv + 2);
        fflush(stdout);
        printf("\n戻った値: %d\n", ret);
        return 0;
    }
}
