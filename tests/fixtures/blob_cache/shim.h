#include <io.h>
#include <stdio.h>
#include <direct.h>
#define fsync _commit
#include <fcntl.h>
#define O_CLOEXEC _O_BINARY
#define mkdir(p, m) _mkdir(p)
static inline int shim_rename(const char *a, const char *b) { remove(b); return rename(a, b); }
#define rename shim_rename
#define EGLAPIENTRY
#define NAME_MAX 255
