/* vm.c — tiny deterministic bytecode VM used as a coverage-guided exploration
 * target. Seed file = bytecode program (up to 256 bytes). Built with FTLC only.
 * The VM has stack/register/memory state, conditional jumps, checksum gates and
 * assertions so that deeper basic blocks are only reachable through specific
 * multi-op sequences.
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static unsigned long long hash = 0xcbf29ce484222325ULL;
static void mix(uint64_t x) { hash ^= x; hash *= 0x100000001b3ULL; }

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: vm <seedfile>\n"); return 2; }
    unsigned char prog[256];
    memset(prog, 0, sizeof prog);
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) { mix(0x01); printf("RESULT hash=%016llx\n", hash); return 3; }
    ssize_t n = read(fd, prog, sizeof prog);
    close(fd);
    if (n <= 0) { mix(0x02); printf("RESULT hash=%016llx\n", hash); return 4; }
    int plen = (int)n;

    unsigned char stk[8];
    int sp = 0;
    unsigned char mem[16];
    memset(mem, 0, sizeof mem);
    unsigned char reg = 0;
    int flag_z = 0, flag_c = 0, flag_n = 0;
    int pc = 0;
    long steps = 0;
    long limit = 4000;

    while (pc < plen && steps < limit) {
        unsigned char b = prog[pc];
        int op = b & 15;
        int arg = (b >> 4) & 15;
        steps++;
        mix(0x100 + op);
        mix((uint64_t)(pc & 255));

        switch (op) {
            case 0: /* nop */ mix(0x200); pc++; break;
            case 1: /* push imm */ {
                if (sp >= 8) { mix(0x201); goto stackov; }
                if (pc + 1 >= plen) { mix(0x202); goto trap; }
                stk[sp++] = prog[pc + 1];
                mix(0x203);
                pc += 2;
                break;
            }
            case 2: /* add top two */ {
                if (sp < 2) { mix(0x210); goto underflow; }
                unsigned char a = stk[sp - 1], c = stk[sp - 2];
                unsigned int s = (unsigned int)a + c;
                if (s > 255) { mix(0x211); flag_c = 1; } else { mix(0x212); flag_c = 0; }
                stk[sp - 2] = (unsigned char)s;
                sp--;
                flag_z = (s & 0xff) == 0;
                if (flag_z) mix(0x213);
                pc++;
                break;
            }
            case 3: /* sub */ {
                if (sp < 2) { mix(0x220); goto underflow; }
                unsigned char a = stk[sp - 1], c = stk[sp - 2];
                int d = (int)a - (int)c;
                if (d < 0) { mix(0x221); flag_c = 1; } else { mix(0x222); flag_c = 0; }
                stk[sp - 1] = (unsigned char)d;
                flag_z = (d == 0);
                flag_n = d < 0;
                if (flag_n) mix(0x223);
                pc++;
                break;
            }
            case 4: /* dup */ {
                if (sp == 0) { mix(0x230); goto underflow; }
                if (sp >= 8) { mix(0x231); goto stackov; }
                stk[sp] = stk[sp - 1];
                sp++;
                mix(0x232);
                pc++;
                break;
            }
            case 5: /* swap */ {
                if (sp < 2) { mix(0x240); goto underflow; }
                unsigned char t = stk[sp - 1];
                stk[sp - 1] = stk[sp - 2];
                stk[sp - 2] = t;
                mix(0x241);
                pc++;
                break;
            }
            case 6: /* jnz rel */ {
                if (pc + 1 >= plen) { mix(0x250); goto trap; }
                signed char rel = (signed char)prog[pc + 1];
                if (!flag_z) { mix(0x251); pc = pc + 2 + rel; } else { mix(0x252); pc += 2; }
                break;
            }
            case 7: /* cmp: compares top two */ {
                if (sp < 2) { mix(0x260); goto underflow; }
                unsigned char a = stk[sp - 1], c = stk[sp - 2];
                if (a == c) { mix(0x261); flag_z = 1; flag_c = 0; }
                else if (a > c) { mix(0x262); flag_z = 0; flag_c = 1; }
                else { mix(0x263); flag_z = 0; flag_c = 0; flag_n = 1; }
                pc++;
                break;
            }
            case 8: /* jmp rel */ {
                if (pc + 1 >= plen) { mix(0x270); goto trap; }
                signed char rel = (signed char)prog[pc + 1];
                mix(0x271);
                pc = pc + 2 + rel;
                break;
            }
            case 9: /* store: mem[arg] = top */ {
                if (sp == 0) { mix(0x280); goto underflow; }
                mem[arg] = stk[sp - 1];
                mix(0x281);
                pc++;
                break;
            }
            case 10: /* load: push mem[arg] */ {
                if (sp >= 8) { mix(0x290); goto stackov; }
                stk[sp++] = mem[arg];
                mix(0x291);
                pc++;
                break;
            }
            case 11: /* gate: compare top to argv-independent checksum */ {
                if (sp == 0) { mix(0x2a0); goto underflow; }
                unsigned char v = stk[sp - 1];
                if (v == (unsigned char)(0x5a ^ arg)) { mix(0x2a1); reg = v; pc++; }
                else if (v == 0) { mix(0x2a2); pc++; }
                else { mix(0x2a3); pc++; }
                break;
            }
            case 12: /* div: stack top as divisor */ {
                if (sp < 2) { mix(0x2b0); goto underflow; }
                unsigned char d = stk[sp - 1], a = stk[sp - 2];
                if (d == 0) { mix(0x2b1); goto trap; }
                if (a % d == 0) { mix(0x2b2); } else { mix(0x2b3); }
                stk[sp - 2] = (unsigned char)(a / d);
                sp--;
                pc++;
                break;
            }
            case 13: /* call-like: jump to arg*8 if flag_c and magic */ {
                if (flag_c) {
                    mix(0x2c0);
                    if (flag_z) { mix(0x2c1); }
                    if (arg < 4) { mix(0x2c2); pc = arg * 8; }
                    else { mix(0x2c3); pc++; }
                } else { mix(0x2c4); pc++; }
                break;
            }
            case 14: /* assert top is magic 0x77 */ {
                if (sp == 0) { mix(0x2d0); goto underflow; }
                unsigned char v = stk[sp - 1];
                if (v == 0x77) { mix(0x2d1); reg ^= 0x5a; if (reg == 0x2d) { mix(0x2d2); } }
                else { mix(0x2d3); }
                pc++;
                break;
            }
            case 15: /* halt / output */ {
                mix(0x2e0);
                mix(reg);
                mix((unsigned long long)sp);
                mix((unsigned long long)steps);
                printf("RESULT hash=%016llx steps=%ld\n", hash, steps);
                return 0;
            }
        }
        if (steps > limit - 10) { mix(0x2f0); }
    }
    mix(0x300);
    mix((unsigned long long)steps);
    printf("RESULT hash=%016llx steps=%ld\n", hash, steps);
    return 0;

stackov:
    mix(0x310);
    printf("STACK_OVERFLOW hash=%016llx\n", hash);
    return 5;
underflow:
    mix(0x311);
    printf("STACK_UNDERFLOW hash=%016llx\n", hash);
    return 5;
trap:
    mix(0x312);
    printf("TRAP hash=%016llx\n", hash);
    return 5;
}
