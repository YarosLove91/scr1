/*
 * Reproducer for SCR1 issue #87:
 *   In scr1_pipe_csr.sv the csr_mcycle_hi_next / csr_minstret_hi_next
 *   update muxes take the pre-incremented hi half (csr_*_hi_new) in the
 *   CSR-write branch csr_*_upd[1], so every write to mcycleh/minstreth
 *   adds 0x100 to the low 32 bits of the counter (internal 64-bit counter
 *   is split lo=[7:0] / hi=[63:8]). Per the privileged spec a write to
 *   mcycleh/minstreth changes only bits 63:32 and must leave bits 31:0
 *   untouched.
 *
 * Method: read the low half, write the high half with a known pattern,
 * read the low half again. Healthy RTL: delta = instructions/cycles
 * elapsed between the reads (a few units). Buggy RTL: delta ~ 0x100.
 *
 * Companion to sim/tests/mcycle (issue #80: low-half write spuriously
 * increments the high half when counter[31:8] == 0xFFFFFF).
 *
 * Exit code 0 => correct; 1 => bug reproduced.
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

#define CSR_RD(name) ({ unsigned long v; __asm__ volatile ("csrr %0, " #name : "=r"(v)); v; })
#define CSR_WR(name, v) __asm__ volatile ("csrw " #name ", %0" :: "rK"((unsigned long)(v)))

/* Healthy delta between two low-half reads is a handful of cycles /
 * retired instructions; the bug adds exactly 0x100. */
#define DELTA_THRESHOLD 0x80u

int main(void)
{
    unsigned fail = 0;
    unsigned long lo1, lo2, hi, delta;

    /* --- minstret / minstreth: deterministic retired-instruction counter --- */
    CSR_WR(minstreth, 0);
    CSR_WR(minstret, 0);

    lo1 = CSR_RD(minstret);
    CSR_WR(minstreth, 0xA5A5A5A5);
    lo2 = CSR_RD(minstret);
    hi  = CSR_RD(minstreth);
    delta = lo2 - lo1;

    puts_("minstret: lo1="); puthex((unsigned)lo1);
    puts_(" lo2="); puthex((unsigned)lo2);
    puts_(" delta="); puthex((unsigned)delta);
    puts_(" minstreth="); puthex((unsigned)hi); putc_('\n');

    if (hi != 0xA5A5A5A5UL) {
        puts_("FAIL: minstreth read-back mismatch\n");
        fail = 1;
    }
    if (delta > DELTA_THRESHOLD) {
        puts_("BUG #87 reproduced: minstreth write corrupted minstret low word\n");
        fail = 1;
    }

    /* --- mcycle / mcycleh: free-running cycle counter --- */
    CSR_WR(mcycleh, 0);
    CSR_WR(mcycle, 0);

    lo1 = CSR_RD(mcycle);
    CSR_WR(mcycleh, 0x5A5A5A5A);
    lo2 = CSR_RD(mcycle);
    hi  = CSR_RD(mcycleh);
    delta = lo2 - lo1;

    puts_("mcycle:   lo1="); puthex((unsigned)lo1);
    puts_(" lo2="); puthex((unsigned)lo2);
    puts_(" delta="); puthex((unsigned)delta);
    puts_(" mcycleh="); puthex((unsigned)hi); putc_('\n');

    if (hi != 0x5A5A5A5AUL) {
        puts_("FAIL: mcycleh read-back mismatch\n");
        fail = 1;
    }
    if (delta > DELTA_THRESHOLD) {
        puts_("BUG #87 reproduced: mcycleh write corrupted mcycle low word\n");
        fail = 1;
    }

    if (!fail)
        puts_("OK: hi-half writes keep low word intact\n");
    return fail;
}
