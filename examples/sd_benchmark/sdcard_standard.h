/* Cleanflight/Betaflight protocol names used by diskio.c; see LICENSE.sdcard. */
#pragma once

#define SDCARD_COMMAND_GO_IDLE_STATE 0
#define SDCARD_COMMAND_SEND_IF_COND 8
#define SDCARD_COMMAND_SEND_CSD 9
#define SDCARD_COMMAND_STOP_TRANSMISSION 12
#define SDCARD_COMMAND_SEND_STATUS 13
#define SDCARD_COMMAND_SET_BLOCKLEN 16
#define SDCARD_COMMAND_READ_SINGLE_BLOCK 17
#define SDCARD_COMMAND_READ_MULTIPLE_BLOCK 18
#define SDCARD_COMMAND_WRITE_BLOCK 24
#define SDCARD_COMMAND_WRITE_MULTIPLE_BLOCK 25
#define SDCARD_COMMAND_APP_CMD 55
#define SDCARD_COMMAND_READ_OCR 58
#define SDCARD_ACOMMAND_SEND_OP_COND 41

// CSD is a fixed 128-bit register. Its bytes are parsed explicitly, never
// through compiler-dependent bit-field layout or a persistent sector buffer.
#define SDCARD_CSD_REGISTER_BYTES 16
