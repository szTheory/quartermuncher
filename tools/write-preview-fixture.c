/* SPDX-License-Identifier: Apache-2.0 */
#include "phase2_fixture.h"

#include <stdbool.h>
#include <stdio.h>

int main(int argc, char **argv)
{
    if (argc != 2)
        return EXIT_FAILURE;
    uint8_t *bytes = phase2_fixture_make(0);
    if (!bytes)
        return EXIT_FAILURE;
    FILE *file = fopen(argv[1], "wb");
    bool ok = file && fwrite(bytes, 1, PHASE2_BYTES, file) == PHASE2_BYTES;
    if (file && fclose(file) != 0)
        ok = false;
    free(bytes);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
