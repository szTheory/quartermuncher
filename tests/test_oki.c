/* SPDX-License-Identifier: Apache-2.0 */
/* Device controls for the project-owned M6295-compatible core. No framework:
 * one assert-style case per behavior, called from main. */
#include "qm_oki.h"

#include <assert.h>
#include <string.h>

/* Build a 128-byte authored image: entry 0 is valid (start 40, stop 60) with
 * varied ADPCM data at bytes 40-60; every other entry is left zero. */
static void make_image(uint8_t *image, size_t length)
{
    memset(image, 0, length);
    image[0] = 0x00;
    image[1] = 0x00;
    image[2] = 0x28; /* start 40 */
    image[3] = 0x00;
    image[4] = 0x00;
    image[5] = 0x3C; /* stop 60 */
    for (size_t i = 40; i <= 60; ++i)
        image[i] = (uint8_t)((i & 4u) != 0u ? 0x99u : 0x11u);
}

/* The vertical slice: one command pair drives one valid phrase and one ADPCM
 * voice to a real status byte and non-zero audio, then the voice ends. */
static void tracer_case(void)
{
    uint8_t image[128];
    make_image(image, sizeof(image));

    qm_oki oki;
    qm_oki_reset(&oki, image, sizeof(image));
    assert(qm_oki_status(&oki) == 0xF0u);

    qm_oki_write(&oki, 0x80u); /* select sample 0 */
    qm_oki_write(&oki, 0x10u); /* voice mask 1, volume 0 */
    assert(oki.voice[0].playing);
    assert(qm_oki_status(&oki) == 0xF1u);

    bool nonzero = false;
    for (unsigned i = 0; i < 64; ++i) {
        if (qm_oki_sample(&oki) != 0)
            nonzero = true;
    }
    assert(nonzero);
    assert(!oki.voice[0].playing);
    assert(qm_oki_status(&oki) == 0xF0u);
}

int main(void)
{
    tracer_case();
    return 0;
}
