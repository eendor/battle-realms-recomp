#include "archive_warm.h"
#include <assert.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static char root[260];
const char *gles_provider_cache_dir(void) { return root; }
static volatile LONG advised[64], advised_count;
int posix_fadvise(int fd, off_t offset, off_t len, int advice) {
    (void)fd; (void)len; (void)advice;
    LONG i = InterlockedIncrement(&advised_count) - 1;
    if (i < 64) advised[i] = (LONG)(offset >> 20);
    return 0;
}

int main(int argc, char **argv) {
    snprintf(root, sizeof(root), "%s", argv[2]);
    const char *archive = argv[3];
    unsigned long long size = strtoull(argv[4], NULL, 10);
    int fd = _open(archive, _O_RDONLY | _O_BINARY);
    assert(fd >= 0);
    ArchiveWarm *w = archive_warm_open(archive, fd, size);
    assert(w && archive_warm_open(archive, fd, size) == w);   // one record per file
    Sleep(300);                                                 // read-ahead thread
    printf("advised");
    for (LONG i = 0; i < advised_count; ++i) printf(" %ld", advised[i]);
    printf("\n");
    if (!strcmp(argv[1], "use")) {
        archive_warm_touch(w, 0, 10);                           // chunk 0
        archive_warm_touch(w, (3ull << 20) + 5, 2ull << 20);    // chunks 3..5
        archive_warm_touch(w, size + 100, 10);                  // past the end: ignored
        Sleep(1600);                                            // saver, 1 s interval
    }
    return 0;
}
