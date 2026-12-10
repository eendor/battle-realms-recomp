// MinGW stand-ins for the Linux calls archive_warm.c makes.
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <sys/types.h>
#define O_CLOEXEC _O_BINARY
#define mkdir(p, m) _mkdir(p)
#define fsync _commit
static inline int shim_rename(const char *a, const char *b) { remove(b); return rename(a, b); }
#define rename shim_rename
#define F_DUPFD_CLOEXEC 1030
#define fcntl(fd, cmd, arg) _dup(fd)
#define POSIX_FADV_WILLNEED 3
int posix_fadvise(int fd, off_t offset, off_t len, int advice);
