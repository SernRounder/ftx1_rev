#include "cw_decode.h"

#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

int main(int argc, char **argv)
{
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) == -1)
        return 1;
#endif
    struct cw_decoder decoder;
    int16_t samples[768];
    size_t count;
    cw_reset(&decoder);
#ifdef CW_TEST_FIXED_PITCH
    char *end;
    if (argc != 2)
        return 1;
    const unsigned long pitch = strtoul(argv[1], &end, 10);
    if (end == argv[1] || *end || pitch > CW_PITCH_MAX_RAW)
        return 1;
    cw_set_pitch(&decoder, (unsigned)pitch);
#else
    if (argc != 1)
        return 1;
    (void)argv;
#endif
    while ((count = fread(samples, sizeof samples[0], 768, stdin)) != 0)
        cw_feed(&decoder, samples, (unsigned)count);

    if (ferror(stdin))
        return 1;
#ifdef CW_VFP
    /* A four-sample probe has exactly one decimated value and no transcript. */
    if (decoder.fill == 1 && decoder.decimation == 0)
        printf("%.2f\n", decoder.audio[0]);
#endif
    for (unsigned i = 0; i < decoder.text_count; ++i) {
        const unsigned row = (decoder.text_row + CW_SEGMENTS + 1
                              - decoder.text_count + i) % CW_SEGMENTS;
        puts(decoder.text[row]);
    }
    return 0;
}
