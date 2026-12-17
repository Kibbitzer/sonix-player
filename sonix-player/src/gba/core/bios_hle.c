/* Project-authored HLE BIOS, clean-room from the public GBATEK SWI
 * spec. No Nintendo BIOS code or data is included. Runs only when no
 * user BIOS is loaded (bios_hle_init); see PATCHES.md.
 *
 * Memory access goes through the core helpers (execute_load/store
 * equivalents: read_memory8/16/32, write_memory8/16/32) so region
 * mirrors, IO side effects and open-bus behaviour stay in the core.
 * Decompression loops are bounded by the header destination size
 * (max 0xFFFFFF) yet always advance the destination, so a corrupt
 * stream cannot hang the host; reads wrap through the core helpers.
 */

#include "common.h"
#include "bios_hle.h"
#include <stdio.h>
#include <string.h>

int bios_hle_enabled = 0;

#define BIOS_IRQ_FLAGS_ADDR 0x03007FF8u
#define BIOS_IRQ_HANDLER_ADDR 0x03007FFCu

/* Non-zero SWI numbers logged once (unknown/unimplemented sound
 * driver calls return safely as no-ops). */
static unsigned char hle_logged[256];
static u32 hle_work;    /* rough bytes touched, for cycle estimate */
static u32 hle_flags;   /* BIOS_HLE_* accumulator for this call */

static u32 hle_rd8(u32 addr) { return read_memory8(addr); }
static u32 hle_rd16(u32 a) { return read_memory16(a); }
static u32 hle_rd32(u32 a) { return read_memory32(a); }

static void hle_wr8(u32 addr, u32 value)
{
  if ((addr >> 24) == 0x02 || (addr >> 24) == 0x03)
    hle_flags |= BIOS_HLE_MEMWROTE;
  hle_work += 1;
  write_memory8(addr, (u8)value);
}

static void hle_wr16(u32 addr, u32 value)
{
  if ((addr >> 24) == 0x02 || (addr >> 24) == 0x03)
    hle_flags |= BIOS_HLE_MEMWROTE;
  hle_work += 2;
  write_memory16(addr, (u16)value);
}

static void hle_wr32(u32 addr, u32 value)
{
  if ((addr >> 24) == 0x02 || (addr >> 24) == 0x03)
    hle_flags |= BIOS_HLE_MEMWROTE;
  hle_work += 4;
  write_memory32(addr, value);
}

static u32 intr_flags(void) { return hle_rd32(BIOS_IRQ_FLAGS_ADDR); }
static void set_intr_flags(u32 v) { hle_wr32(BIOS_IRQ_FLAGS_ADDR, v); }

/* IRQ entry trampoline at BIOS 0x18, hand-assembled original:
 *   stmfd sp!, {r0-r3, r12, lr}
 *   mov   r12, #0x03000000
 *   add   r12, r12, #0x7000         ; 0x03007000
 *   ldr   r12, [r12, #0xFFC]        ; user handler at 0x03007FFC
 *   cmp   r12, #0
 *   beq   .Lcleanup                 ; no handler: back out
 *   mov   r0, #0x04000000
 *   add   r0, r0, #0x200            ; REG_IE
 *   ldrh  r1, [r0]                  ; IE
 *   ldrh  r0, [r0, #2]              ; IF; r0 = IE&IF pending mask
 *   and   r0, r0, r1                ; (the BIOS dispatcher passes it)
 *   mov   lr, pc
 *   bx    r12
 * .Lcleanup:
 *   ldmfd sp!, {r0-r3, r12, lr}
 *   subs  pc, lr, #4                ; CPSR restored from SPSR_irq
 * Written little-endian (host and the MIPS target are both LE). */
static const u32 irq_trampoline[15] = {
  0xE92D500Fu, /* stmfd sp!, {r0-r3, r12, lr} */
  0xE3A0C403u, /* mov r12, #0x03000000 */
  0xE28CCA07u, /* add r12, r12, #0x7000 */
  0xE59CCFFCu, /* ldr r12, [r12, #0xFFC] */
  0xE35CC000u, /* cmp r12, #0 */
  0x0A000006u, /* beq cleanup */
  0xE3A00301u, /* mov r0, #0x04000000 */
  0xE2800C02u, /* add r0, r0, #0x200 */
  0xE1D010B0u, /* ldrh r1, [r0] */
  0xE1D000B2u, /* ldrh r0, [r0, #2] */
  0xE0100001u, /* and r0, r0, r1 */
  0xE1A0E00Fu, /* mov lr, pc */
  0xE12FFF1Cu, /* bx r12 */
  0xE8BD500Fu, /* ldmfd sp!, {r0-r3, r12, lr} */ /* cleanup */
  0xE25EF004u, /* subs pc, lr, #4 */
};

void bios_hle_init(int real_bios_present)
{
  if (real_bios_present) {
    bios_hle_enabled = 0;
    return;
  }
  bios_hle_enabled = 1;
  memset(&bios_rom[0x18], 0, sizeof(irq_trampoline));
  memcpy(&bios_rom[0x18], irq_trampoline, sizeof(irq_trampoline));
}

void bios_hle_irq_raised(void)
{
  u32 mask;
  if (!bios_hle_enabled)
    return;
  mask = (u32)read_ioreg(REG_IE) & (u32)read_ioreg(REG_IF);
  if (mask)
    set_intr_flags(intr_flags() | mask);
}

/* Integer sqrt, floor. */
static u32 isqrt32(u32 v)
{
  u32 r = 0;
  u32 bit = 1u << 30;
  while (bit > v)
    bit >>= 2;
  while (bit) {
    if (v >= r + bit) {
      v -= r + bit;
      r = (r >> 1) + bit;
    } else {
      r >>= 1;
    }
    bit >>= 2;
  }
  return r;
}

/* atan for double, no libm: range-reduce with the half-angle identity
 * atan(x) = 2*atan(x / (1+sqrt(1+x^2))) down to |x| <= 0.25, then a
 * Taylor series. Inputs in .14 fixed point are far inside its range. */
static double d_sqrt(double x)
{
  double g;
  int i;
  if (x <= 0.0)
    return 0.0;
  g = x > 1.0 ? x : 1.0;
  for (i = 0; i < 10; i++)
    g = 0.5 * (g + x / g);
  return g;
}

static double d_atan_pos(double x)
{
  double x2, term, sum;
  int i, n = 0, sign = 1;
  while (x > 0.25) {
    x = x / (1.0 + d_sqrt(1.0 + x * x));
    n++;
  }
  x2 = x * x;
  term = x;
  sum = 0.0;
  for (i = 1; i <= 13; i += 2) {
    sum += sign * term / (double)i;
    term *= x2;
    sign = -sign;
  }
  while (n-- > 0)
    sum *= 2.0;
  return sum;
}

/* v is a signed .14 fixed-point value; result is atan(v) in .14. */
static s32 atan_fp14(s32 v)
{
  const double pi_over_2 = 1.5707963267948966;
  double x = (double)v / 16384.0;
  double a;
  if (x < 0.0)
    a = -d_atan_pos(-x);
  else if (x > 1.0)
    a = pi_over_2 - d_atan_pos(1.0 / x);
  else
    a = d_atan_pos(x);
  return (s32)(a * 16384.0 + (a >= 0.0 ? 0.5 : -0.5));
}

static s32 atan2_fp14(s32 yv, s32 xv)
{
  const double pi = 3.141592653589793;
  double x = (double)xv / 16384.0;
  double y = (double)yv / 16384.0;
  double a;
  if (x > 0.0)
    a = y < 0.0 ? -d_atan_pos(-y / x) : d_atan_pos(y / x);
  else if (x < 0.0)
    a = y < 0.0 ? -(pi - d_atan_pos(-y / -x)) : pi - d_atan_pos(y / -x);
  else
    a = y < 0.0 ? -pi / 2.0 : pi / 2.0;
  return (s32)(a * 16384.0 + (a >= 0.0 ? 0.5 : -0.5));
}

static void do_div(s32 num, s32 den)
{
  s32 quot, rem;
  if (den == 0) {
    /* BIOS divide-by-zero behaviour (never loop like the hardware
     * routine would): quotient -1, remainder the dividend. */
    quot = -1;
    rem = num;
  } else {
    quot = num / den;
    rem = num % den;
  }
  reg[0] = (u32)quot;
  reg[1] = (u32)rem;
  reg[3] = (u32)(quot < 0 ? -(s64)quot : (s64)quot);
}

static void do_intr_wait(u32 clear_first, u32 mask)
{
  u32 flags = intr_flags();
  if (clear_first) {
    flags &= ~mask;
    set_intr_flags(flags);
  }
  if ((flags & mask) == 0) {
    /* The BIOS enables interrupts for the wait (IME=1); the halt wake
     * in check_and_raise_interrupts also ignores IME/CPSR-I while
     * halted, so this wakes on the waited-for source. */
    write_ioreg(REG_IME, 1);
    reg[CPU_HALT_STATE] = CPU_HALT;
    hle_flags |= BIOS_HLE_HALTED;
  }
  set_intr_flags(intr_flags() & ~mask);
}

static void do_register_ram_reset(u32 flags)
{
  u32 addr, i;
  if (flags == 0)
    flags = 0xFF;
  if (flags & 0x01) { /* EWRAM 256 KB */
    memset(ewram, 0, 0x40000);
    hle_flags |= BIOS_HLE_MEMWROTE;
    hle_work += 0x40000;
  }
  if (flags & 0x02) { /* IWRAM 32 KB */
    memset(&iwram[0x8000], 0, 0x8000);
    hle_flags |= BIOS_HLE_MEMWROTE;
    hle_work += 0x8000;
  }
  if (flags & 0x04) /* palette RAM */
    for (i = 0; i < 512; i++)
      hle_wr16(0x05000000u + i * 2, 0);
  if (flags & 0x08) /* VRAM 96 KB */
    for (addr = 0x06000000u; addr < 0x06018000u; addr += 4)
      hle_wr32(addr, 0);
  if (flags & 0x10) /* OAM RAM */
    for (i = 0; i < 512; i++)
      hle_wr16(0x07000000u + i * 2, 0);
  if (flags & 0x20) /* SIO registers 0x120-0x13F */
    for (addr = 0x04000120u; addr < 0x04000140u; addr += 2)
      hle_wr16(addr, 0);
  if (flags & 0x40) /* sound registers 0x060-0x0BF */
    for (addr = 0x04000060u; addr < 0x040000C0u; addr += 2)
      hle_wr16(addr, 0);
  if (flags & 0x80) { /* all other IO registers */
    for (addr = 0x04000000u; addr < 0x04000200u; addr += 2)
      hle_wr16(addr, 0);
    /* Forced blank stays set after a full IO reset (reset value). */
    hle_wr16(0x04000000u, (u32)read_ioreg(REG_DISPCNT) | 0x80u);
  }
}

static void do_cpu_set(u32 ctrl, int fast)
{
  u32 src = reg[0], dst = reg[1];
  u32 i, count;
  int word = fast ? 1 : ((ctrl >> 24) & 1);
  int fill = (ctrl >> 26) & 1;
  int src_fixed = fast ? 0 : ((ctrl >> 25) & 1);
  u32 size = word ? 4 : 2;
  u32 value = 0;

  if (fast)
    count = ((ctrl & 0xFFFFFu) + 1) * 8u; /* words, in units of 8 */
  else
    count = (ctrl & 0x1FFFFFu) + 1;       /* units, minus-one encoded */
  if (fill)
    value = word ? hle_rd32(src) : hle_rd16(src);
  for (i = 0; i < count; i++) {
    u32 v = fill ? value
                 : (word ? hle_rd32(src + (src_fixed ? 0 : i * size))
                         : hle_rd16(src + (src_fixed ? 0 : i * size)));
    if (word)
      hle_wr32(dst + i * size, v);
    else
      hle_wr16(dst + i * size, v);
  }
}

/* Output writer for the decompressors. The VRAM variants must emit
 * 16-bit stores: byte stores to VRAM (16-bit bus) duplicate the byte
 * across the halfword in this core, as on hardware. Bytes are
 * buffered in pairs and flushed as little-endian halfwords, which
 * yields the identical byte stream for even/odd lengths. */
typedef struct {
  u32 dst;
  u32 logical;   /* produced byte count (loop bound) */
  u32 physical;  /* flushed byte count */
  u32 pending;
  int vram16;
  int has;
} outwr_type;

static void outwr_init(outwr_type *o, u32 dst, int vram16)
{
  o->dst = dst;
  o->logical = 0;
  o->physical = 0;
  o->pending = 0;
  o->vram16 = vram16;
  o->has = 0;
}

static void outwr_byte(outwr_type *o, u32 v)
{
  o->logical += 1;
  if (!o->vram16) {
    hle_wr8(o->dst + o->physical, v);
    o->physical += 1;
    return;
  }
  if (!o->has) {
    o->pending = v & 0xFF;
    o->has = 1;
    return;
  }
  hle_wr16(o->dst + o->physical, o->pending | ((v & 0xFF) << 8));
  o->physical += 2;
  o->has = 0;
}

static void outwr_flush(outwr_type *o)
{
  if (o->has) {
    hle_wr16(o->dst + o->physical, o->pending);
    o->physical += 1;
    o->has = 0;
  }
}

/* Logical byte already produced (for LZ77 back-references). */
static u32 outwr_read(outwr_type *o, u32 pos)
{
  if (o->vram16 && o->has && pos == o->physical)
    return o->pending;
  return hle_rd8(o->dst + pos);
}

static void do_lz77(int vram16)
{
  u32 src = reg[0];
  u32 size = (hle_rd32(src) >> 8) & 0xFFFFFFu;
  u32 sp = src + 4;
  outwr_type out;
  outwr_init(&out, reg[1], vram16);

  while (out.logical < size) {
    u32 flag = hle_rd8(sp++);
    int bit;
    for (bit = 7; bit >= 0 && out.logical < size; bit--) {
      if (((flag >> bit) & 1) == 0) {
        outwr_byte(&out, hle_rd8(sp++));
      } else {
        u32 b0 = hle_rd8(sp++);
        u32 b1 = hle_rd8(sp++);
        u32 len = ((b0 >> 4) & 0xF) + 3;
        u32 disp = (((b0 & 0xF) << 8) | b1) + 1;
        u32 i;
        for (i = 0; i < len && out.logical < size; i++) {
          u32 v = disp == 0 ? 0 : outwr_read(&out, out.logical - disp);
          outwr_byte(&out, v);
        }
      }
    }
  }
  outwr_flush(&out);
}

static void do_huff(void)
{
  u32 src = reg[0], dst = reg[1];
  u32 size = (hle_rd32(src) >> 8) & 0xFFFFFFu;
  u32 sp = src + 4;
  u32 tree_bytes = (hle_rd8(sp++) + 1) * 2;
  u32 tree = sp;
  u32 node = 0; /* byte offset into the tree */
  u32 dp = 0;
  u32 bitbuf = 0;
  int bitcount = 0;
  unsigned guard = 0;

  sp += tree_bytes;
  while (dp < size && guard++ < size * 64u + 4096u) {
    u32 bit, nd;
    u8 nodebyte;
    if (node >= tree_bytes)
      break;
    if (bitcount == 0) {
      bitbuf = hle_rd8(sp++);
      bitcount = 8;
    }
    bit = (bitbuf >> 7) & 1;
    bitbuf <<= 1;
    bitcount--;
    nodebyte = (u8)hle_rd8(tree + node);
    if (bit == 0) {
      if (nodebyte & 0x80) {
        hle_wr8(dst + dp++, hle_rd8(tree + node + 1));
        node = 0;
      } else {
        node += 1;
      }
    } else {
      nd = ((nodebyte & 0x3F) << 1) + 2;
      if (nodebyte & 0x40) {
        hle_wr8(dst + dp++, hle_rd8(tree + node + nd));
        node = 0;
      } else {
        node += nd;
      }
    }
  }
}

static void do_rl(int vram16)
{
  u32 src = reg[0];
  u32 size = (hle_rd32(src) >> 8) & 0xFFFFFFu;
  u32 sp = src + 4;
  outwr_type out;
  outwr_init(&out, reg[1], vram16);

  while (out.logical < size) {
    u32 flag = hle_rd8(sp++);
    u32 i, len;
    if (flag & 0x80) {
      u32 v;
      len = (flag & 0x7F) + 3;
      v = hle_rd8(sp++);
      for (i = 0; i < len && out.logical < size; i++)
        outwr_byte(&out, v);
    } else {
      len = (flag & 0x7F) + 1;
      for (i = 0; i < len && out.logical < size; i++)
        outwr_byte(&out, hle_rd8(sp++));
    }
  }
  outwr_flush(&out);
}

static void hle_log_once(u32 swinum)
{
  if (!hle_logged[swinum & 0xFF]) {
    hle_logged[swinum & 0xFF] = 1;
    fprintf(stderr, "gba hle: SWI 0x%02x not implemented, returning\n",
            swinum & 0xFF);
  }
}

u32 bios_hle_swi(u32 swinum)
{
  u32 src, dst, i;

  hle_flags = 0;
  hle_work = 0;
  reg[REG_SAVE4] = 0;
  swinum &= 0xFF;

  switch (swinum) {
  case 0x00: { /* SoftReset: jump to the entry point, no return. */
    u32 marker = hle_rd16(0x03007FFAu);
    for (i = 0x03007E00u; i < 0x03008000u; i += 4)
      hle_wr32(i, 0);
    REG_MODE(MODE_IRQ)[5] = 0x03007FA0u;
    REG_MODE(MODE_SUPERVISOR)[5] = 0x03007FE0u;
    REG_MODE(MODE_SYSTEM)[5] = 0x03007F00u;
    reg[REG_CPSR] = (reg[REG_CPSR] & ~0x3Fu) | MODE_SYSTEM | 0x80u;
    set_cpu_mode(MODE_SYSTEM);
    reg[CPU_HALT_STATE] = CPU_ACTIVE;
    reg[REG_PC] = marker != 0 ? 0x02000000u : 0x08000000u;
    hle_flags |= BIOS_HLE_REDIRECT;
    break;
  }
  case 0x01: /* RegisterRamReset */
    do_register_ram_reset(reg[0]);
    break;
  case 0x02: /* Halt */
    reg[CPU_HALT_STATE] = CPU_HALT;
    hle_flags |= BIOS_HLE_HALTED;
    break;
  case 0x03: /* Sleep (Stop-mode approximation) */
    reg[CPU_HALT_STATE] = CPU_STOP;
    hle_flags |= BIOS_HLE_HALTED;
    break;
  case 0x04: /* IntrWait: r0 = clear-first flag, r1 = mask */
    do_intr_wait(reg[0] != 0, reg[1]);
    break;
  case 0x05: /* VBlankIntrWait == IntrWait(1, 1), ignores registers */
    do_intr_wait(1, 1);
    break;
  case 0x06: /* Div: r0/r1 -> r0 quot, r1 rem, r3 |quot| */
    do_div((s32)reg[0], (s32)reg[1]);
    break;
  case 0x07: /* DivArm: operands swapped */
    do_div((s32)reg[1], (s32)reg[0]);
    break;
  case 0x08: /* Sqrt */
    reg[0] = isqrt32(reg[0]);
    break;
  case 0x09: /* ArcTan (.14 in/out) */
    reg[0] = (u32)atan_fp14((s32)reg[0]);
    break;
  case 0x0A: /* ArcTan2: r0=x, r1=y (.14) */
    reg[0] = (u32)atan2_fp14((s32)reg[1], (s32)reg[0]);
    break;
  case 0x0B: /* CpuSet */
    do_cpu_set(reg[2], 0);
    break;
  case 0x0C: /* CpuFastSet */
    do_cpu_set(reg[2], 1);
    break;
  case 0x0D: /* GetBiosChecksum */
    reg[0] = 0xBAAE187Fu;
    break;
  case 0x0E: { /* BgAffineSet: 20-byte src, 16-byte dst entries */
    u32 s = reg[0], d = reg[1], count = reg[2], e;
    for (e = 0; e < count; e++, s += 20, d += 16) {
      s32 refx = (s32)hle_rd32(s + 0);
      s32 refy = (s32)hle_rd32(s + 4);
      s32 startx = (s16)hle_rd16(s + 8);
      s32 starty = (s16)hle_rd16(s + 10);
      s32 pa = (s16)hle_rd16(s + 12);
      s32 pb = (s16)hle_rd16(s + 14);
      s32 pc = (s16)hle_rd16(s + 16);
      s32 pd = (s16)hle_rd16(s + 18);
      s64 dx = ((s64)pa * startx + (s64)pb * starty) << 4;
      s64 dy = ((s64)pc * startx + (s64)pd * starty) << 4;
      hle_wr16(d + 0, (u32)pa);
      hle_wr16(d + 2, (u32)pb);
      hle_wr16(d + 4, (u32)pc);
      hle_wr16(d + 6, (u32)pd);
      hle_wr32(d + 8, (u32)(refx - (s32)dx));
      hle_wr32(d + 12, (u32)(refy - (s32)dy));
    }
    break;
  }
  case 0x0F: { /* ObjAffineSet: copy PA..PD into OAM slots */
    u32 s = reg[0], d = reg[1], count = reg[2], e;
    u32 stride = reg[3] ? 32 : 8;
    u32 off[4] = {0, 2, 4, 6};
    if (reg[3])
      off[0] = 6, off[1] = 14, off[2] = 22, off[3] = 30;
    for (e = 0; e < count; e++, s += 20, d += stride) {
      int k;
      for (k = 0; k < 4; k++)
        hle_wr16(d + off[k], hle_rd16(s + (u32)k * 2));
    }
    break;
  }
  case 0x10: { /* BitUnPack */
    u32 sp = reg[0], dp = reg[1], ctrl = reg[2];
    u32 slen = hle_rd16(ctrl + 0);
    u32 sbits = hle_rd16(ctrl + 2);
    u32 dbits = hle_rd16(ctrl + 4);
    u32 off = hle_rd8(ctrl + 6) & 31;
    u32 zero_fill = hle_rd8(ctrl + 7) != 0;
    u32 src_bits_total, units, u, outbuf = 0, outbits = off, bitpos = 0;
    if (sbits < 1 || sbits > 32 || dbits < 1 || dbits > 32)
      break;
    src_bits_total = slen * 8;
    units = src_bits_total / sbits;
    for (u = 0; u < units; u++) {
      u32 v = 0, b;
      for (b = 0; b < sbits; b++, bitpos++) {
        u32 bit = (hle_rd8(sp + (bitpos >> 3)) >> (bitpos & 7)) & 1;
        v |= bit << b;
      }
      if (zero_fill && v == 0)
        v = dbits == 32 ? 0xFFFFFFFFu : ((1u << dbits) - 1u);
      outbuf |= v << outbits;
      outbits += dbits;
      while (outbits >= 8) {
        hle_wr8(dp++, outbuf & 0xFF);
        outbuf >>= 8;
        outbits -= 8;
      }
    }
    while (outbits > 0) {
      hle_wr8(dp++, outbuf & 0xFF);
      outbuf >>= 8;
      outbits -= 8;
    }
    break;
  }
  case 0x11:
  case 0x12: /* LZ77UnCompWram/Vram */
    do_lz77(swinum == 0x12);
    break;
  case 0x13: /* HuffUnComp */
    do_huff();
    break;
  case 0x14:
  case 0x15: /* RLUnCompWram/Vram */
    do_rl(swinum == 0x15);
    break;
  case 0x16:
  case 0x17: { /* Diff8bitUnFilterWram/Vram */
    u32 size, prev = 0;
    outwr_type out;
    src = reg[0];
    size = (hle_rd32(src) >> 8) & 0xFFFFFFu;
    outwr_init(&out, reg[1], swinum == 0x17);
    for (i = 0; i < size; i++) {
      u32 v = (hle_rd8(src + 4 + i) + prev) & 0xFF;
      outwr_byte(&out, v);
      prev = v;
    }
    outwr_flush(&out);
    break;
  }
  case 0x18:
  case 0x19: { /* Diff16bitUnFilterWram/Vram */
    u32 size, prev = 0;
    src = reg[0];
    dst = reg[1];
    size = (hle_rd32(src) >> 8) & 0xFFFFFFu;
    for (i = 0; i < size; i += 2) {
      u32 v = (hle_rd16(src + 4 + i) + prev) & 0xFFFF;
      hle_wr16(dst + i, v);
      prev = v;
    }
    break;
  }
  case 0x1A: { /* SoundBias: r0 = 0..10 bias level */
    u32 io = (u32)read_ioreg(0x44); /* 0x04000088 */
    io = (io & ~0x1Eu) | ((reg[0] & 0xFu) << 1);
    hle_wr16(0x04000088u, io);
    break;
  }
  default:
    /* 0x1B-0x27 Nintendo sound-driver SWIs and everything else:
     * safe no-op return to the next instruction. */
    hle_log_once(swinum);
    break;
  }

  reg[REG_SAVE4] = hle_work / 2 + 32;
  return hle_flags;
}
