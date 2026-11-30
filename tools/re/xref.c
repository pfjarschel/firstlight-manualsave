
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>

int main(int argc, char** argv) {
    // Usage: xref <path to 007FirstLight.exe> <address>...
    if (argc < 3) return 1;
    FILE* f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    fseek(f, 0, SEEK_END);
    size_t sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* buf = malloc(sz);
    fread(buf, 1, sz, f);
    fclose(f);
    // .text: VA=0x1000, RAW=0x400, RSZ=0x2b1ca00
    uint64_t ib = 0x140000000ULL;
    size_t raw = 0x400, rsz = 0x2b1ca00;
    uint64_t va_base = ib + 0x1000;
    for (int a = 2; a < argc; a++) {
        uint64_t target = strtoull(argv[a], NULL, 0);
        printf("=== XREFS to 0x%llx ===\n", (unsigned long long)target);
        int cnt = 0;
        for (size_t i = 2; i < rsz - 8; i++) {
            int32_t disp = *(int32_t*)(buf + raw + i);
            uint64_t next4 = va_base + i + 4;
            if (next4 + disp == target) {
                uint8_t b1 = buf[raw + i - 1], b2 = buf[raw + i - 2];
                if (b1 == 0xe8 || b1 == 0xe9) {
                    printf("  0x%llx (call/jmp)\n", (unsigned long long)(va_base + i - 1)); cnt++;
                } else if ((b1 & 0xc7) == 0x05) {
                    printf("  0x%llx (rip-mem op=%02x %02x)\n", (unsigned long long)(va_base + i - 2), b2, b1); cnt++;
                }
            } else if (next4 + 1 + disp == target) {
                uint8_t b1 = buf[raw + i - 1], b2 = buf[raw + i - 2];
                if ((b1 & 0xc7) == 0x05 && (b2 == 0x80 || b2 == 0x83 || b2 == 0xc6)) {
                    printf("  0x%llx (rip-imm8 op=%02x %02x)\n", (unsigned long long)(va_base + i - 2), b2, b1); cnt++;
                }
            }
            if (cnt >= 50) break;
        }
    }
    return 0;
}
