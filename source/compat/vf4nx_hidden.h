/* vf4-nx (speed): included first in every file (Makefile, -include). The
 * .nro is one static position-independent image, so nothing needs the
 * default visibility; with it, each extern global (mem_page, mem_wpage,
 * rt_code_changed, disp_flags, rt_fp_mx...) is read through the GOT, one load
 * more on every guest memory access and every block start. Hidden, they are
 * addressed relative to the pc. */
#pragma GCC visibility push(hidden)
