/* SPDX-License-Identifier: Apache-2.0 */
/* The source gate compares program output byte for byte, so keep the standard
 * output streams of Windows test programs free of carriage returns. Included
 * ahead of each source, therefore it includes no system header itself. */
int __cdecl _setmode(int fd, int mode);

__attribute__((constructor, unused)) static void qm_test_binary_streams(void)
{
    (void)_setmode(1, 0x8000); /* _O_BINARY */
    (void)_setmode(2, 0x8000);
}
