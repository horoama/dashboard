/*
 * reTerminal E1002 — HTTP画像取得・表示
 * https://wiki.seeedstudio.com/reterminal_e10xx_with_arduino/
 *
 * ボード     : XIAO ESP32-S3
 * ライブラリ : GxEPD2, Adafruit GFX, WiFi, HTTPClient
 * PSRAM      : Tools > PSRAM > OPI PSRAM
 */

#include <GxEPD2_BW.h>
#include <GxEPD2_7C.h>
#include <WiFi.h>
#include <HTTPClient.h>

// ---- ピン定義 (Wiki より) -----------------------------------------------
#define EPD_SCK_PIN  7
#define EPD_MOSI_PIN 9
#define EPD_CS_PIN   10
#define EPD_DC_PIN   11
#define EPD_RES_PIN  12
#define EPD_BUSY_PIN 13
#define SERIAL_RX    44
#define SERIAL_TX    43

#define BUTTON_KEY0  3
#define BUTTON_KEY1  4
#define BUTTON_KEY2  5

// ボタン3つを OR でまとめた wakeup マスク
#define BUTTON_WAKEUP_MASK \
    ((1ULL << BUTTON_KEY0) | (1ULL << BUTTON_KEY1) | (1ULL << BUTTON_KEY2))

// ---- E1002 用 GxEPD2 ドライバ -------------------------------------------
#define GxEPD2_DISPLAY_CLASS GxEPD2_7C
#define GxEPD2_DRIVER_CLASS  GxEPD2_730c_GDEP073E01

#define MAX_DISPLAY_BUFFER_SIZE 16000
#define MAX_HEIGHT(EPD) \
  (EPD::HEIGHT <= MAX_DISPLAY_BUFFER_SIZE / (EPD::WIDTH / 8) \
    ? EPD::HEIGHT \
    : MAX_DISPLAY_BUFFER_SIZE / (EPD::WIDTH / 8))

SPIClass hspi(HSPI);
GxEPD2_DISPLAY_CLASS<GxEPD2_DRIVER_CLASS, MAX_HEIGHT(GxEPD2_DRIVER_CLASS)>
    display(GxEPD2_DRIVER_CLASS(EPD_CS_PIN, EPD_DC_PIN, EPD_RES_PIN, EPD_BUSY_PIN));

// ---- 設定 ---------------------------------------------------------------
const char* WIFI_SSID     = "wai-wai-fi";
const char* WIFI_PASSWORD = "658mypv8y7y";
const char* IMAGE_URL     = "http://192.168.11.116:8000/render/image.bmp";
const unsigned long UPDATE_INTERVAL_MS = 15UL * 60UL * 1000UL;
// -------------------------------------------------------------------------

// 色パレット (Wiki より)
const uint8_t palette[][3] = {
    {  0,   0,   0},  // BLACK
    {255, 255, 255},  // WHITE
    {  0, 255,   0},  // GREEN
    {  0,   0, 255},  // BLUE
    {255,   0,   0},  // RED
    {255, 255,   0},  // YELLOW
};
const uint16_t epaper_colors[] = {
    GxEPD_BLACK,
    GxEPD_WHITE,
    GxEPD_GREEN,
    GxEPD_BLUE,
    GxEPD_RED,
    GxEPD_YELLOW,
};
const int NUM_COLORS = sizeof(palette) / sizeof(palette[0]);

uint16_t findNearestColor(uint8_t r, uint8_t g, uint8_t b) {
    long minDist = -1;
    int best = 0;
    for (int i = 0; i < NUM_COLORS; i++) {
        long dr = r - palette[i][0];
        long dg = g - palette[i][1];
        long db = b - palette[i][2];
        long dist = dr*dr + dg*dg + db*db;
        if (minDist == -1 || dist < minDist) {
            minDist = dist;
            best = i;
        }
    }
    return epaper_colors[best];
}

// Wiki の drawBmp() を PSRAM バッファ向けに適応
void drawBmpFromBuffer(const uint8_t* buf, size_t bufSize) {
    if (buf[0] != 'B' || buf[1] != 'M') {
        Serial1.println("[BMP] 不正なシグネチャ");
        return;
    }

    uint32_t bmpImageoffset = (uint32_t)buf[10] | ((uint32_t)buf[11]<<8)
                            | ((uint32_t)buf[12]<<16) | ((uint32_t)buf[13]<<24);
    int32_t  bmpWidth       = (int32_t)((uint32_t)buf[18] | ((uint32_t)buf[19]<<8)
                            | ((uint32_t)buf[20]<<16) | ((uint32_t)buf[21]<<24));
    int32_t  bmpHeight      = (int32_t)((uint32_t)buf[22] | ((uint32_t)buf[23]<<8)
                            | ((uint32_t)buf[24]<<16) | ((uint32_t)buf[25]<<24));
    uint16_t bmpDepth       = (uint16_t)(buf[28] | (buf[29]<<8));
    uint32_t compression    = (uint32_t)(buf[30] | (buf[31]<<8) | (buf[32]<<16) | (buf[33]<<24));

    Serial1.printf("[BMP] %dx%d %dbpp compression=%u\n",
                   bmpWidth, bmpHeight, bmpDepth, compression);

    if (compression != 0) {
        Serial1.println("[BMP] 非圧縮BMPのみ対応");
        return;
    }
    if (bmpDepth != 24 && bmpDepth != 32) {
        Serial1.printf("[BMP] 非対応ビット深度: %d (24 or 32 のみ)\n", bmpDepth);
        return;
    }

    bool flip = (bmpHeight > 0); // 正値 = ボトムアップ格納
    if (!flip) bmpHeight = -bmpHeight;

    uint8_t  bytesPerPixel = bmpDepth / 8;
    uint32_t rowSize       = ((uint32_t)bmpWidth * bytesPerPixel + 3) & ~3u;

    display.setFullWindow();
    display.firstPage();
    do {
        for (int16_t row = 0; row < (int16_t)bmpHeight; row++) {
            uint32_t rowpos = flip
                ? (bmpImageoffset + ((uint32_t)bmpHeight - 1 - row) * rowSize)
                : (bmpImageoffset + (uint32_t)row * rowSize);

            const uint8_t* rowPtr = buf + rowpos;
            for (int16_t col = 0; col < (int16_t)bmpWidth; col++) {
                uint8_t b = rowPtr[col * bytesPerPixel];
                uint8_t g = rowPtr[col * bytesPerPixel + 1];
                uint8_t r = rowPtr[col * bytesPerPixel + 2];
                display.drawPixel(col, row, findNearestColor(r, g, b));
            }
        }
    } while (display.nextPage());

    Serial1.println("[EPaper] 表示更新完了");
}

static const size_t BMP_BUF_SIZE = 1200000UL; // 800×480×3 + ヘッダ余裕

bool fetchAndDisplay(const char* url) {
    Serial1.printf("[HTTP] GET %s\n", url);

    HTTPClient http;
    http.begin(url);
    http.setTimeout(30000);

    int code = http.GET();
    if (code != HTTP_CODE_OK) {
        Serial1.printf("[HTTP] Error: %d\n", code);
        http.end();
        return false;
    }

    int contentLength = http.getSize();
    Serial1.printf("[HTTP] Content-Length: %d\n", contentLength);

    uint8_t* buf = (uint8_t*)ps_malloc(BMP_BUF_SIZE);
    if (!buf) {
        Serial1.println("[MEM] ps_malloc 失敗、通常RAMで試行");
        buf = (uint8_t*)malloc(BMP_BUF_SIZE);
    }
    if (!buf) {
        Serial1.println("[MEM] メモリ確保失敗 — Tools > PSRAM > OPI PSRAM を確認");
        http.end();
        return false;
    }

    WiFiClient* stream = http.getStreamPtr();
    size_t received = 0;
    size_t maxRead  = (contentLength > 0)
                    ? min((size_t)contentLength, BMP_BUF_SIZE)
                    : BMP_BUF_SIZE;
    unsigned long deadline = millis() + 30000UL;

    while (received < maxRead && millis() < deadline) {
        int got = stream->read(buf + received, maxRead - received);
        if (got > 0)              received += got;
        else if (!stream->connected()) break;
        else                      delay(1);
    }
    http.end();

    Serial1.printf("[HTTP] 受信: %u bytes\n", received);

    if (received < 54) {
        Serial1.println("[HTTP] データ不足");
        free(buf);
        return false;
    }

    drawBmpFromBuffer(buf, received);
    free(buf);
    return true;
}

void showMessage(const char* msg) {
    display.setFullWindow();
    display.firstPage();
    do {
        display.fillScreen(GxEPD_WHITE);
        display.setCursor(10, 30);
        display.setTextColor(GxEPD_BLACK);
        display.print(msg);
    } while (display.nextPage());
}

void goToSleep() {
    Serial1.printf("[Sleep] %lu分後に起動 (またはボタンで即時更新)\n",
                   UPDATE_INTERVAL_MS / 60000UL);
    Serial1.flush();

    display.hibernate();
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);

    // ボタン押下でも起動できるようにする (LOW = 押された)
    esp_sleep_enable_ext1_wakeup(BUTTON_WAKEUP_MASK, ESP_EXT1_WAKEUP_ANY_LOW);
    esp_sleep_enable_timer_wakeup((uint64_t)UPDATE_INTERVAL_MS * 1000ULL);
    esp_deep_sleep_start();
}

void setup() {
    Serial1.begin(115200, SERIAL_8N1, SERIAL_RX, SERIAL_TX);
    delay(500);

    // 起動原因をログ出力
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    if (cause == ESP_SLEEP_WAKEUP_EXT1) {
        uint64_t mask = esp_sleep_get_ext1_wakeup_status();
        if      (mask & (1ULL << BUTTON_KEY0)) Serial1.println("=== ボタン KEY0 で起動 ===");
        else if (mask & (1ULL << BUTTON_KEY1)) Serial1.println("=== ボタン KEY1 で起動 ===");
        else if (mask & (1ULL << BUTTON_KEY2)) Serial1.println("=== ボタン KEY2 で起動 ===");
    } else if (cause == ESP_SLEEP_WAKEUP_TIMER) {
        Serial1.println("=== タイマーで起動 ===");
    } else {
        Serial1.println("=== 初回起動 ===");
    }

    // ボタンピンを入力設定
    pinMode(BUTTON_KEY0, INPUT);
    pinMode(BUTTON_KEY1, INPUT);
    pinMode(BUTTON_KEY2, INPUT);

    hspi.begin(EPD_SCK_PIN, -1, EPD_MOSI_PIN, -1);
    display.epd2.selectSPI(hspi, SPISettings(4000000, MSBFIRST, SPI_MODE0));
    display.init(0);
    display.setRotation(0);

    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    Serial1.print("[WiFi] 接続中");

    unsigned long t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
        delay(500);
        Serial1.print('.');
    }
    Serial1.println();

    if (WiFi.status() != WL_CONNECTED) {
        Serial1.println("[WiFi] 接続失敗");
        showMessage("WiFi FAILED");
    } else {
        Serial1.println("[WiFi] 接続完了: " + WiFi.localIP().toString());
        if (!fetchAndDisplay(IMAGE_URL)) {
            showMessage("Image load failed");
        }
    }

    goToSleep();
}

void loop() {}
