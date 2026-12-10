#define SYS_gettid 0
static inline long syscall(long n) { (void)n; return 0; }
