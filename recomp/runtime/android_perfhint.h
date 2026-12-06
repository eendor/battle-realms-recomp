#ifndef RECOMP_ANDROID_PERFHINT_H
#define RECOMP_ANDROID_PERFHINT_H

#include <stdint.h>

// Dynamically binds Android's ADPF APerformanceHintManager (API 31+) so the
// scheduler keeps big CPU cores boosted during intense RTS battles. Safe no-op
// on Android 7–11.
void recomp_perfhint_register_thread(void);
void recomp_perfhint_frame_done(int64_t work_duration_ns);
void recomp_perfhint_set_target_ns(int64_t target_ns);

#endif
