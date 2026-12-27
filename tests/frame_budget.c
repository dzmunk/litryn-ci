/* The frame budget's negative control (tests/frame_budget.cmake): with LITRYN_FRAME_OVER its one
 * frame holds 64 KiB, twice a production frame's budget; without, 4 KiB. */
#include <stddef.h>
#include <string.h>

#ifdef LITRYN_FRAME_OVER
#define FRAME_BYTES 65536
#else
#define FRAME_BYTES 4096
#endif

unsigned litryn_frame_budget_probe(const unsigned char *bytes, size_t length);

unsigned litryn_frame_budget_probe(const unsigned char *bytes, size_t length)
{
    unsigned char frame[FRAME_BYTES];
    memset(frame, 0, sizeof frame);
    memcpy(frame, bytes, length < sizeof frame ? length : sizeof frame);
    unsigned sum = 0;
    for (size_t i = 0; i < sizeof frame; ++i)
    {
        sum += frame[i] * (unsigned)(i + 1);
    }
    return sum;
}
