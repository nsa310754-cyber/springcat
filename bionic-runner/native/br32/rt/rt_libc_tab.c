/*
 * br32: libc などの橋渡しの表。
 * 型の文字列: 1 文字目が戻り値、あとが引数。
 *   v = なし、i = int、u = unsigned、p = 番地 (ゲストのまま)、z = size_t、L = long (32bit、符号つき)
 *   l = 64bit の整数、f = float、d = double、h = ホストの物の札、F = FILE*、P = 番地を書き戻す場所 (char ** など)
 *   M = mbstate_t*、S (戻り値) = ホストの文字列を写す
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "rt.h"

#define F(n, s) {#n, s, NULL, NULL}
#define A(n, s, f) {#n, s, (void *) (f), NULL}
#define X(n, h) {#n, NULL, NULL, h}
#define XD(n, h, dv) {#n, (const char *) (dv), NULL, h}

/* 特別な橋渡し (rt_libc.c・rt_stdio.c・rt_sync.c・rt_jni.c) */
#define T(name) void name(cpu_t *, void *);
T(th_malloc) T(th_free) T(th_calloc) T(th_realloc) T(th_memalign) T(th_valloc) T(th_posix_memalign) T(th_usable)
T(th_strdup) T(th_strndup) T(th_new) T(th_new_nothrow) T(th_mmap) T(th_mremap) T(th_errno) T(th_stack_chk_fail)
T(th_assert2) T(th_assert) T(th_abort) T(th_getauxval) T(th_uname) T(th_time) T(th_gettimeofday) T(th_settimeofday)
T(th_clock_gettime) T(th_clock_getres) T(th_nanosleep) T(th_clock_nanosleep) T(th_localtime_r) T(th_localtime)
T(th_mktime) T(th_strftime) T(th_strptime) T(th_asctime) T(th_ctime) T(th_difftime) T(th_select) T(th_stat) T(th_fstat)
T(th_fstatat) T(th_statvfs) T(th_opendir) T(th_readdir) T(th_readdir_r) T(th_closedir) T(th_dirfd) T(th_rewinddir)
T(th_getenv) T(th_strerror) T(th_strsignal) T(th_setlocale) T(th_gai_strerror) T(th_realpath) T(th_getcwd) T(th_strtod)
T(th_strtol) T(th_qsort) T(th_bsearch) T(th_atexit) T(th_signal) T(th_sigaction) T(th_sigemptyset) T(th_sigfillset)
T(th_sigaddset) T(th_sigdelset) T(th_sigismember) T(th_sigprocmask) T(th_setjmp) T(th_longjmp) T(th_writev)
T(th_getrlimit) T(th_setrlimit) T(th_getaddrinfo) T(th_freeaddrinfo) T(th_inet_ntoa) T(th_attr_init)
T(th_attr_setdetach) T(th_attr_getdetach) T(th_attr_setstacksize) T(th_attr_getstacksize) T(th_attr_setguard)
T(th_attr_getguard) T(th_attr_setstack) T(th_attr_getstack) T(th_attr_setpolicy) T(th_attr_getpolicy)
T(th_attr_setparam) T(th_attr_getparam) T(th_attr_getscope) T(th_pthread_create) T(th_pthread_self) T(th_pthread_join)
T(th_pthread_getattr_np) T(th_key_create) T(th_dlopen) T(th_dlsym) T(th_dlclose) T(th_dlerror) T(th_dladdr)
T(th_find_exidx) T(th_dl_iterate_phdr) T(th_aeabi_memcpy) T(th_aeabi_memmove) T(th_aeabi_memset) T(th_aeabi_memclr)
T(th_aeabi_idiv) T(th_aeabi_uidiv) T(th_aeabi_ldivmod) T(th_aeabi_uldivmod) T(th_fd_set_chk) T(th_syscall)
T(th_printf) T(th_vprintf) T(th_fprintf) T(th_vfprintf) T(th_dprintf) T(th_sprintf) T(th_vsprintf) T(th_snprintf)
T(th_vsnprintf) T(th_snprintf_chk) T(th_vsnprintf_chk) T(th_sprintf_chk) T(th_vsprintf_chk) T(th_asprintf)
T(th_vasprintf) T(th_log_print) T(th_log_vprint) T(th_log_write) T(th_log_assert) T(th_sscanf) T(th_vsscanf)
T(th_fscanf) T(th_scanf) T(th_fclose) T(th_pclose) T(th_getline) T(th_mutex_init) T(th_mutex_destroy) T(th_mutex_lock)
T(th_mutex_unlock) T(th_mutex_trylock) T(th_mutex_timedlock) T(th_attr4_init) T(th_attr4_set) T(th_attr4_get) T(th_ok0)
T(th_cond_init) T(th_cond_destroy) T(th_cond_signal) T(th_cond_broadcast) T(th_cond_wait) T(th_cond_timedwait)
T(th_cond_timedwait_rel) T(th_rw_init) T(th_rw_destroy) T(th_rw_rdlock) T(th_rw_wrlock) T(th_rw_tryrdlock)
T(th_rw_trywrlock) T(th_rw_unlock) T(th_sem_init) T(th_sem_destroy) T(th_sem_wait) T(th_sem_trywait) T(th_sem_post)
T(th_sem_timedwait) T(th_sem_getvalue) T(th_once) T(th_guard_acquire) T(th_guard_release) T(th_guard_abort)
T(th_anw_from_surface) T(th_asset_mgr_from_java) T(th_asset_get_buffer) T(th_asset_close) T(th_egl_get_proc)
T(th_bitmap_get_info) T(th_bitmap_lock) T(th_bitmap_unlock) T(th_anw_lock) T(th_anw_unlock_post)
#undef T

static const int ONE = 1, TWO = 2, THREE = 3;

const tdef_t g_libc_defs[] = {
    /* メモリ */
    X(malloc, th_malloc), X(free, th_free), X(calloc, th_calloc), X(realloc, th_realloc), X(memalign, th_memalign),
    X(valloc, th_valloc), X(pvalloc, th_valloc), X(posix_memalign, th_posix_memalign), X(aligned_alloc, th_memalign),
    X(malloc_usable_size, th_usable), X(strdup, th_strdup), X(__strdup, th_strdup), X(strndup, th_strndup),
    X(_Znwj, th_new), X(_Znaj, th_new), X(_ZnwjRKSt9nothrow_t, th_new_nothrow), X(_ZnajRKSt9nothrow_t, th_new_nothrow),
    X(_ZdlPv, th_free), X(_ZdaPv, th_free), X(_ZdlPvRKSt9nothrow_t, th_free), X(_ZdaPvRKSt9nothrow_t, th_free),
    X(_ZdlPvj, th_free), X(_ZdaPvj, th_free),
    X(mmap, th_mmap), XD(mmap64, th_mmap, &ONE), X(mremap, th_mremap), F(munmap, "ipz"), F(mprotect, "ipzi"),
    F(madvise, "ipzi"), F(msync, "ipzi"), F(mlock, "ipz"), F(munlock, "ipz"),
    F(memcpy, "pppz"), F(memmove, "pppz"), F(memset, "ppiz"), F(memcmp, "ippz"), F(memchr, "ppiz"), F(memrchr, "ppiz"),
    F(memmem, "ppzpz"), F(bzero, "vpz"), F(bcopy, "vppz"), F(bcmp, "ippz"),
    /* 文字列 */
    F(strlen, "zp"), F(strnlen, "zpz"), F(strcpy, "ppp"), F(strncpy, "pppz"), F(strcat, "ppp"), F(strncat, "pppz"),
    F(strcmp, "ipp"), F(strncmp, "ippz"), F(strcasecmp, "ipp"), F(strncasecmp, "ippz"), F(strchr, "ppi"),
    F(strrchr, "ppi"), F(strstr, "ppp"), F(strcasestr, "ppp"), F(strpbrk, "ppp"), F(strspn, "zpp"), F(strcspn, "zpp"),
    F(strtok_r, "pppP"), F(strsep, "PPp"), F(strlcpy, "zppz"), F(strlcat, "zppz"), F(strcoll, "ipp"), F(strxfrm, "zppz"),
    F(stpcpy, "ppp"), F(stpncpy, "pppz"), F(strerror_r, "iipz"), F(__gnu_strerror_r, "pipz"), F(strchrnul, "ppi"),
    F(index, "ppi"), F(rindex, "ppi"), F(basename, "Sp"), F(__gnu_basename, "pp"), F(dirname, "Sp"),
    X(getenv, th_getenv), X(strerror, th_strerror), X(strsignal, th_strsignal), X(setlocale, th_setlocale),
    X(gai_strerror, th_gai_strerror),
    F(setenv, "ippi"), F(unsetenv, "ip"), F(putenv, "ip"), F(clearenv, "i"),
    F(atoi, "ip"), F(atol, "Lp"), F(atoll, "lp"), F(atof, "dp"),
    X(strtod, th_strtod), XD(strtof, th_strtod, &ONE), X(strtold, th_strtod), X(strtod_l, th_strtod),
    XD(strtof_l, th_strtod, &ONE), X(strtold_l, th_strtod),
    X(strtol, th_strtol), XD(strtoul, th_strtol, &ONE), XD(strtoll, th_strtol, &TWO), XD(strtoull, th_strtol, &THREE),
    XD(strtoimax, th_strtol, &TWO), XD(strtoumax, th_strtol, &THREE), XD(strtoq, th_strtol, &TWO), XD(strtouq, th_strtol, &THREE),
    XD(strtoll_l, th_strtol, &TWO), XD(strtoull_l, th_strtol, &THREE),
    F(abs, "ii"), F(labs, "LL"), F(llabs, "ll"), F(rand, "i"), F(srand, "vu"), F(random, "L"), F(srandom, "vu"),
    F(rand_r, "ip"), F(lrand48, "L"), F(srand48, "vL"), F(drand48, "d"), F(mrand48, "L"), F(arc4random, "u"),
    F(arc4random_uniform, "uu"), F(arc4random_buf, "vpz"), F(getrandom, "ipzu"),
    X(qsort, th_qsort), X(bsearch, th_bsearch),
    /* ctype・wchar */
    F(isalnum, "ii"), F(isalpha, "ii"), F(isblank, "ii"), F(iscntrl, "ii"), F(isdigit, "ii"), F(isgraph, "ii"),
    F(islower, "ii"), F(isprint, "ii"), F(ispunct, "ii"), F(isspace, "ii"), F(isupper, "ii"), F(isxdigit, "ii"),
    F(isascii, "ii"), F(tolower, "ii"), F(toupper, "ii"), F(iswalnum, "ii"), F(iswalpha, "ii"), F(iswspace, "ii"),
    F(iswdigit, "ii"), F(iswupper, "ii"), F(iswlower, "ii"), F(iswpunct, "ii"), F(iswprint, "ii"), F(iswxdigit, "ii"),
    F(iswcntrl, "ii"), F(iswgraph, "ii"), F(iswblank, "ii"), F(towlower, "ii"), F(towupper, "ii"), F(wcwidth, "ii"),
    F(isalnum_l, "iih"), F(isalpha_l, "iih"), F(isdigit_l, "iih"), F(isspace_l, "iih"), F(isupper_l, "iih"),
    F(islower_l, "iih"), F(isxdigit_l, "iih"), F(isprint_l, "iih"), F(ispunct_l, "iih"), F(iscntrl_l, "iih"),
    F(isgraph_l, "iih"), F(isblank_l, "iih"), F(tolower_l, "iih"), F(toupper_l, "iih"), F(iswalpha_l, "iih"),
    F(iswspace_l, "iih"), F(iswdigit_l, "iih"), F(iswupper_l, "iih"), F(iswlower_l, "iih"), F(iswpunct_l, "iih"),
    F(iswprint_l, "iih"), F(iswxdigit_l, "iih"), F(iswcntrl_l, "iih"), F(iswblank_l, "iih"), F(iswalnum_l, "iih"),
    F(towlower_l, "iih"), F(towupper_l, "iih"), F(iswctype_l, "iiuh"), F(wctype_l, "uph"), F(iswctype, "iiu"),
    F(wctype, "up"), F(strcoll_l, "ipph"), F(strxfrm_l, "zppzh"), F(wcscoll_l, "ipph"), F(wcsxfrm_l, "zppzh"),
    F(newlocale, "hiph"), F(freelocale, "vh"), F(uselocale, "hh"), F(duplocale, "hh"),
    F(__ctype_get_mb_cur_max, "z"), F(btowc, "ii"), F(wctob, "ii"), F(mbtowc, "ippz"), F(wctomb, "ipi"),
    F(mbrtowc, "zppzM"), F(wcrtomb, "zpiM"), F(mbrlen, "zpzM"), F(mbsinit, "iM"), F(mbstowcs, "zppz"),
    F(wcstombs, "zppz"), F(mblen, "ipz"), F(mbsrtowcs, "zpPzM"), F(wcsrtombs, "zpPzM"), F(mbsnrtowcs, "zpPzzM"),
    F(wcsnrtombs, "zpPzzM"),
    F(wcslen, "zp"), F(wcscpy, "ppp"), F(wcsncpy, "pppz"), F(wcscmp, "ipp"), F(wcsncmp, "ippz"), F(wcschr, "ppi"),
    F(wcsrchr, "ppi"), F(wcscat, "ppp"), F(wcsstr, "ppp"), F(wcscoll, "ipp"), F(wcsxfrm, "zppz"), F(wmemcpy, "pppz"),
    F(wmemmove, "pppz"), F(wmemset, "ppiz"), F(wmemcmp, "ippz"), F(wmemchr, "ppiz"), F(wcsnlen, "zpz"),
    F(wcspbrk, "ppp"), F(wcsspn, "zpp"), F(wcscspn, "zpp"), F(wcstol, "LpPi"), F(wcstoul, "LpPi"), F(wcstoll, "lpPi"),
    F(wcstoull, "lpPi"), F(wcstod, "dpP"), F(wcstof, "fpP"), A(wcstold, "dpP", wcstod),
    /* 数学 (long double は 32bit の ARM では double) */
    F(sin, "dd"), F(cos, "dd"), F(tan, "dd"), F(asin, "dd"), F(acos, "dd"), F(atan, "dd"), F(atan2, "ddd"),
    F(sinh, "dd"), F(cosh, "dd"), F(tanh, "dd"), F(asinh, "dd"), F(acosh, "dd"), F(atanh, "dd"), F(exp, "dd"),
    F(exp2, "dd"), F(expm1, "dd"), F(log, "dd"), F(log2, "dd"), F(log10, "dd"), F(log1p, "dd"), F(logb, "dd"),
    F(pow, "ddd"), F(sqrt, "dd"), F(cbrt, "dd"), F(hypot, "ddd"), F(fabs, "dd"), F(floor, "dd"), F(ceil, "dd"),
    F(round, "dd"), F(trunc, "dd"), F(rint, "dd"), F(nearbyint, "dd"), F(fmod, "ddd"), F(remainder, "ddd"),
    F(fmin, "ddd"), F(fmax, "ddd"), F(fdim, "ddd"), F(fma, "dddd"), F(copysign, "ddd"), F(nextafter, "ddd"),
    F(erf, "dd"), F(erfc, "dd"), F(tgamma, "dd"), F(lgamma, "dd"), F(frexp, "ddp"), F(ldexp, "ddi"), F(scalbn, "ddi"),
    F(scalbln, "ddL"), F(modf, "ddp"), F(ilogb, "id"), F(lround, "Ld"), F(llround, "ld"), F(lrint, "Ld"),
    F(llrint, "ld"), F(nan, "dp"), F(remquo, "dddp"), F(sincos, "vdpp"), F(j0, "dd"), F(j1, "dd"), F(y0, "dd"),
    F(y1, "dd"), F(jn, "did"), F(yn, "did"), F(lgamma_r, "ddp"), F(significand, "dd"), F(drem, "ddd"),
    F(finite, "id"), F(__isfinite, "id"), F(__isinf, "id"), F(__isnan, "id"), F(isinf, "id"), F(isnan, "id"),
    F(__fpclassifyd, "id"), F(__signbit, "id"), F(gamma, "dd"),
    F(sinf, "ff"), F(cosf, "ff"), F(tanf, "ff"), F(asinf, "ff"), F(acosf, "ff"), F(atanf, "ff"), F(atan2f, "fff"),
    F(sinhf, "ff"), F(coshf, "ff"), F(tanhf, "ff"), F(asinhf, "ff"), F(acoshf, "ff"), F(atanhf, "ff"), F(expf, "ff"),
    F(exp2f, "ff"), F(expm1f, "ff"), F(logf, "ff"), F(log2f, "ff"), F(log10f, "ff"), F(log1pf, "ff"), F(logbf, "ff"),
    F(powf, "fff"), F(sqrtf, "ff"), F(cbrtf, "ff"), F(hypotf, "fff"), F(fabsf, "ff"), F(floorf, "ff"), F(ceilf, "ff"),
    F(roundf, "ff"), F(truncf, "ff"), F(rintf, "ff"), F(nearbyintf, "ff"), F(fmodf, "fff"), F(remainderf, "fff"),
    F(fminf, "fff"), F(fmaxf, "fff"), F(fdimf, "fff"), F(fmaf, "ffff"), F(copysignf, "fff"), F(nextafterf, "fff"),
    F(erff, "ff"), F(erfcf, "ff"), F(tgammaf, "ff"), F(lgammaf, "ff"), F(frexpf, "ffp"), F(ldexpf, "ffi"),
    F(scalbnf, "ffi"), F(modff, "ffp"), F(ilogbf, "if"), F(lroundf, "Lf"), F(llroundf, "lf"), F(lrintf, "Lf"),
    F(llrintf, "lf"), F(nanf, "fp"), F(remquof, "fffp"), F(sincosf, "vfpp"), F(__isfinitef, "if"), F(__isinff, "if"),
    F(__isnanf, "if"), F(isinff, "if"), F(isnanf, "if"), F(finitef, "if"), F(__fpclassifyf, "if"), F(__signbitf, "if"),
    F(significandf, "ff"), F(dremf, "fff"),
    A(sinl, "dd", sin), A(cosl, "dd", cos), A(tanl, "dd", tan), A(asinl, "dd", asin), A(acosl, "dd", acos),
    A(atanl, "dd", atan), A(atan2l, "ddd", atan2), A(sinhl, "dd", sinh), A(coshl, "dd", cosh), A(tanhl, "dd", tanh),
    A(expl, "dd", exp), A(exp2l, "dd", exp2), A(expm1l, "dd", expm1), A(logl, "dd", log), A(log2l, "dd", log2),
    A(log10l, "dd", log10), A(log1pl, "dd", log1p), A(powl, "ddd", pow), A(sqrtl, "dd", sqrt), A(cbrtl, "dd", cbrt),
    A(hypotl, "ddd", hypot), A(fabsl, "dd", fabs), A(floorl, "dd", floor), A(ceill, "dd", ceil), A(roundl, "dd", round),
    A(truncl, "dd", trunc), A(rintl, "dd", rint), A(fmodl, "ddd", fmod), A(fminl, "ddd", fmin), A(fmaxl, "ddd", fmax),
    A(fmal, "dddd", fma), A(copysignl, "ddd", copysign), A(frexpl, "ddp", frexp), A(ldexpl, "ddi", ldexp),
    A(scalbnl, "ddi", scalbn), A(modfl, "ddp", modf), A(lroundl, "Ld", lround), A(llroundl, "ld", llround),
    A(lrintl, "Ld", lrint), A(llrintl, "ld", llrint), A(nanl, "dp", nan), A(nearbyintl, "dd", nearbyint),
    A(remainderl, "ddd", remainder), A(nextafterl, "ddd", nextafter), A(logbl, "dd", logb), A(ilogbl, "id", ilogb),
    A(erfl, "dd", erf), A(erfcl, "dd", erfc), A(tgammal, "dd", tgamma), A(lgammal, "dd", lgamma),
    A(asinhl, "dd", asinh), A(acoshl, "dd", acosh), A(atanhl, "dd", atanh), A(fdiml, "ddd", fdim),
    A(remquol, "dddp", remquo), A(nexttoward, "ddd", nextafter), A(nexttowardf, "ffd", nextafterf),
    /* 入出力 (fd) */
    F(open, "ipiu"), F(open64, "ipiu"), F(__open_2, "ipi"), F(openat, "iipiu"), F(openat64, "iipiu"),
    F(__openat_2, "iipi"), F(creat, "ipu"), F(close, "ii"), F(read, "iipz"), F(write, "iipz"), F(__read_chk, "iipzz"),
    F(pread, "iipzL"), F(pwrite, "iipzL"), F(pread64, "iipzl"), F(pwrite64, "iipzl"), F(lseek, "LiLi"),
    F(lseek64, "lili"), F(dup, "ii"), F(dup2, "iii"), F(dup3, "iiii"), F(pipe, "ip"), F(pipe2, "ipi"),
    F(fcntl, "iiiu"), F(ioctl, "iiuu"), F(fsync, "ii"), F(fdatasync, "ii"), F(ftruncate, "iiL"),
    F(ftruncate64, "iil"), F(truncate, "ipL"), F(truncate64, "ipl"), F(access, "ipi"), F(faccessat, "iipii"),
    F(unlink, "ip"), F(unlinkat, "iipi"), F(rmdir, "ip"), F(mkdir, "ipu"), F(mkdirat, "iipu"), F(rename, "ipp"),
    F(renameat, "iipip"), F(link, "ipp"), F(symlink, "ipp"), F(readlink, "ippz"), F(readlinkat, "iippz"),
    F(chmod, "ipu"), F(fchmod, "iiu"), F(fchmodat, "iipui"), F(chown, "ipuu"), F(fchown, "iiuu"), F(lchown, "ipuu"),
    F(chdir, "ip"), F(fchdir, "ii"), F(umask, "uu"), F(isatty, "ii"), F(ttyname, "Si"), F(remove, "ip"),
    F(mkstemp, "ip"), F(mkstemps, "ipi"), F(mkdtemp, "pp"), F(mktemp, "pp"), F(tmpnam, "Sp"), F(flock, "iii"),
    F(poll, "ipui"), F(__poll_chk, "ipuiz"), F(ppoll, "ipupp"), F(sendfile, "iiipz"), F(utimensat, "iippi"),
    F(futimens, "iip"), F(posix_fadvise, "iiLLi"), F(fallocate, "iiiLL"), F(sync, "v"), F(syncfs, "ii"),
    F(epoll_create, "ii"), F(epoll_create1, "ii"), F(epoll_ctl, "iiiip"), F(epoll_wait, "iipii"),
    F(epoll_pwait, "iipiip"), F(eventfd, "iui"), F(eventfd_read, "iip"), F(eventfd_write, "iil"),
    F(inotify_init, "i"), F(inotify_init1, "ii"), F(inotify_add_watch, "iipu"), F(inotify_rm_watch, "iii"),
    F(memfd_create, "ipu"), F(timerfd_create, "iii"),
    X(stat, th_stat), X(stat64, th_stat), XD(lstat, th_stat, &ONE), XD(lstat64, th_stat, &ONE), X(fstat, th_fstat),
    X(fstat64, th_fstat), X(fstatat, th_fstatat), X(fstatat64, th_fstatat), X(statvfs, th_statvfs),
    XD(fstatvfs, th_statvfs, &ONE), X(statvfs64, th_statvfs), XD(fstatvfs64, th_statvfs, &ONE),
    X(writev, th_writev), XD(readv, th_writev, &ONE),
    X(opendir, th_opendir), XD(fdopendir, th_opendir, &ONE), X(readdir, th_readdir), X(readdir64, th_readdir),
    X(readdir_r, th_readdir_r), X(closedir, th_closedir), X(dirfd, th_dirfd), X(rewinddir, th_rewinddir),
    X(realpath, th_realpath), X(getcwd, th_getcwd), X(__getcwd_chk, th_getcwd), X(select, th_select),
    /* stdio */
    X(printf, th_printf), X(vprintf, th_vprintf), X(fprintf, th_fprintf), X(vfprintf, th_vfprintf),
    X(dprintf, th_dprintf), X(sprintf, th_sprintf), X(vsprintf, th_vsprintf), X(snprintf, th_snprintf),
    X(vsnprintf, th_vsnprintf), X(__snprintf_chk, th_snprintf_chk), X(__vsnprintf_chk, th_vsnprintf_chk),
    X(__sprintf_chk, th_sprintf_chk), X(__vsprintf_chk, th_vsprintf_chk), X(asprintf, th_asprintf),
    X(vasprintf, th_vasprintf), X(sscanf, th_sscanf), X(vsscanf, th_vsscanf), X(fscanf, th_fscanf), X(scanf, th_scanf),
    F(fopen, "Fpp"), F(fopen64, "Fpp"), F(fdopen, "Fip"), F(freopen, "FppF"), F(popen, "Fpp"), F(tmpfile, "F"),
    F(fmemopen, "Fpzp"), X(fclose, th_fclose), X(pclose, th_pclose), F(fread, "zpzzF"), F(fwrite, "zpzzF"),
    F(fgets, "ppiF"), F(__fgets_chk, "ppiFz"), F(fputs, "ipF"), F(fputc, "iiF"), F(putc, "iiF"), F(getc, "iF"),
    F(fgetc, "iF"), F(ungetc, "iiF"), F(fflush, "iF"), F(fseek, "iFLi"), F(ftell, "LF"), F(fseeko, "iFLi"),
    F(ftello, "LF"), F(fseeko64, "iFli"), F(ftello64, "lF"), F(rewind, "vF"), F(feof, "iF"), F(ferror, "iF"),
    F(clearerr, "vF"), F(fileno, "iF"), F(setvbuf, "iFpiz"), F(setbuf, "vFp"), F(setbuffer, "vFpi"),
    F(setlinebuf, "iF"), F(flockfile, "vF"), F(funlockfile, "vF"), F(ftrylockfile, "iF"), F(getc_unlocked, "iF"),
    F(putc_unlocked, "iiF"), F(fgetwc, "iF"), F(fputwc, "iiF"), F(getwc, "iF"), F(putwc, "iiF"), F(ungetwc, "iiF"),
    F(fwide, "iFi"), F(fputws, "ipF"), F(fgetws, "ppiF"), F(puts, "ip"), F(putchar, "ii"), F(getchar, "i"),
    F(perror, "vp"), X(getline, th_getline), XD(getdelim, th_getline, &ONE),
    /* 時間 */
    X(time, th_time), X(gettimeofday, th_gettimeofday), X(settimeofday, th_settimeofday),
    X(clock_gettime, th_clock_gettime), X(clock_getres, th_clock_getres), X(nanosleep, th_nanosleep),
    X(clock_nanosleep, th_clock_nanosleep), X(localtime_r, th_localtime_r), XD(gmtime_r, th_localtime_r, &ONE),
    X(localtime, th_localtime), XD(gmtime, th_localtime, &ONE), X(mktime, th_mktime), XD(timegm, th_mktime, &ONE),
    XD(timegm64, th_mktime, &ONE), X(mktime64, th_mktime), X(strftime, th_strftime), X(strptime, th_strptime),
    X(asctime, th_asctime), X(ctime, th_ctime), X(difftime, th_difftime), F(clock, "L"), F(sleep, "uu"),
    F(usleep, "iu"), F(tzset, "v"), F(clock_getcpuclockid, "iip"), F(pthread_getcpuclockid, "ihp"),
    /* プロセス・スレッド */
    F(getpid, "i"), F(getppid, "i"), F(gettid, "i"), F(getuid, "u"), F(geteuid, "u"), F(getgid, "u"), F(getegid, "u"),
    F(getpgrp, "i"), F(setsid, "i"), F(getpgid, "ii"), F(setpgid, "iii"), F(kill, "iii"), F(raise, "ii"),
    F(tgkill, "iiii"), F(alarm, "uu"), F(pause, "i"), F(sysconf, "Li"), F(getpagesize, "i"), F(get_nprocs, "i"),
    F(get_nprocs_conf, "i"), F(gethostname, "ipz"), F(getpriority, "iiu"), F(setpriority, "iiui"), F(nice, "ii"),
    F(prctl, "iiuuuu"), F(sched_yield, "i"), F(sched_getcpu, "i"), F(sched_get_priority_max, "ii"),
    F(sched_get_priority_min, "ii"), F(sched_setscheduler, "iiip"), F(sched_getscheduler, "ii"),
    F(sched_setparam, "iip"), F(sched_getparam, "iip"), F(sched_setaffinity, "iizp"), F(sched_getaffinity, "iizp"),
    F(exit, "vi"), F(_exit, "vi"), F(_Exit, "vi"), X(abort, th_abort), F(system, "ip"), F(waitpid, "iipi"),
    F(wait, "ip"), F(execv, "ipp"), F(execvp, "ipp"),
    F(fork, "i"), F(vfork, "i"),
    X(getauxval, th_getauxval), X(__getauxval, th_getauxval), X(uname, th_uname), X(syscall, th_syscall),
    X(getrlimit, th_getrlimit), X(setrlimit, th_setrlimit), X(__errno, th_errno), X(__stack_chk_fail, th_stack_chk_fail),
    X(__assert2, th_assert2), X(__assert, th_assert), X(atexit, th_atexit), X(__cxa_atexit, th_atexit),
    X(__cxa_finalize, th_ok0), X(__aeabi_atexit, th_atexit), X(__cxa_thread_atexit_impl, th_atexit),
    X(__register_atfork, th_ok0), X(pthread_atfork, th_ok0),
    X(signal, th_signal), X(bsd_signal, th_signal), X(sysv_signal, th_signal), X(sigaction, th_sigaction),
    X(sigemptyset, th_sigemptyset), X(sigfillset, th_sigfillset), X(sigaddset, th_sigaddset),
    X(sigdelset, th_sigdelset), X(sigismember, th_sigismember), X(sigprocmask, th_sigprocmask),
    X(pthread_sigmask, th_sigprocmask), F(sigaltstack, "ipp"),
    X(setjmp, th_setjmp), X(_setjmp, th_setjmp), X(sigsetjmp, th_setjmp), X(longjmp, th_longjmp),
    X(_longjmp, th_longjmp), X(siglongjmp, th_longjmp),
    /* pthread */
    X(pthread_create, th_pthread_create), X(pthread_self, th_pthread_self), X(pthread_join, th_pthread_join),
    F(pthread_detach, "ih"), F(pthread_equal, "iuu"), F(pthread_exit, "vp"), F(pthread_kill, "ihi"),
    F(pthread_setname_np, "ihp"), F(pthread_getname_np, "ihpz"), F(pthread_gettid_np, "ih"),
    F(pthread_setschedparam, "ihip"), F(pthread_getschedparam, "ihpp"), F(pthread_setschedprio, "ihi"),
    X(pthread_getattr_np, th_pthread_getattr_np), X(pthread_attr_init, th_attr_init), X(pthread_attr_destroy, th_ok0),
    X(pthread_attr_setdetachstate, th_attr_setdetach), X(pthread_attr_getdetachstate, th_attr_getdetach),
    X(pthread_attr_setstacksize, th_attr_setstacksize), X(pthread_attr_getstacksize, th_attr_getstacksize),
    X(pthread_attr_setguardsize, th_attr_setguard), X(pthread_attr_getguardsize, th_attr_getguard),
    X(pthread_attr_setstack, th_attr_setstack), X(pthread_attr_getstack, th_attr_getstack),
    X(pthread_attr_setschedpolicy, th_attr_setpolicy), X(pthread_attr_getschedpolicy, th_attr_getpolicy),
    X(pthread_attr_setschedparam, th_attr_setparam), X(pthread_attr_getschedparam, th_attr_getparam),
    X(pthread_attr_setscope, th_ok0), X(pthread_attr_getscope, th_attr_getscope), X(pthread_attr_setinheritsched, th_ok0),
    X(pthread_mutex_init, th_mutex_init), X(pthread_mutex_destroy, th_mutex_destroy),
    X(pthread_mutex_lock, th_mutex_lock), X(pthread_mutex_unlock, th_mutex_unlock),
    X(pthread_mutex_trylock, th_mutex_trylock), X(pthread_mutex_timedlock, th_mutex_timedlock),
    X(pthread_mutex_lock_timeout_np, th_mutex_timedlock),
    X(pthread_mutexattr_init, th_attr4_init), X(pthread_mutexattr_destroy, th_ok0),
    X(pthread_mutexattr_settype, th_attr4_set), X(pthread_mutexattr_gettype, th_attr4_get),
    X(pthread_mutexattr_setpshared, th_ok0), X(pthread_mutexattr_setprotocol, th_ok0),
    X(pthread_condattr_init, th_attr4_init), X(pthread_condattr_destroy, th_ok0),
    X(pthread_condattr_setclock, th_attr4_set), X(pthread_condattr_getclock, th_attr4_get),
    X(pthread_condattr_setpshared, th_ok0),
    X(pthread_cond_init, th_cond_init), X(pthread_cond_destroy, th_cond_destroy), X(pthread_cond_signal, th_cond_signal),
    X(pthread_cond_broadcast, th_cond_broadcast), X(pthread_cond_wait, th_cond_wait),
    X(pthread_cond_timedwait, th_cond_timedwait), X(pthread_cond_timedwait_monotonic_np, th_cond_timedwait),
    X(pthread_cond_timedwait_monotonic, th_cond_timedwait), X(pthread_cond_timedwait_relative_np, th_cond_timedwait_rel),
    X(pthread_cond_timeout_np, th_cond_timedwait_rel), X(pthread_cond_clockwait, th_cond_timedwait),
    X(pthread_rwlock_init, th_rw_init), X(pthread_rwlock_destroy, th_rw_destroy), X(pthread_rwlock_rdlock, th_rw_rdlock),
    X(pthread_rwlock_wrlock, th_rw_wrlock), X(pthread_rwlock_tryrdlock, th_rw_tryrdlock),
    X(pthread_rwlock_trywrlock, th_rw_trywrlock), X(pthread_rwlock_unlock, th_rw_unlock),
    X(pthread_rwlockattr_init, th_attr4_init), X(pthread_rwlockattr_destroy, th_ok0),
    X(pthread_once, th_once), X(pthread_key_create, th_key_create), F(pthread_key_delete, "ii"),
    F(pthread_getspecific, "pi"), F(pthread_setspecific, "iip"),
    X(sem_init, th_sem_init), X(sem_destroy, th_sem_destroy), X(sem_wait, th_sem_wait), X(sem_trywait, th_sem_trywait),
    X(sem_post, th_sem_post), X(sem_timedwait, th_sem_timedwait), X(sem_getvalue, th_sem_getvalue),
    X(__cxa_guard_acquire, th_guard_acquire), X(__cxa_guard_release, th_guard_release),
    X(__cxa_guard_abort, th_guard_abort),
    /* dl */
    X(dlopen, th_dlopen), X(android_dlopen_ext, th_dlopen), X(dlsym, th_dlsym), X(dlvsym, th_dlsym),
    X(dlclose, th_dlclose), X(dlerror, th_dlerror), X(dladdr, th_dladdr), X(dl_unwind_find_exidx, th_find_exidx),
    X(__gnu_Unwind_Find_exidx, th_find_exidx), X(dl_iterate_phdr, th_dl_iterate_phdr),
    /* __aeabi */
    X(__aeabi_memcpy, th_aeabi_memcpy), X(__aeabi_memcpy4, th_aeabi_memcpy), X(__aeabi_memcpy8, th_aeabi_memcpy),
    X(__aeabi_memmove, th_aeabi_memmove), X(__aeabi_memmove4, th_aeabi_memmove), X(__aeabi_memmove8, th_aeabi_memmove),
    X(__aeabi_memset, th_aeabi_memset), X(__aeabi_memset4, th_aeabi_memset), X(__aeabi_memset8, th_aeabi_memset),
    X(__aeabi_memclr, th_aeabi_memclr), X(__aeabi_memclr4, th_aeabi_memclr), X(__aeabi_memclr8, th_aeabi_memclr),
    X(__aeabi_idiv, th_aeabi_idiv), X(__aeabi_idivmod, th_aeabi_idiv), X(__aeabi_uidiv, th_aeabi_uidiv),
    X(__aeabi_uidivmod, th_aeabi_uidiv), X(__aeabi_ldivmod, th_aeabi_ldivmod), X(__aeabi_uldivmod, th_aeabi_uldivmod),
    /* 強めた版 (足りない引数は捨てられる) */
    A(__memcpy_chk, "ppppz", memcpy), A(__memmove_chk, "ppppz", memmove), A(__memset_chk, "ppizz", memset),
    A(__strlen_chk, "zpz", strlen), A(__strcpy_chk, "pppz", strcpy), A(__strcat_chk, "pppz", strcat),
    A(__strncpy_chk, "pppzz", strncpy), A(__strncpy_chk2, "pppzzz", strncpy), A(__strncat_chk, "pppzz", strncat),
    A(__strchr_chk, "ppiz", strchr), A(__strrchr_chk, "ppiz", strrchr), A(__stpcpy_chk, "pppz", stpcpy),
    A(__stpncpy_chk, "pppzz", stpncpy), A(__stpncpy_chk2, "pppzzz", stpncpy), A(__strlcpy_chk, "zppzz", strlcpy),
    A(__strlcat_chk, "zppzz", strlcat), A(__memchr_chk, "ppizz", memchr), A(__memrchr_chk, "ppizz", memrchr),
    F(__pread_chk, "iipzLz"), F(__pread64_chk, "iipzlz"), F(__readlink_chk, "ippzz"), F(__recvfrom_chk, "iipzzipp"),
    F(__sendto_chk, "iipzzipi"), F(__umask_chk, "uu"),
    XD(__FD_SET_chk, th_fd_set_chk, NULL), XD(__FD_CLR_chk, th_fd_set_chk, &ONE), XD(__FD_ISSET_chk, th_fd_set_chk, &TWO),
    /* ソケット */
    F(socket, "iiii"), F(socketpair, "iiiip"), F(bind, "iipu"), F(connect, "iipu"), F(listen, "iii"),
    F(accept, "iipp"), F(accept4, "iippi"), F(send, "iipzi"), F(recv, "iipzi"), F(sendto, "iipzipu"),
    F(recvfrom, "iipzipp"), F(shutdown, "iii"), F(setsockopt, "iiiipu"), F(getsockopt, "iiiipp"),
    F(getsockname, "iipp"), F(getpeername, "iipp"), F(inet_pton, "iipp"), F(inet_ntop, "pippu"), F(inet_addr, "up"),
    F(inet_aton, "ipp"), F(htonl, "uu"), F(htons, "uu"), F(ntohl, "uu"), F(ntohs, "uu"), F(if_nametoindex, "up"),
    X(getaddrinfo, th_getaddrinfo), X(freeaddrinfo, th_freeaddrinfo), X(inet_ntoa, th_inet_ntoa),
    F(getnameinfo, "ipuppppi"),
    /* Android */
    X(__android_log_print, th_log_print), X(__android_log_vprint, th_log_vprint), X(__android_log_write, th_log_write),
    X(__android_log_assert, th_log_assert), F(__android_log_buf_write, "iiipp"), F(__android_log_is_loggable, "iipi"),
    F(android_set_abort_message, "vp"), F(__system_property_get, "ipp"), F(__system_property_set, "ipp"),
    F(android_get_device_api_level, "i"), F(android_get_application_target_sdk_version, "i"),
    F(getprogname, "S"),
    /* ネイティブ窓・資産・画像 */
    X(ANativeWindow_fromSurface, th_anw_from_surface), F(ANativeWindow_release, "vh"), F(ANativeWindow_acquire, "vh"),
    F(ANativeWindow_getWidth, "ih"), F(ANativeWindow_getHeight, "ih"), F(ANativeWindow_getFormat, "ih"),
    F(ANativeWindow_setBuffersGeometry, "ihiii"), X(ANativeWindow_lock, th_anw_lock),
    X(ANativeWindow_unlockAndPost, th_anw_unlock_post),
    X(AAssetManager_fromJava, th_asset_mgr_from_java), F(AAssetManager_open, "hhpi"), F(AAssetManager_openDir, "hhp"),
    F(AAssetDir_getNextFileName, "Sh"), F(AAssetDir_rewind, "vh"), F(AAssetDir_close, "vh"), F(AAsset_read, "ihpz"),
    F(AAsset_seek, "LhLi"), F(AAsset_seek64, "lhli"), X(AAsset_close, th_asset_close), X(AAsset_getBuffer, th_asset_get_buffer),
    F(AAsset_getLength, "Lh"), F(AAsset_getLength64, "lh"), F(AAsset_getRemainingLength, "Lh"),
    F(AAsset_getRemainingLength64, "lh"), F(AAsset_openFileDescriptor, "ihPP"), F(AAsset_isAllocated, "ih"),
    X(AndroidBitmap_getInfo, th_bitmap_get_info), X(AndroidBitmap_lockPixels, th_bitmap_lock),
    X(AndroidBitmap_unlockPixels, th_bitmap_unlock),
    /* EGL */
    X(eglGetProcAddress, th_egl_get_proc),
};
const int g_libc_ndefs = sizeof g_libc_defs / sizeof g_libc_defs[0];
