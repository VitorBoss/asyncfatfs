// Compile the actual driver as C, including when the host harness uses C++.
#include "../examples/sd_benchmark/diskio.c"

#if SDCARD_USE_DATA_CRC
uint16_t benchmarkDriverCrc16(uint16_t checksum, uint8_t value)
{
    return crc16(checksum, value);
}
#endif
