// Speaks through the board's ES8311 codec and NS4150 amplifier. The clips are 16 kHz, 16 bit, one channel.
#pragma once
#include <Arduino.h>
#include <ESP_I2S.h>
#include <Wire.h>

extern const uint8_t connected_start[] asm("_binary_voice_connected_raw_start"), connected_end[] asm("_binary_voice_connected_raw_end");
extern const uint8_t missing_start[] asm("_binary_voice_not_connected_raw_start"), missing_end[] asm("_binary_voice_not_connected_raw_end");

class Voice {
    static constexpr int SDA_PIN = 1, SCL_PIN = 2, AMP = 3, DOUT = 14, WS = 21, MCLK = 38, BCLK = 48, CODEC = 0x18, RATE = 16000;
    I2SClass i2s_;
    static bool put(uint8_t reg, uint8_t value) { Wire.beginTransmission(CODEC); Wire.write(reg); Wire.write(value); return Wire.endTransmission() == 0; }
    bool codec() {  // the order and values of Espressif's es8311 driver (Apache 2.0) for a 4.096 MHz master clock
        if (!put(0x00, 0x1F)) return false;
        delay(20);
        static const uint8_t setup[][2] = {{0x00, 0x00}, {0x00, 0x80}, {0x01, 0x3F}, {0x02, 0x00}, {0x03, 0x10}, {0x04, 0x10}, {0x05, 0x00},
            {0x06, 0x03}, {0x07, 0x00}, {0x08, 0xFF}, {0x09, 0x0C}, {0x0A, 0x0C}, {0x0D, 0x01}, {0x0E, 0x02}, {0x12, 0x00}, {0x13, 0x10},
            {0x1C, 0x6A}, {0x37, 0x08}, {0x31, 0x00}, {0x32, VOICE_VOLUME * 255 / 100}};
        for (const auto& r : setup) if (!put(r[0], r[1])) return false;
        return true;
    }
public:
    bool ok = false;
    void begin() {
        pinMode(AMP, OUTPUT); digitalWrite(AMP, LOW);
        Wire.begin(SDA_PIN, SCL_PIN, 100000);
        i2s_.setPins(BCLK, WS, DOUT, -1, MCLK);
        ok = i2s_.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO) && codec();
    }
    void say(bool connected) {  // returns when it has been spoken
        if (!ok) return;
        const uint8_t* p = connected ? connected_start : missing_start;
        const uint8_t* end = connected ? connected_end : missing_end;
        digitalWrite(AMP, HIGH);
        silence(600);  // the amplifier needs a moment: with 60 ms the first word was cut off
        int16_t out[256];
        while (p + 1 < end) {
            size_t n = 0;
            for (; n < 256 && p + 1 < end; n += 2, p += 2) out[n] = out[n + 1] = int16_t(p[0] | p[1] << 8);
            i2s_.write(reinterpret_cast<uint8_t*>(out), n * 2);
        }
        silence(250);  // pushes the last words out of the queue
        digitalWrite(AMP, LOW);
    }
private:
    void silence(int ms) { int16_t zero[64] = {}; for (int i = 0; i < ms / 2; ++i) i2s_.write(reinterpret_cast<uint8_t*>(zero), sizeof zero); }
};
