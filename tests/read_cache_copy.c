// Exercise partial/full-sector copies and exFAT valid-data zero filling.
#define main cache_copy_fixture_main
#include "test_exfat.c"
#undef main
#include "../lib/asyncfatfs.c"

int main(void)
{
    format(false);
    mount();
    afatfsFile_t *file = openFile("EXISTING.BIN", "r");
    assert(file && file->logicalSize == 700 && file->validDataLength == 500);
    const uint32_t validLengths[] = {0, 1, 257, 499, 500, 700};
    const uint32_t offsets[] = {0, 17, 256, 499, 511, 512, 699};
    const uint32_t requests[] = {1, 257, 512, 700};
    uint8_t output[702];
    for (unsigned validIndex = 0; validIndex < sizeof(validLengths) / sizeof(validLengths[0]); validIndex++) {
        file->validDataLength = validLengths[validIndex];
        for (unsigned offsetIndex = 0; offsetIndex < sizeof(offsets) / sizeof(offsets[0]); offsetIndex++) {
            for (unsigned requestIndex = 0; requestIndex < sizeof(requests) / sizeof(requests[0]); requestIndex++) {
                uint32_t count = MIN(requests[requestIndex], file->logicalSize - offsets[offsetIndex]);
                completed = false;
                assert(afatfs_fseek(file, offsets[offsetIndex], AFATFS_SEEK_SET, fileDone, &callbackContext) !=
                    AFATFS_OPERATION_FAILURE);
                waitDone();
                memset(output, 0x5A, sizeof(output));
                readBytes(file, output + 1, count);
                assert(output[0] == 0x5A && output[count + 1] == 0x5A);
                for (unsigned index = 0; index < count; index++) {
                    assert(output[index + 1] == (offsets[offsetIndex] + index < validLengths[validIndex] ? 0xAB : 0));
                }
            }
        }
    }
    file->validDataLength = 500;
    closeFile(file);
    unmount();
    puts("Read copies: full/partial sectors, VDL edges, zero suffix, EOF and buffer canaries passed.");
    return 0;
}
