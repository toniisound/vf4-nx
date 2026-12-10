/* vf4-nx: the x86 SSE pieces the upstream runtime uses, for AArch64 (Switch).
 *
 * Upstream drives the SH-4 FPU emulation with MXCSR: before each guest FP
 * instruction it loads a control word (rounding mode, FTZ/DAZ, every
 * exception masked) and afterwards reads the sticky flags. Here MXCSR is
 * emulated on top of FPCR (mode) and FPSR (cumulative flags):
 *
 *   MXCSR bit   meaning            AArch64
 *   0  IE       invalid            FPSR.IOC (0)
 *   1  DE       denormal input     FPSR.IDC (7)
 *   2  ZE       divide by zero     FPSR.DZC (1)
 *   3  OE       overflow           FPSR.OFC (2)
 *   4  UE       underflow          FPSR.UFC (3)
 *   5  PE       inexact            FPSR.IXC (4)
 *   6  DAZ  \__ flush to zero      FPCR.FZ (24)  (AArch64 FZ flushes inputs
 *   15 FTZ  /                                     and outputs, as DAZ+FTZ)
 *   13-14 RC    rounding           FPCR.RMode (22-23): 00 nearest, 11 zero
 *   7-12  masks                    always masked (FPCR trap enables 0)
 *
 * FPCR is only written when the mode changes (an FPCR write is slow on the
 * Cortex-A57); FPSR is cleared on every _mm_setcsr, as loading MXCSR clears
 * its flags on x86. The mask/mode bits are kept in a copy so _mm_getcsr
 * returns what was set, with the flags of the hardware.
 *
 * vf4-nx (speed): that copy is a plain global, not __thread: with libnx's
 * -mtp=soft every thread-local access is a call, two of them for each guest
 * FPU instruction. Only the machine's thread uses MXCSR (the SH-4's FPU, the
 * interpreter, dispatch.c around host replacements); the view's workers
 * never do. sh4rt.h's FPU instructions use the pieces below directly:
 * vf4nx_fp_mode (FPCR for a control word, written only on a change),
 * vf4nx_fp_clear and vf4nx_fp_flags (the six flags in MXCSR's order). */
#ifndef VF4NX_XMMINTRIN_H
#define VF4NX_XMMINTRIN_H

#if defined(__x86_64__) || defined(__i386__)
#include_next <xmmintrin.h>
#else

#include <stdint.h>

#ifndef VF4NX_INLINE
#define VF4NX_INLINE static inline __attribute__((always_inline))
#endif

extern unsigned vf4nx_mxcsr_mode;            /* source/compat/sse_compat.c: the control word loaded, no flags */
extern uint64_t vf4nx_fpcr_cur;              /* FPCR as last written */
void vf4nx_fp_mode_slow(unsigned m);

VF4NX_INLINE uint64_t vf4nx_get_fpsr(void) { uint64_t v; __asm__ volatile("mrs %0, fpsr" : "=r"(v)); return v; }
VF4NX_INLINE void vf4nx_set_fpsr(uint64_t v) { __asm__ volatile("msr fpsr, %0" : : "r"(v)); }
VF4NX_INLINE uint64_t vf4nx_get_fpcr(void) { uint64_t v; __asm__ volatile("mrs %0, fpcr" : "=r"(v)); return v; }
VF4NX_INLINE void vf4nx_set_fpcr(uint64_t v) { __asm__ volatile("msr fpcr, %0" : : "r"(v)); }

VF4NX_INLINE uint64_t vf4nx_fpcr_for(unsigned m)
{
    uint64_t fpcr = 0;                       /* AHP 0, DN 0, no traps */
    if (((m >> 13) & 3) == 3)
        fpcr |= 3ull << 22;                  /* toward zero */
    else if (((m >> 13) & 3) == 1)
        fpcr |= 2ull << 22;                  /* toward -inf */
    else if (((m >> 13) & 3) == 2)
        fpcr |= 1ull << 22;                  /* toward +inf */
    if (m & 0x8040)
        fpcr |= 1ull << 24;                  /* FZ */
    return fpcr;
}

/* FPCR for control word m; the flags are left as they are */
VF4NX_INLINE void vf4nx_fp_mode(unsigned m)
{
    if (__builtin_expect((m & ~0x3fu) != vf4nx_mxcsr_mode, 0))
        vf4nx_fp_mode_slow(m);
    __asm__ volatile("" ::: "memory");
}

VF4NX_INLINE void vf4nx_fp_clear(void)
{
    __asm__ volatile("msr fpsr, xzr" ::: "memory");
}

/* FPSR's IOC 0, DZC 1, OFC 2, UFC 3, IXC 4, IDC 7 as MXCSR's IE 0, DE 1,
 * ZE 2, OE 3, UE 4, PE 5 */
VF4NX_INLINE unsigned vf4nx_fp_flags(void)
{
    __asm__ volatile("" ::: "memory");
    uint64_t s = vf4nx_get_fpsr();
    return (unsigned)(((s & 0x1e) << 1) | (s & 1) | ((s >> 6) & 2));
}

VF4NX_INLINE void _mm_setcsr(unsigned m)
{
    vf4nx_fp_mode(m);
    vf4nx_fp_clear();
}

VF4NX_INLINE unsigned _mm_getcsr(void)
{
    return vf4nx_mxcsr_mode | vf4nx_fp_flags();
}

/* the scalar single-precision pieces hle_cull.c uses */
typedef float __m128 __attribute__((vector_size(16), aligned(16)));
VF4NX_INLINE __m128 _mm_set_ss(float a) { __m128 r = {a, 0.0f, 0.0f, 0.0f}; return r; }
VF4NX_INLINE __m128 _mm_sqrt_ss(__m128 a) { a[0] = __builtin_sqrtf(a[0]); return a; }
VF4NX_INLINE float _mm_cvtss_f32(__m128 a) { return a[0]; }

#endif
#endif
