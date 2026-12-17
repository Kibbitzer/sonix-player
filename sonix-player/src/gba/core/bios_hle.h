/* Project-authored HLE BIOS (clean-room, from the public GBATEK spec).
 * No Nintendo BIOS code or data. Used only when no real user BIOS is
 * loaded (see gbacore.cpp); with a real BIOS the SWI path stays 0x08.
 * Included after common.h (needs u32/reg declarations).
 */
#ifndef BIOS_HLE_H
#define BIOS_HLE_H

/* Return flags of bios_hle_swi(). */
#define BIOS_HLE_HALTED   0x01  /* CPU halted; caller enters halt loop */
#define BIOS_HLE_REDIRECT 0x02  /* SoftReset: reg[REG_PC]/CPSR changed */
#define BIOS_HLE_MEMWROTE 0x04  /* RAM written; dynarec must flush */

extern int bios_hle_enabled;

/* real_bios_present != 0: HLE off. Otherwise: HLE on and the IRQ
 * trampoline is written into bios_rom[0x18]. Must run before the
 * dynarec emitter translates anything at 0x18 (facade init does). */
void bios_hle_init(int real_bios_present);

/* Runs one BIOS SWI on reg[] (r0..r3 inputs, results back in reg[]).
 * Caller must preset reg[REG_PC] to the return address (the next guest
 * instruction); SoftReset overwrites it. CPSR flags are preserved
 * except SoftReset mode switch and IntrWait's IME=1. Sets
 * reg[REG_SAVE4] to an approximate cycle cost for the dynarec stub. */
u32 bios_hle_swi(u32 swinum);

/* Called when an IRQ is raised to 0x18: ORs (IE&IF) into the BIOS
 * interrupt flags word at 0x03007FF8, before the handler acks IF. */
void bios_hle_irq_raised(void);

/* SWI number from the raw immediate (ARM: bits 16-23, with a low-byte
 * fallback for `swi n` assemblers; Thumb: the 8-bit immediate). */
static inline u32 bios_hle_swi_num(u32 imm, u32 imm_is_8bit)
{
  u32 n;
  if (imm_is_8bit)
    return imm & 0xFF;
  n = (imm >> 16) & 0xFF;
  if (n == 0 && imm != 0 && (imm & 0xFF) != 0 && (imm >> 8) == 0)
    n = imm & 0xFF;
  return n;
}

#endif /* BIOS_HLE_H */
