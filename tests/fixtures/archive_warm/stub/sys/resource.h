#define PRIO_PROCESS 0
static inline int setpriority(int a, int b, int c) { (void)a; (void)b; (void)c; return 0; }
typedef int id_t;
