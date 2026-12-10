#ifndef RECOMP_ARCHIVE_WARM_H
#define RECOMP_ARCHIVE_WARM_H

#include <stddef.h>
#include <stdint.h>

// Per-archive record of the chunks the game reads, shared by every handle to
// the same file. Opening the first handle reads in the chunks earlier
// sessions used. Returns NULL when there is no cache folder.
typedef struct ArchiveWarm ArchiveWarm;
ArchiveWarm *archive_warm_open(const char *path, int fd, uint64_t size);
void archive_warm_touch(ArchiveWarm *warm, uint64_t position, size_t bytes);

#endif
