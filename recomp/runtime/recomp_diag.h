#ifndef RECOMP_DIAG_H
#define RECOMP_DIAG_H

#include <stdbool.h>
#include <stdint.h>

void recomp_diag_set_gpu(const char *renderer, const char *version);
void recomp_diag_record_cache(unsigned slot, bool hit, uint64_t ms, const char *detail);
void recomp_diag_record_frame(int64_t dt_ns, uint32_t draws, int render_w, int render_h,
                              int display_w, int display_h, int fps_limit, int render_scale);
void recomp_diag_record_stop(const char *reason, const char *detail);
void recomp_diag_flush(void);

#endif
