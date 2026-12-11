// Exercise real runtime imports on Android using an isolated temporary folder.
#include "recomp_runtime.h"
#include "win32_abi.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

uint8_t *recomp_mem_base;
bool recomp_trace_imports;
uint32_t recomp_import_enter(const char *name, const Cpu *cpu) { (void)name; (void)cpu; return 0; }
void recomp_import_leave(uint32_t seq, uint32_t result) { (void)seq; (void)result; }
void gles_display_size(uint32_t *width, uint32_t *height) { *width = 2400; *height = 1080; }
void win32_set_install_dir(const char *path);
void imp_kernel32__GetTickCount(Cpu *);
void imp_kernel32__GetTickCount64(Cpu *);
void imp_kernel32__GetTempPathW(Cpu *);
void imp_kernel32__GetFileAttributesExA(Cpu *);
void imp_kernel32__MoveFileA(Cpu *);
void imp_user32__GetMonitorInfoW(Cpu *);
void imp_user32__GetMonitorInfoA(Cpu *);
void imp_d3d11__D3D11CreateDevice(Cpu *);
void imp_kernel32__GetPrivateProfileIntW(Cpu *);
void imp_kernel32__GetPrivateProfileStringW(Cpu *);
void imp_kernel32__GetPrivateProfileIntA(Cpu *);
void imp_kernel32__lstrcmpiW(Cpu *);
bool gles_mobile_display_size(uint32_t *width, uint32_t *height) {
    *width = 2400; *height = 1080; return true;
}

static uint8_t memory[8192];
static Cpu cpu;
static void wide_ascii(uint32_t addr, const char *text) {
    do { recomp_write16(addr, (unsigned char)*text); addr += 2; } while (*text++);
}
static void invoke(void (*fn)(Cpu *), const uint32_t *args, unsigned count) {
    cpu.esp = 0x100;
    recomp_write32(cpu.esp, 0x12345678);
    for (unsigned i = 0; i < count; ++i) recomp_write32(cpu.esp + 4 + i * 4, args[i]);
    fn(&cpu);
    assert(cpu.esp == 0x104 + count * 4);
}

int main(void) {
    recomp_mem_base = memory;
    char folder[] = "/data/local/tmp/br-v161-api-XXXXXX";
    assert(mkdtemp(folder));
    win32_set_install_dir(folder);
    invoke(imp_kernel32__GetTickCount64, NULL, 0);
    uint64_t first = (uint64_t)cpu.edx << 32 | cpu.eax;
    usleep(20000);
    invoke(imp_kernel32__GetTickCount64, NULL, 0);
    uint64_t second = (uint64_t)cpu.edx << 32 | cpu.eax;
    assert(second >= first + 10);
    invoke(imp_kernel32__GetTickCount, NULL, 0);
    assert((uint32_t)(cpu.eax - (uint32_t)second) < 1000);

    uint32_t monitor[] = {0x00020001u, 0x200};
    memset(memory + 0x200, 0xA5, 108);
    recomp_write32(0x200, 104);
    invoke(imp_user32__GetMonitorInfoW, monitor, 2);
    assert(cpu.eax == 1 && recomp_read32(0x20c) == 2400 && recomp_read32(0x210) == 1080);
    assert(recomp_read32(0x224) == 1 && memory[0x268] == 0xA5);
    const char *name = "\\\\.\\DISPLAY1";
    for (unsigned i = 0; i <= strlen(name); ++i)
        assert(recomp_read16(0x228 + 2*i) == (uint8_t)name[i]);
    recomp_write32(0x200, 72);
    invoke(imp_user32__GetMonitorInfoW, monitor, 2);
    assert(cpu.eax == 0);
    invoke(imp_user32__GetMonitorInfoA, monitor, 2);
    assert(cpu.eax == 1 && strcmp((const char *)memory + 0x228, name) == 0);

    uint32_t temp[] = {0, 0};
    invoke(imp_kernel32__GetTempPathW, temp, 2);
    uint32_t needed = cpu.eax;
    assert(needed > 1 && needed < 128);
    temp[0] = needed;
    temp[1] = 0x400;
    invoke(imp_kernel32__GetTempPathW, temp, 2);
    assert(cpu.eax == needed - 1 && recomp_read16(0x400 + 2*(needed-1)) == 0);
    char host[512];
    snprintf(host, sizeof(host), "%s/Temp", folder);
    struct stat st;
    assert(stat(host, &st) == 0 && S_ISDIR(st.st_mode));
    assert(rmdir(host) == 0);

    snprintf(host, sizeof(host), "%s/old.dat", folder);
    FILE *f = fopen(host, "wb");
    assert(f && fwrite("abc", 1, 3, f) == 3 && fclose(f) == 0);
    strcpy((char *)memory + 0x600, "old.dat");
    strcpy((char *)memory + 0x680, "new.dat");
    uint32_t attr[] = {0x600, 0, 0x700};
    invoke(imp_kernel32__GetFileAttributesExA, attr, 3);
    assert(cpu.eax == 1 && recomp_read32(0x720) == 3);
    uint32_t move[] = {0x600, 0x680};
    invoke(imp_kernel32__MoveFileA, move, 2);
    assert(cpu.eax == 1 && access(host, F_OK) != 0);
    snprintf(host, sizeof(host), "%s/new.dat", folder);
    assert(stat(host, &st) == 0 && st.st_size == 3);
    assert(unlink(host) == 0);

    snprintf(host, sizeof(host), "%s/test.ini", folder);
    f = fopen(host, "wb");
    assert(f && fputs("[VideoState]\nWidth=1280\nTitle=\"café\"\nCount=0x2a\n", f) >= 0);
    assert(fclose(f) == 0);
    wide_ascii(0x900, "VideoState");
    wide_ascii(0x940, "count");
    wide_ascii(0x980, "test.ini");
    uint32_t profile_int[] = {0x900, 0x940, 99, 0x980};
    invoke(imp_kernel32__GetPrivateProfileIntW, profile_int, 4);
    assert(cpu.eax == 42);
    wide_ascii(0x940, "missing");
    invoke(imp_kernel32__GetPrivateProfileIntW, profile_int, 4);
    assert(cpu.eax == 99);
    wide_ascii(0x940, "Title");
    uint32_t profile_string[] = {0x900, 0x940, 0, 0xa00, 16, 0x980};
    memset(memory + 0xa00, 0xa5, 32);
    invoke(imp_kernel32__GetPrivateProfileStringW, profile_string, 6);
    assert(cpu.eax == 4 && recomp_read16(0xa00) == 'c' &&
           recomp_read16(0xa06) == 0xe9 && recomp_read16(0xa08) == 0);
    profile_string[4] = 3;
    invoke(imp_kernel32__GetPrivateProfileStringW, profile_string, 6);
    assert(cpu.eax == 2 && recomp_read16(0xa04) == 0);
    profile_string[1] = 0;
    profile_string[4] = 32;
    invoke(imp_kernel32__GetPrivateProfileStringW, profile_string, 6);
    assert(cpu.eax == 17 && recomp_read16(0xa00) == 'W' &&
           recomp_read16(0xa0a) == 0 && recomp_read16(0xa22) == 0);
    assert(unlink(host) == 0 && rmdir(folder) == 0);

    wide_ascii(0x900, "DirectX9");
    wide_ascii(0x940, "directx9");
    uint32_t cmp[] = {0x900, 0x940};
    invoke(imp_kernel32__lstrcmpiW, cmp, 2);
    assert(cpu.eax == 0);
    wide_ascii(0x940, "directx");
    invoke(imp_kernel32__lstrcmpiW, cmp, 2);
    assert((int32_t)cpu.eax > 0);
    recomp_write16(0x900, 0x00C9);
    recomp_write16(0x902, 0);
    recomp_write16(0x940, 0x00E9);
    recomp_write16(0x942, 0);
    invoke(imp_kernel32__lstrcmpiW, cmp, 2);
    assert(cpu.eax == 0);
    cmp[0] = 0;
    invoke(imp_kernel32__lstrcmpiW, cmp, 2);
    assert((int32_t)cpu.eax < 0);

    uint32_t d3d11[] = {0, 1, 0, 0, 0, 0, 7, 0x800, 0x804, 0x808};
    memset(memory + 0x800, 0xA5, 16);
    invoke(imp_d3d11__D3D11CreateDevice, d3d11, 10);
    assert(cpu.eax == 0x887A0004u);
    assert(recomp_read32(0x800) == 0 && recomp_read32(0x804) == 0 &&
           recomp_read32(0x808) == 0 && recomp_read32(0x80c) == 0xA5A5A5A5u);
    d3d11[7] = d3d11[8] = d3d11[9] = 0;
    invoke(imp_d3d11__D3D11CreateDevice, d3d11, 10);
    assert(cpu.eax == 0x887A0004u);
    puts("1.61 ARM64 Win32 API fixture passed");
    return 0;
}
