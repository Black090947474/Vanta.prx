#ifndef VANTA_LINES_H
#define VANTA_LINES_H
#include <string.h>

/* Cuts a chunk of the log to whole lines, because a value split over two chunks could slip past
 * the redaction. skip_first drops the partial line at the start; *from moves along with it. */
static inline long whole_lines(char *buf, long n, int skip_first, long *from) {
    long start = 0;
    if (skip_first) {
        while (start < n && buf[start] != '\n') start++;
        if (start < n) start++;
    }
    while (n > start && buf[n - 1] != '\n') n--;
    memmove(buf, buf + start, (size_t)(n - start));
    *from += start;
    return n - start;
}

#endif
