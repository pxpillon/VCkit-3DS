/* VCkit V30 lockstep test: runs the same random programs through Mednafen's C
 * V30 core and VCkit's assembly core (v30fast.S), and compares the whole
 * machine after every short run: registers, flags, cycle counters, RAM,
 * SRAM, and a log of every port access, slow memory access, sound catch-up
 * and palette write (with the time it happened). Built for ARM Linux and run
 * with qemu-arm (see run.sh); the assembly core is ARM code.
 *
 * Usage: lockstep <first seed> <number of seeds> [chunks per seed] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "mednafen/mednafen-types.h"
#include "mednafen/wswan/v30fast.h"

/* ---- what v30mz.c needs from the rest of the WonderSwan ---- */
uint8 wsRAM[65536] __attribute__((aligned(8)));
bool vckit_fast_mem = true;
bool IOn_Cache;
uint32 IVector_Cache;
uint8 SampleRAMPos;
int wsVMode;
uint8 wsTCacheUpdate[512] __attribute__((aligned(8))), wsTCacheUpdate2[512] __attribute__((aligned(8)));
unsigned vckit_cnt_mem_writes;
static unsigned long long zero_clock(void) { return 0; }
unsigned long long (*vckit_prof_clock)(void) = zero_clock;
int MDFNSS_StateAction(void *sm, int load, int data_only, void *sf, const char *name, bool optional) { return 1; }

extern uint32 v30mz_timestamp;
extern int32 v30mz_ICount;
extern int vckit_v30_asm;
extern unsigned vckit_cnt_insn;
void v30mz_execute(int cycles);
void v30mz_reset(void);
unsigned v30mz_get_reg(int regnum);
void v30mz_set_reg(int, unsigned);
void v30mz_init(uint8 (*readmem20)(uint32), void (*writemem20)(uint32,uint8), uint8 (*readport)(uint32), void (*writeport)(uint32, uint8));

static uint8 rom[1 << 20];
static uint8 sram[65536] __attribute__((aligned(8)));
static uint8 banksel[4];
static unsigned port_counter;

/* event log: a running hash plus the last few events for the report */
static uint64_t log_hash;
static unsigned log_n;
static char log_last[8][80];
/* the time is part of each event, except for slow memory reads and palette
 * writes: those don't
 * look at the clock, and the assembly core doesn't store it before them */
static void ev(const char *what, uint32 a, uint32 v)
{
   uint64_t x = ((uint64_t)what[0] << 56) ^ ((uint64_t)a << 24) ^ ((uint64_t)v << 8) ^ (strcmp(what, "rd") && strcmp(what, "pal") ? v30mz_timestamp : 0);
   log_hash = (log_hash ^ x) * 0x100000001b3ULL + 0x9e3779b97f4a7c15ULL;
   snprintf(log_last[log_n & 7], 80, "%s %05x=%02x ts=%u", what, a, v, v30mz_timestamp);
   log_n++;
}

static void update_pages(void)
{
   vckit_rom_page[0] = wsRAM;
   vckit_rom_page[1] = NULL;   /* SRAM: the slow path */
   for(int bank = 2; bank < 16; bank++)
   {
      uint32 b = bank < 4 ? banksel[bank] & 15 : (((banksel[0] & 15) << 4) | bank) & 15;
      vckit_rom_page[bank] = rom + (b << 16);
   }
}

uint8 WSwan_readmem20(uint32 A)
{
   uint32 bank = (A >> 16) & 15, off = A & 0xFFFF;
   uint8 v = bank == 1 ? sram[off] : bank == 0 ? wsRAM[off] : vckit_rom_page[bank][off];
   ev("rd", A & 0xFFFFF, v);
   return v;
}
void WSwan_writemem20(uint32 A, uint8 V)
{
   ev("wr", A & 0xFFFFF, V);
   if(((A >> 16) & 15) == 1)
      sram[A & 0xFFFF] = V;
}
uint8 WSwan_readport(uint32 port)
{
   uint8 v = (uint8)(port * 37 + port_counter++);
   ev("in", port, v);
   return v;
}
void WSwan_writeport(uint32 port, uint8 V)
{
   ev("out", port, V);
   port &= 0xFF;
   if(port >= 0xC0 && port <= 0xC3) { banksel[port - 0xC0] = V; update_pages(); }
   else if(port == 0x8F) SampleRAMPos = V;
   else if(port == 0xB2) { IOn_Cache = V & 1; IVector_Cache = V & 0x3C; }
   else if(port == 0x60) wsVMode = V & 1;
}
void WSwan_SoundUpdate(void) { ev("snd", 0, 0); }
void WSwan_GfxWSCPaletteRAMWrite(uint32 off, uint8 V) { ev("pal", off, V); }

static uint8 rd_mem(uint32 A) { return WSwan_readmem20(A); }
static void wr_mem(uint32 A, uint8 V) { WSwan_writemem20(A, V); }
static uint8 rd_port(uint32 p) { return WSwan_readport(p); }
static void wr_port(uint32 p, uint8 V) { WSwan_writeport(p, V); }

/* ---- random programs ---- */
static uint32 rng;
static uint32 rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

/* opcodes to favour (the ones the assembly core handles, plus ones that test
 * the hand-offs to C: ports, interrupts, flags, string ops, far jumps) */
static const uint8 favour[] = {
   0x00,0x01,0x02,0x03,0x04,0x05,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x10,0x11,0x12,0x13,0x14,0x15,
   0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x20,0x21,0x22,0x23,0x24,0x25,0x28,0x29,0x2a,0x2b,0x2c,0x2d,
   0x30,0x31,0x32,0x33,0x34,0x35,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x26,0x2e,0x36,0x3e,
   0x40,0x41,0x43,0x45,0x46,0x47,0x48,0x49,0x4b,0x4e,0x4f,0x50,0x51,0x52,0x53,0x54,0x56,0x57,
   0x58,0x59,0x5a,0x5b,0x5c,0x5e,0x5f,0x70,0x71,0x72,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7c,
   0x7d,0x7e,0x7f,0x80,0x81,0x82,0x83,0x84,0x85,0x88,0x89,0x8a,0x8b,0x8d,0x90,0x91,0x93,0x97,
   0x98,0x99,0xa0,0xa1,0xa2,0xa3,0xa8,0xa9,0xb0,0xb1,0xb4,0xb7,0xb8,0xb9,0xbb,0xbe,0xbf,
   0xc3,0xc6,0xc7,0xe2,0xe8,0xe9,0xeb,
   /* C only */
   0xe4,0xe6,0xec,0xee,0xfa,0xfb,0x9c,0x9d,0xcf,0xcd,0xa4,0xaa,0xac,0xf3,0xfe,0xff,0xd0,0xd1,
   0xf6,0xf7,0x8e,0x8c,0x1e,0x1f,0x06,0x07,0xfc,0xc0,0xc1,0xcb,0x9a,0xea,0x7a,0x7b,0x86,0x87,
};

static int has_modrm(uint8 op)
{
   if(op < 0x40) return (op & 7) < 4;
   return (op >= 0x80 && op <= 0x8f) || op == 0xc0 || op == 0xc1 || op == 0xc4 || op == 0xc5 ||
          op == 0xc6 || op == 0xc7 || (op >= 0xd0 && op <= 0xd3) || op == 0xf6 || op == 0xf7 ||
          op == 0xfe || op == 0xff;
}
static int imm_bytes(uint8 op, uint8 m)
{
   if(op < 0x40) return (op & 7) == 4 ? 1 : (op & 7) == 5 ? 2 : 0;
   if(op >= 0x70 && op <= 0x7f) return 1;
   if(op >= 0xb0 && op <= 0xb7) return 1;
   if(op >= 0xb8 && op <= 0xbf) return 2;
   switch(op)
   {
      case 0x80: case 0x82: case 0x83: case 0xc6: case 0xa8: case 0xc0: case 0xc1:
      case 0xe2: case 0xeb: case 0xe4: case 0xe6: case 0xcd: return 1;
      case 0x81: case 0xc7: case 0xa9: case 0xe8: case 0xe9: case 0xa0: case 0xa1: case 0xa2: case 0xa3: return 2;
      case 0x9a: case 0xea: return 4;
      case 0xf6: return (m & 0x38) == 0 ? 1 : 0;
      case 0xf7: return (m & 0x38) == 0 ? 2 : 0;
   }
   return 0;
}

/* fill a 64 KB block with mostly well-formed instructions */
static void gen_code(uint8 *p, uint32 len)
{
   uint32 i = 0;
   while(i < len)
   {
      uint8 op = (rnd() % 10) ? favour[rnd() % sizeof(favour)] : (uint8)rnd();
      if(op == 0xf4 && (rnd() % 4)) op = 0x90;   /* fewer HLTs */
      p[i++] = op;
      if(i >= len) break;
      uint8 m = 0;
      if(has_modrm(op))
      {
         m = (uint8)rnd();
         p[i++] = m;
         int disp = (m >= 0xc0) ? 0 : ((m & 0xc0) == 0x40) ? 1 : ((m & 0xc0) == 0x80 || (m & 0xc7) == 0x06) ? 2 : 0;
         while(disp-- && i < len) p[i++] = (uint8)rnd();
      }
      int imm = imm_bytes(op, m);
      while(imm-- && i < len)
      {
         uint8 b = (uint8)rnd();
         if((op >= 0x70 && op <= 0x7f) || op == 0xe2 || op == 0xeb) b = (uint8)((int8)b / 4);   /* mostly short hops */
         p[i++] = b;
      }
   }
}

static void init_world(uint32 seed)
{
   rng = seed * 2654435761u + 12345;
   if(!rng) rng = 1;
   for(int b = 0; b < 16; b++) gen_code(rom + (b << 16), 65536);
   gen_code(wsRAM, 65536);
   for(int i = 0; i < 0x400; i++) wsRAM[i] = (uint8)rnd();   /* interrupt vectors */
   gen_code(sram, 65536);
   for(int i = 0; i < 4; i++) banksel[i] = (uint8)rnd();
   update_pages();
   memset(wsTCacheUpdate, 1, sizeof wsTCacheUpdate);
   memset(wsTCacheUpdate2, 1, sizeof wsTCacheUpdate2);
   SampleRAMPos = rnd() % 4 == 0 ? (uint8)(rnd() % 0x80) : (uint8)rnd();
   wsVMode = rnd() & 1;
   IOn_Cache = false;
   IVector_Cache = 0;
   port_counter = 0;
   log_hash = 0; log_n = 0;
   v30mz_init(rd_mem, wr_mem, rd_port, wr_port);
   v30mz_reset();
   vckit_v30.eo = 0;
   vckit_v30.ea = 0;
   static const int regs[] = { 2, 3, 4, 5, 6, 7, 8, 9 }; /* NEC_AW..NEC_IY */
   for(int r = 0; r < 8; r++) v30mz_set_reg(regs[r], rnd() & 0xFFFF);
   v30mz_set_reg(10, rnd() & 0xFFFF);   /* flags */
   uint32 k = rnd() % 8;
   /* code segment: mostly ROM, some RAM (code that writes itself), some SRAM (slow path) */
   uint32 ps = k < 5 ? 0x2000 + (rnd() % 0xE000) : k < 7 ? rnd() % 0x1000 : 0x1000 + rnd() % 0x1000;
   v30mz_set_reg(12, ps);              /* PS */
   v30mz_set_reg(1, rnd() & 0xFFFF);   /* PC */
   v30mz_set_reg(13, rnd() % 4 ? rnd() % 0x1000 : rnd() & 0xFFFF);   /* SS: mostly RAM */
   v30mz_set_reg(14, rnd() % 4 ? rnd() % 0x1000 : rnd() & 0xFFFF);   /* DS0 */
   v30mz_set_reg(11, rnd() & 0xFFFF);  /* DS1 */
}

typedef struct
{
   uint16 r[14];
   uint16 flags, eo;
   int32 icount;
   uint32 ts;
   uint64_t ram, sram, logh, tc;
   unsigned logn;
} snap_t;

static uint64_t hash(const uint8 *p, size_t n)
{
   const uint64_t *q = (const uint64_t *)p;
   uint64_t h = 1469598103934665603ULL;
   for(size_t i = 0; i < n / 8; i++) h = (h ^ q[i]) * 1099511628211ULL;
   return h;
}

static void take(snap_t *s)
{
   memset(s, 0, sizeof *s);
   for(int r = 1; r <= 14; r++) if(r != 10) s->r[r - 1] = v30mz_get_reg(r);
   s->flags = v30mz_get_reg(10) & 0x0FD5;   /* the defined flag bits */
   s->eo = vckit_v30.eo ^ (vckit_v30.ea << 4);
   s->icount = v30mz_ICount;
   s->ts = v30mz_timestamp;
   s->ram = hash(wsRAM, sizeof wsRAM);
   s->sram = hash(sram, sizeof sram);
   s->tc = hash(wsTCacheUpdate, 512) ^ (hash(wsTCacheUpdate2, 512) << 1);
   s->logh = log_hash;
   s->logn = log_n;
}

static const char *rname[14] = { "PC","AW","CW","DW","BW","SP","BP","IX","IY","FL","DS1","PS","SS","DS0" };

static void show(const char *tag, const snap_t *s)
{
   printf("  %s:", tag);
   for(int r = 0; r < 14; r++) if(r != 9) printf(" %s=%04x", rname[r], s->r[r]);
   printf(" F=%03x EO=%04x IC=%d TS=%u ram=%016llx sram=%016llx tc=%016llx log=%u/%016llx\n", s->flags, s->eo, s->icount, s->ts,
          (unsigned long long)s->ram, (unsigned long long)s->sram, (unsigned long long)s->tc, s->logn, (unsigned long long)s->logh);
}

static int chunks_n = 3000;
static int step_mode;   /* STEP=1: every run is 1 cycle, so one instruction: finds the first one that differs */
static snap_t *ref;
static int *chunk_cyc;
static uint32 *chunk_irq;

/* mode 0: C core, record; 1: assembly core, compare; 2: C core again up to stop_at */
static int run(uint32 seed, int mode, int stop_at)
{
   vckit_v30_asm = mode == 1;
   init_world(seed);
   uint32 r2 = seed * 7919u + 1;
   for(int c = 0; c < chunks_n; c++)
   {
      if(mode == 0)
      {
         r2 ^= r2 << 13; r2 ^= r2 >> 17; r2 ^= r2 << 5;
         chunk_cyc[c] = step_mode ? 1 : 1 + r2 % 48;
         chunk_irq[c] = (r2 >> 8) % 64 == 0 ? (1 | (r2 & 0x3C) << 8) : (r2 >> 8) % 64 == 1 ? 2 : 0;
      }
      if(chunk_irq[c] & 1) { IOn_Cache = true; IVector_Cache = (chunk_irq[c] >> 8) & 0x3C; }
      if(chunk_irq[c] & 2) IOn_Cache = false;
      v30mz_execute(chunk_cyc[c]);
      snap_t s;
      take(&s);
      if(mode == 0)
         ref[c] = s;
      else if(mode == 1 && memcmp(&s, &ref[c], sizeof s))
      {
         printf("seed %u: differs after chunk %d (cycles %d)\n", seed, c, chunk_cyc[c]);
         if(c)
         {
            show("before ", &ref[c - 1]);
            uint32 a = (ref[c - 1].r[11] << 4) + ref[c - 1].r[0];
            uint8 *pg = vckit_rom_page[(a >> 16) & 15];
            printf("  code at %05x:", a & 0xFFFFF);
            for(int i = 0; i < 8; i++) printf(" %02x", pg ? pg[(a + i) & 0xFFFF] : sram[(a + i) & 0xFFFF]);
            printf("\n");
         }
         show("C      ", &ref[c]);
         show("asm    ", &s);
         printf("  asm's last events:\n");
         for(unsigned i = log_n > 8 ? log_n - 8 : 0; i < log_n; i++) printf("    %s\n", log_last[i & 7]);
         return c;
      }
      if(c == stop_at)
      {
         printf("  C's last events:\n");
         for(unsigned i = log_n > 8 ? log_n - 8 : 0; i < log_n; i++) printf("    %s\n", log_last[i & 7]);
         return c;
      }
   }
   return -1;
}

int main(int argc, char **argv)
{
   uint32 first = argc > 1 ? strtoul(argv[1], 0, 0) : 1;
   uint32 count = argc > 2 ? strtoul(argv[2], 0, 0) : 100;
   if(argc > 3) chunks_n = atoi(argv[3]);
   step_mode = getenv("STEP") && atoi(getenv("STEP"));
   ref = calloc(chunks_n, sizeof *ref);
   chunk_cyc = calloc(chunks_n, sizeof *chunk_cyc);
   chunk_irq = calloc(chunks_n, sizeof *chunk_irq);
   int bad = 0;
   unsigned long long total = 0, insn_all = 0, insn_c = 0;
   for(uint32 seed = first; seed < first + count; seed++)
   {
      unsigned n0 = vckit_cnt_insn;
      run(seed, 0, -1);
      total += ref[chunks_n - 1].ts;
      unsigned n1 = vckit_cnt_insn;
      int c = run(seed, 1, -1);
      insn_all += n1 - n0;
      insn_c += vckit_cnt_insn - n1;
      if(c >= 0)
      {
         bad++;
         run(seed, 2, c);   /* the C core's events up to that point, for comparison */
         if(bad >= 5) break;
      }
   }
   printf("%u seeds, %d differ (%llu V30 cycles, %llu instructions run per core; the assembly core handed %.1f%% to C)\n",
          count, bad, total, insn_all, insn_all ? 100.0 * insn_c / insn_all : 0.0);
   return bad != 0;
}
