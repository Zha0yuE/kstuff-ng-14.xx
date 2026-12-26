/* Synchronous resume diagnostics: each line is fsynced before returning so
 * the last completed step survives a panic or a stalled logger. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>

void kstuff_exp(const char *fmt, ...)
{
    char body[400];
    char line[480];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);
    if(n <= 0)
        return;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    unsigned long ms = (unsigned long)now.tv_sec * 1000UL +
                       (unsigned long)(now.tv_nsec / 1000000L);
    int m = snprintf(line, sizeof(line), "%lu.%03lu D2 %s\n",
                     ms / 1000UL, ms % 1000UL, body);
    if(m <= 0)
        return;
    int fd = open("/data/kstuff_exp.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if(fd < 0)
        return;
    (void)write(fd, line, strlen(line));
    (void)fsync(fd);
    close(fd);
}
