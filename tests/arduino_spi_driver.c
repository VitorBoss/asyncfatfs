// Compile the actual driver as C, including when the host harness uses C++.
#include "../examples/sd_benchmark/diskio.c"

uint8_t benchmarkDriverCrc7(uint8_t checksum, uint8_t value)
{
    return crc7(checksum, value);
}

uint16_t benchmarkDriverCrc16(uint16_t checksum, uint8_t value)
{
    return crc16(checksum, value);
}
