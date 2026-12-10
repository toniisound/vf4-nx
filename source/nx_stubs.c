/* vf4-nx: POSIX pieces newlib on the Switch does not have. */
#include <errno.h>
#include <stdio.h>

/* view.c's video capture pipes its frames to a program (ffmpeg): no
 * processes here, so it reports the error and goes on without one */
FILE *popen(const char *cmd, const char *mode)
{
    (void)cmd;
    (void)mode;
    errno = ENOSYS;
    return NULL;
}

int pclose(FILE *f)
{
    (void)f;
    errno = ECHILD;
    return -1;
}
