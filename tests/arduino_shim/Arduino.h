#pragma once
#include <cstdint>
#include <sstream>
#include <stdexcept>
#include <string>

class __FlashStringHelper;
#define F(text) reinterpret_cast<const __FlashStringHelper *>(text)

static const uint32_t PB12 = 28;
static const uint32_t PB13 = 29;
static const uint32_t PB14 = 30;
static const uint32_t PB15 = 31;
static const uint32_t PC6 = 38;
static const uint32_t PC7 = 39;
static const unsigned OUTPUT = 1;
static const unsigned LOW = 0;
static const unsigned HIGH = 1;
void pinMode(uint32_t pin, unsigned mode);
void digitalWrite(uint32_t pin, unsigned value);

extern uint64_t benchmarkClock;
inline uint32_t micros()
{
    benchmarkClock += 100;
    return static_cast<uint32_t>(benchmarkClock);
}
inline uint32_t millis()
{
    benchmarkClock += 100;
    return static_cast<uint32_t>(benchmarkClock / 1000);
}
inline void yield()
{
}

class BenchmarkSerial
{
  public:
    std::string output;
    void begin(unsigned rate)
    {
        (void)rate;
    }
    explicit operator bool() const
    {
        return true;
    }
    int available() const
    {
        return 0;
    }
    int read()
    {
        return -1;
    }
    void print(const __FlashStringHelper *value)
    {
        output += reinterpret_cast<const char *>(value);
    }
    void print(uint8_t value)
    {
        print(static_cast<unsigned>(value));
    }
    template <typename Value> void print(Value value)
    {
        std::ostringstream stream;
        stream << value;
        output += stream.str();
    }
    void print(double value, unsigned precision)
    {
        (void)precision;
        print(value);
    }
    void println()
    {
        output += '\n';
    }
    template <typename Value> void println(Value value)
    {
        print(value);
        output += '\n';
    }
    void println(double value, unsigned precision)
    {
        print(value, precision);
        output += '\n';
    }
};

extern BenchmarkSerial Serial;

inline void delay(uint32_t duration)
{
    benchmarkClock += static_cast<uint64_t>(duration) * 1000;
    if (Serial.output.find("ERROR:") != std::string::npos) {
        throw std::runtime_error("benchmark halted");
    }
}
