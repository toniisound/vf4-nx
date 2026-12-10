/* vf4-nx: the state of the MXCSR emulation (compat/xmmintrin.h), the
 * machine's thread's only (not thread-local: see there). A thread starts
 * with FPCR 0 (round to nearest, no flush, no traps), which is what MXCSR
 * 0x1f80 (all masked, nearest) gives. */
#include <xmmintrin.h>

unsigned vf4nx_mxcsr_mode = 0x1f80;
uint64_t vf4nx_fpcr_cur = 0;

void vf4nx_fp_mode_slow(unsigned m)
{
    uint64_t fpcr = vf4nx_fpcr_for(m);
    if (fpcr != vf4nx_fpcr_cur) {
        vf4nx_set_fpcr(fpcr);
        vf4nx_fpcr_cur = fpcr;
    }
    vf4nx_mxcsr_mode = m & ~0x3fu;
}
