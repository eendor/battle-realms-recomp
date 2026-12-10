#include <stdio.h>
#define recomp_android_log(level, tag, ...) (printf(__VA_ARGS__), printf("\n"))
