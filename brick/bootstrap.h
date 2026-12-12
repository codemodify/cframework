//
// The first brick, built without brick, with one command from the repo root:
//
//		cc -std=c23 -O2 -I. -include brick/bootstrap.h -o brick/brick brick/*.c impl/zebra/*/*.c impl/zebra/*/*/*.c -lpthread
//
// Every cframework implementation file is compiled; those for other platforms check their own define and come out
// empty, and so does the testing block's, which has a main of its own. This header gives every file the defines brick would: the platform, from the compiler's own macros, and
// ReleaseSafe. It must not include anything: each file asks for its system features before its own includes.
// Then `cd brick && ./brick build` builds brick properly, and that one knows where cframework is.
//

#if defined(__linux__)
#define cframework_os_linux
#define cframework_os_unix
#elif defined(__APPLE__)
#define cframework_os_darwin
#define cframework_os_unix
#elif defined(__FreeBSD__)
#define cframework_os_freebsd
#define cframework_os_unix
#else
#error "bootstrap: no defines for this system yet; build brick for it from a machine brick runs on"
#endif

#if defined(__x86_64__)
#define cframework_arch_amd64
#elif defined(__i386__)
#define cframework_arch_386
#elif defined(__aarch64__)
#define cframework_arch_arm64
#elif defined(__arm__)
#define cframework_arch_arm
#if __ARM_ARCH == 7
#define cframework_arm_v7
#elif __ARM_ARCH == 6
#define cframework_arm_v6
#elif __ARM_ARCH == 5
#define cframework_arm_v5
#endif
#elif defined(__mips64)
#define cframework_arch_mips64
#elif defined(__mips__) && defined(__MIPSEL__)
#define cframework_arch_mipsle
#elif defined(__mips__)
#define cframework_arch_mips
#elif defined(__powerpc64__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define cframework_arch_ppc64le
#elif defined(__powerpc__)
#define cframework_arch_ppc
#elif defined(__riscv) && __riscv_xlen == 64
#define cframework_arch_riscv64
#elif defined(__s390x__)
#define cframework_arch_s390x
#elif defined(__loongarch64)
#define cframework_arch_loong64
#else
#error "bootstrap: no defines for this CPU yet"
#endif

#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define cframework_endian_little
#else
#define cframework_endian_big
#endif

#if defined(__clang__)
#define cframework_compiler_clang
#else
#define cframework_compiler_gcc
#endif

#define cframework_mode_release_safe
#define cframework_bootstrap
