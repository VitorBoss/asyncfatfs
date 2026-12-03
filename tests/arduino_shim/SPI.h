#pragma once
#include "../../examples/sd_benchmark/sdcard_standard.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

static const unsigned MSBFIRST = 1;
static const unsigned SPI_MODE0 = 0;

struct SPISettings {
    uint32_t clock;
    SPISettings(uint32_t rate, unsigned order, unsigned mode) : clock(rate)
    {
        assert(order == MSBFIRST && mode == SPI_MODE0);
    }
};

struct MockSpiCard {
    std::vector<uint8_t> media = std::vector<uint8_t>(1024 * 512, 0);
    std::deque<uint8_t> response;
    std::array<uint8_t, 6> packet = {};
    std::array<uint8_t, 514> incoming = {};
    std::vector<uint32_t> commands;
    uint32_t sectors = 1024;
    uint32_t clock = 0;
    uint32_t mosi = 0;
    uint32_t miso = 0;
    uint32_t sck = 0;
    uint32_t block = 0;
    unsigned packetBytes = 0;
    unsigned dataBytes = 0;
    unsigned busyBytes = 0;
    unsigned busyDelay = 0;
    unsigned stopTokens = 0;
    unsigned programmed = 0;
    bool selected = false;
    bool initialized = false;
    bool versionTwo = true;
    bool highCapacity = true;
    bool badEcho = false;
    bool badCsdCrc = false;
    bool badReadCrc = false;
    bool rejectWrite = false;
    bool noReadToken = false;
    bool permanentBusy = false;
    bool statusError = false;
    bool receiving = false;
    bool writeSession = false;
    bool readSession = false;
    bool stopReadError = false;
    bool stopReadBusy = false;
    bool awaitingToken = false;
    bool commit = false;

    static uint16_t checksum(const uint8_t *buffer, unsigned count)
    {
        uint16_t crc = 0;
        for (unsigned index = 0; index < count; index++) {
            crc ^= static_cast<uint16_t>(buffer[index]) << 8;
            for (unsigned bit = 0; bit < 8; bit++) {
                crc = static_cast<uint16_t>((crc & 0x8000) ? (crc * 2) ^ 0x1021 : crc * 2);
            }
        }
        return crc;
    }

    void data(const uint8_t *buffer, unsigned count, bool badCrc)
    {
        response.push_back(0xFF);
        response.push_back(0xFE);
        for (unsigned index = 0; index < count; index++) {
            response.push_back(buffer[index]);
        }
        uint16_t crc = checksum(buffer, count);
        response.push_back(static_cast<uint8_t>(crc >> 8));
        response.push_back(static_cast<uint8_t>(crc ^ (badCrc ? 1 : 0)));
    }

    void command()
    {
        unsigned code = packet[0] & 0x3F;
        uint32_t argument = (static_cast<uint32_t>(packet[1]) << 24) | (static_cast<uint32_t>(packet[2]) << 16) |
            (static_cast<uint32_t>(packet[3]) << 8) | packet[4];
        commands.push_back((code << 24) | argument);
        switch (code) {
            case 0:
                assert(clock <= 400000 && packet[5] == 0x95);
                initialized = false;
                response.push_back(1);
                break;
            case 8:
                assert(clock <= 400000 && argument == 0x1AB && packet[5] == 0x95);
                response.push_back(versionTwo ? 1 : 5);
                if (versionTwo) {
                    response.insert(response.end(), {0, 0, 1, static_cast<uint8_t>(badEcho ? 0xAA : 0xAB)});
                }
                break;
            case 55:
                response.push_back(initialized ? 0 : 1);
                break;
            case 41:
                assert(argument == (versionTwo ? 0x40000000UL : 0));
                initialized = true;
                response.push_back(0);
                break;
            case 58:
                response.insert(response.end(), {0, static_cast<uint8_t>(highCapacity ? 0xC0 : 0x80), 0xFF, 0x80, 0});
                break;
            case 16:
                assert(!highCapacity && argument == 512);
                response.push_back(0);
                break;
            case 9: {
                uint8_t csd[16] = {};
                if (highCapacity) {
                    csd[0] = 0x40;
                    uint32_t size = sectors / 1024 - 1;
                    csd[7] = static_cast<uint8_t>((size >> 16) & 0x3F);
                    csd[8] = static_cast<uint8_t>(size >> 8);
                    csd[9] = static_cast<uint8_t>(size);
                } else {
                    csd[5] = 9;
                    csd[7] = 63;
                    csd[8] = 0xC0; // C_SIZE=255, multiplier=0: 1024 sectors.
                }
                csd[15] = 1;
                response.push_back(0);
                data(csd, sizeof(csd), badCsdCrc);
                break;
            }
            case 13:
                response.insert(response.end(), {0, static_cast<uint8_t>(statusError ? 8 : 0)});
                break;
            case 12:
                assert(readSession);
                readSession = false;
                response.clear();
                response.insert(response.end(), {0x00, static_cast<uint8_t>(stopReadError ? 4 : 0)});
                busyBytes = 12;
                if (stopReadBusy) {
                    permanentBusy = true;
                }
                break;
            case 17:
            case 18:
                block = highCapacity ? argument : argument / 512;
                assert(block < sectors && (highCapacity || argument % 512 == 0));
                response.push_back(0);
                readSession = code == 18;
                if (!noReadToken) {
                    data(media.data() + block * 512, 512, badReadCrc);
                    block++;
                }
                break;
            case 24:
            case 25:
                block = highCapacity ? argument : argument / 512;
                assert(block < sectors && (highCapacity || argument % 512 == 0));
                writeSession = code == 25;
                awaitingToken = true;
                response.push_back(0);
                break;
            default:
                assert(false && "unexpected SD command");
        }
    }

    uint8_t transfer(uint8_t value)
    {
        if (!selected) {
            return 0xFF;
        }
        // CMD12 must be accepted while the card is still streaming data on MISO.
        if (readSession && (packetBytes || (value & 0xC0) == 0x40)) {
            packet[packetBytes++] = value;
            if (packetBytes == packet.size()) {
                packetBytes = 0;
                command();
                return 0xFF;
            }
            if (!response.empty()) {
                uint8_t result = response.front();
                response.pop_front();
                return result;
            }
            return 0xFF;
        }
        if (readSession && response.empty() && !noReadToken && block < sectors) {
            data(media.data() + block * 512, 512, badReadCrc);
            block++;
        }
        if (!response.empty()) {
            uint8_t result = response.front();
            response.pop_front();
            return result;
        }
        if (busyDelay) {
            busyDelay--;
            return 0xFF;
        }
        if (busyBytes || commit) {
            if (busyBytes) {
                if (!permanentBusy) {
                    busyBytes--;
                }
                return 0;
            }
            if (commit) {
                assert(block < sectors);
                memcpy(media.data() + block * 512, incoming.data(), 512);
                programmed++;
                block++;
                commit = false;
            }
            return 0xFF;
        }
        if (receiving) {
            incoming[dataBytes++] = value;
            if (dataBytes == incoming.size()) {
                receiving = false;
                uint16_t expected = SDCARD_USE_DATA_CRC ? checksum(incoming.data(), 512) : UINT16_MAX;
                assert(incoming[512] == static_cast<uint8_t>(expected >> 8));
                assert(incoming[513] == static_cast<uint8_t>(expected));
                response.push_back(rejectWrite ? 0x0B : 5);
                if (!rejectWrite) {
                    commit = true;
                    busyBytes = 20;
                    busyDelay = 1; // A leading idle byte must not release the callback early.
                }
                awaitingToken = writeSession;
            }
            return 0xFF;
        }
        if (awaitingToken && value == 0xFD) {
            assert(writeSession);
            writeSession = false;
            awaitingToken = false;
            stopTokens++;
            busyBytes = 12;
            busyDelay = 1;
            return 0xFF;
        }
        if (awaitingToken && value == (writeSession ? 0xFC : 0xFE)) {
            receiving = true;
            dataBytes = 0;
            return 0xFF;
        }
        if (packetBytes || (value & 0xC0) == 0x40) {
            packet[packetBytes++] = value;
            if (packetBytes == packet.size()) {
                packetBytes = 0;
                command();
            }
        }
        return 0xFF;
    }
};

extern MockSpiCard mockCard;

class SPIClass
{
  public:
    SPIClass(uint32_t mosi, uint32_t miso, uint32_t sck)
    {
        mockCard.mosi = mosi;
        mockCard.miso = miso;
        mockCard.sck = sck;
    }
    void begin()
    {
    }
    void end()
    {
    }
    void beginTransaction(SPISettings settings)
    {
        mockCard.clock = settings.clock;
    }
    void endTransaction()
    {
    }
    uint8_t transfer(uint8_t value)
    {
        return mockCard.transfer(value);
    }
    void transfer(const void *source, void *destination, size_t count)
    {
        const uint8_t *transmit = static_cast<const uint8_t *>(source);
        uint8_t *receive = static_cast<uint8_t *>(destination);
        for (size_t index = 0; index < count; index++) {
            uint8_t value = transfer(transmit ? transmit[index] : 0xFF);
            if (receive) {
                receive[index] = value;
            }
        }
    }
    void transfer(void *buffer, size_t count)
    {
        transfer(buffer, buffer, count);
    }
};
