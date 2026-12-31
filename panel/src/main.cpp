// Panel board firmware: hosts a private Wi-Fi network, takes finished frames over UDP and shows them on HUB75 panels.
// Board: Seengreat RGB Matrix HUB75 S3 (ESP32-S3-WROOM-1-N16R8). Frame format: docs/frame_and_control.md.
#include <Arduino.h>
#include <ArduinoOTA.h>
#include <ESP32-HUB75-MatrixPanel-I2S-DMA.h>
#include <WiFi.h>
#include <esp_netif_net_stack.h>
#include <esp_wifi.h>
#include <lwip/etharp.h>
#include <lwip/priv/tcpip_priv.h>
#include <lwip/tcpip.h>
#include <lwip/udp.h>
#include "frames.hpp"
#include "secret.h"  // written by flash.sh, never committed: WIFI_PASSWORD

#ifndef WIFI_CHANNEL
#define WIFI_CHANNEL 6
#endif
#ifndef PANEL_CLOCK
#define PANEL_CLOCK HUB75_I2S_CFG::HZ_20M  // a buffer swap takes up to two refreshes, so 10 MHz (75 Hz) only allows 38 frames a second
#endif
#ifndef MAX_MA
#define MAX_MA 3000  // for both panels together; the board's own panel output is rated 4 A
#endif
#ifndef VOICE_VOLUME
#define VOICE_VOLUME 70  // percent; 0 is silent
#endif
#include "voice.hpp"
constexpr int W = 128, H = 32, FRAME_PORT = 5005, CONTROL_PORT = 5006;
constexpr float FULL_WHITE_MA = 8000;  // a guess on the high side for two 64x32 panels; measure and correct

static MatrixPanel_I2S_DMA* panel;
static Frames<W, H> frames;                 // touched only with `lock` held
static uint8_t latest[W * H * 3], drawing[W * H * 3];
static bool fresh;
static Voice voice;
static volatile int speak = -1;             // 1 or 0: say it now
static volatile int pattern = -1;           // -1: show frames
static volatile uint32_t pattern_until, draw_us, limited, shown;
static SemaphoreHandle_t lock;
static TaskHandle_t draw_task;

static void publish() { memcpy(latest, frames.pixels, sizeof latest); fresh = true; if (draw_task) xTaskNotifyGive(draw_task); }

// Runs in the network task itself: the usual socket queue holds fewer datagrams than one frame has.
static void on_frame(void*, udp_pcb*, pbuf* p, const ip_addr_t*, u16_t) {
    static uint8_t buffer[1500];
    const size_t n = p->tot_len;
    if (n <= sizeof buffer) {
        const uint8_t* d = p->len == n ? static_cast<const uint8_t*>(p->payload) : buffer;
        if (d == buffer) pbuf_copy_partial(p, buffer, n, 0);
        xSemaphoreTake(lock, portMAX_DELAY);
        frames.add(d, n, millis(), publish);
        xSemaphoreGive(lock);
    }
    pbuf_free(p);
}

static bool wide() {
    uint8_t channel = 0;
    wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
    return esp_wifi_get_channel(&channel, &second) != ESP_OK || channel != WIFI_CHANNEL || second != WIFI_SECOND_CHAN_NONE;
}

static size_t info(char* out, size_t size) {
    xSemaphoreTake(lock, portMAX_DELAY);
    const Stats s = frames.stats;
    xSemaphoreGive(lock);
    wifi_sta_list_t list{};
    esp_wifi_ap_get_sta_list(&list);
    const float rows = float(s.rows_got) + float(s.rows_lost);
    return size_t(snprintf(out, size,
        "{\"version\":1,\"width\":%d,\"height\":%d,\"formats\":[0],\"frames\":%lu,\"partial\":%lu,\"lost_percent\":%.3f,"
        "\"longest_gap_ms\":%lu,\"late\":%lu,\"bad\":%lu,\"shown\":%lu,\"limited\":%lu,\"draw_us\":%lu,\"refresh_hz\":%d,"
        "\"rssi\":%d,\"joined\":%d,\"channel\":%d,\"mhz\":%d,\"free_heap\":%lu,\"voice\":%s,\"uptime_s\":%lu,\"reset_reason\":%d}",
        W, H, (unsigned long)s.frames, (unsigned long)s.partial, rows ? 100 * s.rows_lost / rows : 0.f,
        (unsigned long)s.longest_gap_ms, (unsigned long)s.late, (unsigned long)s.bad, (unsigned long)shown, (unsigned long)limited,
        (unsigned long)draw_us, panel ? panel->calculated_refresh_rate : 0, list.num ? list.sta[0].rssi : 0, list.num, WIFI_CHANNEL, wide() ? 40 : 20,
        (unsigned long)ESP.getFreeHeap(), voice.ok ? "true" : "false", (unsigned long)(millis() / 1000), int(esp_reset_reason())));
}

// "info", "reset" (clears the counters), "pattern N" (0-5 for a minute), "frames" (back to frames),
// "say 1" / "say 0" (speaks connected / not connected). Always answers with info.
static void on_control(void*, udp_pcb* pcb, pbuf* p, const ip_addr_t* from, u16_t port) {
    char text[24] = {};
    pbuf_copy_partial(p, text, min<size_t>(p->tot_len, sizeof text - 1), 0);
    pbuf_free(p);
    if (!strncmp(text, "reset", 5)) {
        xSemaphoreTake(lock, portMAX_DELAY); frames.reset_stats(); xSemaphoreGive(lock);
        shown = 0; limited = 0;
    } else if (!strncmp(text, "pattern ", 8)) { pattern_until = millis() + 60000; pattern = constrain(atoi(text + 8), 0, 5); }
    else if (!strncmp(text, "frames", 6)) pattern = -1;
    else if (!strncmp(text, "say ", 4)) speak = text[4] == '1';
    else if (strncmp(text, "info", 4)) return;
    static char out[640];
    const size_t n = min(info(out, sizeof out), sizeof out - 1);
    if (pbuf* reply = pbuf_alloc(PBUF_TRANSPORT, n, PBUF_RAM)) { pbuf_take(reply, out, n); udp_sendto(pcb, reply, from, port); pbuf_free(reply); }
}

static void listen_on(int port, udp_recv_fn f) {
    LOCK_TCPIP_CORE();
    udp_pcb* pcb = udp_new_ip_type(IPADDR_TYPE_V4);
    if (pcb && udp_bind(pcb, IP4_ADDR_ANY, port) == ERR_OK) udp_recv(pcb, f, nullptr);
    UNLOCK_TCPIP_CORE();
}

// 0 red, 1 green, 2 blue, 3 dim white, 4 a line moving down (row order), 5 layout: panel 1 red, panel 2 blue,
// white dot at the top left, green line along the bottom.
static void draw_pattern(int which, uint8_t* out) {
    const int line = (millis() / 150) % H;
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x, out += 3) {
        uint8_t r = 0, g = 0, b = 0;
        if (which == 0) r = 60; else if (which == 1) g = 60; else if (which == 2) b = 60;
        else if (which == 3) r = g = b = 25;
        else if (which == 4) r = g = b = y == line ? 120 : 0;
        else { if (x < W / 2) r = 25; else b = 25; if (y == H - 1) { r = b = 0; g = 100; } if (x < 4 && y < 4) r = g = b = 120; }
        out[0] = r; out[1] = g; out[2] = b;
    }
}

// Values are linear light: no brightness curve here (NO_CIE1931 in platformio.ini). `fade` is 0-256.
static void draw(uint32_t fade) {
    const uint32_t start = micros();
    uint32_t sum = 0;
    for (uint8_t v : drawing) sum += v;
    const float ma = FULL_WHITE_MA * float(sum) / (W * H * 3 * 255.f) * fade / 256;
    uint32_t scale = fade;
    if (ma > MAX_MA) { scale = uint32_t(fade * (MAX_MA / ma)); limited = limited + 1; }
    const uint8_t* p = drawing;
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x, p += 3)
        panel->drawPixelRGB888(x, y, p[0] * scale >> 8, p[1] * scale >> 8, p[2] * scale >> 8);
    draw_us = micros() - start;
    panel->flipDMABuffer();
    shown = shown + 1;
}

static void draw_loop(void*) {
    uint32_t fade = 0;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2));
        const uint32_t now = millis();
        if (pattern >= 0 && int32_t(now - pattern_until) >= 0) pattern = -1;
        bool have = false;
        xSemaphoreTake(lock, portMAX_DELAY);
        frames.timeout(now, publish);
        const bool silent = frames.silent(now, 1000);
        if (fresh && pattern < 0) { memcpy(drawing, latest, sizeof drawing); have = true; }
        fresh = false;
        xSemaphoreGive(lock);
        if (pattern >= 0) { draw_pattern(pattern, drawing); draw(fade = 256); vTaskDelay(pdMS_TO_TICKS(30)); }
        else if (have) draw(fade = 256);
        else if (silent && fade) { fade = fade > 8 ? fade - 8 : 0; draw(fade); vTaskDelay(pdMS_TO_TICKS(15)); }  // half a second to black
    }
}

// The board drops a client it hasn't heard from for the inactive time, and the Orin may have nothing to send.
// An ARP question to the Orin's fixed address (join.sh) makes it answer.
static void poke_orin() {
    auto* net = static_cast<netif*>(esp_netif_get_netif_impl(WiFi.AP.netif()));
    ip4_addr_t orin; IP4_ADDR(&orin, 192, 168, 4, 2);
    LOCK_TCPIP_CORE();
    if (net) etharp_request(net, &orin);
    UNLOCK_TCPIP_CORE();
}

// Says when the Orin joins, and while it is missing right away and then every 30 seconds.
static void voice_loop(void*) {
    voice.begin();
    bool was = false;
    uint32_t poked = 0, next = millis() + 25000, missing_since = 0;  // after a start the Orin gets 25 s to join; it takes up to 14
    for (;; delay(100)) {
        if (speak >= 0) { const bool v = speak; speak = -1; voice.say(v); }
        wifi_sta_list_t list{};
        esp_wifi_ap_get_sta_list(&list);
        if (list.num && millis() - poked >= 5000) { poked = millis(); poke_orin(); }
        if (list.num) { missing_since = 0; if (!was) { was = true; voice.say(true); } continue; }
        const uint32_t now = millis();
        if (was) {  // a short drop is not worth a word
            if (!missing_since) missing_since = now | 1;
            if (now - missing_since < 5000) continue;
            was = false; next = now;
        }
        if (int32_t(now - next) >= 0) { next = now + 30000; voice.say(false); }
    }
}

void setup() {
    Serial.setTxBufferSize(1024);  // the default cuts the info line short
    Serial.begin(115200);
    lock = xSemaphoreCreateMutex();

    HUB75_I2S_CFG::i2s_pins pins{5, 4, 6, 15, 7, 17, 8, 18, 10, 9, 16, 11, 13, 12};  // R1 G1 B1 R2 G2 B2 A B C D E LAT OE CLK
    HUB75_I2S_CFG cfg(64, 32, 2, pins);
    cfg.double_buff = true;
    cfg.i2sspeed = PANEL_CLOCK;
    cfg.min_refresh_rate = 120;  // otherwise the library spends the faster clock on color depth and stays near 75 Hz
    cfg.clkphase = false;
    panel = new MatrixPanel_I2S_DMA(cfg);
    if (!panel->begin()) { Serial.println("Panel driver failed to start"); delay(2000); ESP.restart(); }
    panel->setBrightness8(255);  // frames carry the brightness; draw() limits the current
    panel->clearScreen();
    pattern = 5; pattern_until = millis() + 5000;
    xTaskCreatePinnedToCore(draw_loop, "draw", 6144, nullptr, 5, &draw_task, 1);

    WiFi.persistent(false);
    WiFi.mode(WIFI_AP);
    WiFi.setSleep(false);
    WiFi.softAPConfig({192, 168, 4, 1}, {192, 168, 4, 1}, {255, 255, 255, 0});
    if (!WiFi.softAP("beautiful-spectrum", WIFI_PASSWORD, WIFI_CHANNEL, 0, 2)) { Serial.println("Wi-Fi failed to start"); delay(2000); ESP.restart(); }
    // 40 MHz reaches into the neighbors on channel 1. Set once, 20 MHz sticks only sometimes, so check what is really used.
    esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
    for (int i = 0, good = 0; i < 25 && good < 5; ++i) {  // the network may still be settling: five good looks in a row
        delay(100);
        if (!wide()) { ++good; continue; }
        good = 0;
        if (i == 10) { esp_wifi_stop(); delay(100); }
        esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
        if (i == 10) { esp_wifi_start(); delay(300); }
        esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);
    }
    esp_wifi_set_inactive_time(WIFI_IF_AP, 60);  // seconds until a vanished Orin counts as gone; 300 otherwise
    listen_on(FRAME_PORT, on_frame);
    listen_on(CONTROL_PORT, on_control);

    xTaskCreatePinnedToCore(voice_loop, "voice", 6144, nullptr, 2, nullptr, 0);
    ArduinoOTA.setMdnsEnabled(false).setPassword(WIFI_PASSWORD);
    ArduinoOTA.onEnd([] { esp_wifi_deauth_sta(0); delay(200); });  // so that the Orin knows and joins again
    ArduinoOTA.begin();
}

void loop() {
    ArduinoOTA.handle();
    static uint32_t last;
    if (millis() - last >= 5000) { last = millis(); static char out[640]; info(out, sizeof out); Serial.println(out); }
    delay(20);
}
