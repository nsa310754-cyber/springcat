/*
 * SPR64 のプログラムの入口 (_start)。sprvm がこれを呼ぶ:
 *   _start(argc, argv, envp)
 * (DT_INIT_ARRAY の関数は、sprvm が先に呼んでおく。DT_FINI_ARRAY は終了時に sprvm が呼ぶ)
 */
extern int main(int, char **, char **);
extern void exit(int);

void _start(int argc, char **argv, char **envp)
{
    exit(main(argc, argv, envp));
}
