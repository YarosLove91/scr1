/*
 * Reproducer for SCR1 issue #81:
 *   The MISC-MEM branch of scr1_pipe_idu.sv raises an illegal instruction
 *   exception (mcause = 2) for FENCE/FENCE.I encodings with nonzero
 *   reserved fields (fm/rs1/rd for FENCE, imm[31:0]/rs1/rd for FENCE.I).
 *   Per the unprivileged spec these fields are reserved and shall be
 *   ignored; FENCE.TSO (fm = 1000) is emitted by real toolchains.
 *
 * The test installs a trap handler that counts illegal-instruction traps
 * and skips the offending instruction, then executes architecturally
 * legal FENCE/FENCE.I variants.
 *
 * Exit code 0 => no unexpected traps (correct RTL);
 *           1 => bug reproduced (traps on reserved-field encodings).
 */

#define SIM_PRINT (*(volatile unsigned char *)0xF0000000u)

static void putc_(unsigned char c) { SIM_PRINT = c; }
static void puts_(const char *s) { while (*s) putc_((unsigned char)*s++); }

static void puthex(unsigned v)
{
    static const char h[] = "0123456789abcdef";
    char b[8];
    int i;
    for (i = 0; i < 8; ++i) { b[7 - i] = h[v & 0xF]; v >>= 4; }
    for (i = 0; i < 8; ++i) putc_((unsigned char)b[i]);
}

volatile unsigned trap_count;
volatile unsigned last_mcause;

/*
 * SCR1 mtvec base is 64-byte aligned (bits [5:0] are hardwired zero), but
 * trap_entry in crt.S has no alignment guarantee. Provide an aligned
 * trampoline that jumps to it; trap_entry saves all registers, calls
 * handle_trap(mcause, mepc, sp), restores and mret's.
 */
__asm__(
    ".section .text.trap_trampoline, \"ax\"\n"
    ".balign 64\n"
    ".globl aligned_trap_entry\n"
    "aligned_trap_entry:\n"
    "    j trap_entry\n"
);

/*
 * Overrides the weak handle_trap from crt.S. Called from trap_entry with
 * a0 = mcause, a1 = mepc, a2 = sp; all registers are saved/restored by
 * trap_entry, so this may be plain C.
 */
void handle_trap(unsigned long mcause, unsigned long mepc, unsigned long sp)
{
    (void)sp;
    last_mcause = (unsigned)mcause;
    trap_count++;
    /* skip the faulting 4-byte MISC-MEM instruction and resume */
    __asm__ volatile ("csrw mepc, %0" :: "r"(mepc + 4));
}

/* FENCE  = imm[31:28]=fm imm[27:24]=pred imm[23:20]=succ rs1 rd opcode=0x0F funct3=0
 * FENCE.I = imm[31:20]    rs1             rd              opcode=0x0F funct3=1
 */
#define FENCE_WORD(fm, pred, succ, rs1, rd) \
    ((unsigned)(((fm) << 28) | ((pred) << 24) | ((succ) << 20) | \
                ((rs1) << 15) | ((rd) << 7) | 0x0F))
#define FENCEI_WORD(imm, rs1, rd) \
    ((unsigned)((((imm) & 0xFFF) << 20) | ((rs1) << 15) | ((rd) << 7) | 0x100F))

#define RUN_INSN(word) \
    do { \
        __asm__ volatile (".word %0" :: "i"(word)); \
        variants++; \
    } while (0)

int main(void)
{
    unsigned variants = 0;

    trap_count  = 0;
    last_mcause = 0;

    /* route exceptions through the 64B-aligned trampoline to trap_entry */
    __asm__ volatile ("la t0, aligned_trap_entry\n\t"
                      "csrw mtvec, t0" ::: "t0");

    /* --- control variants: legal even on the buggy RTL --- */
    RUN_INSN(FENCE_WORD(0, 0, 0, 0, 0));        /* fence                */
    RUN_INSN(FENCE_WORD(0, 3, 3, 0, 0));        /* fence rw, rw         */
    RUN_INSN(FENCEI_WORD(0, 0, 0));             /* fence.i              */

    /* --- variants with reserved fields set: must NOT trap --- */
    RUN_INSN(FENCE_WORD(8, 3, 3, 0, 0));        /* fence.tso            */
    RUN_INSN(FENCE_WORD(1, 0, 0, 0, 0));        /* reserved fm          */
    RUN_INSN(FENCE_WORD(0, 0, 0, 1, 2));        /* nonzero rs1, rd      */
    RUN_INSN(FENCE_WORD(0xF, 0xF, 0xF, 31, 31));/* all fields ones      */
    RUN_INSN(FENCEI_WORD(0x123, 1, 1));         /* fence.i imm/rs1/rd   */
    RUN_INSN(FENCEI_WORD(0xFFF, 31, 31));       /* fence.i all ones     */

    puts_("fence_reserved: executed ");
    puthex(variants);
    puts_(" variants, traps = ");
    puthex(trap_count);
    puts_(", last mcause = ");
    puthex(last_mcause);
    putc_('\n');

    if (trap_count != 0) {
        puts_("BUG #81 reproduced: trap on FENCE/FENCE.I reserved fields\n");
        return 1;
    }
    puts_("OK: no unexpected traps\n");
    return 0;
}
