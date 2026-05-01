/*
 * reTerminal E1002 — HTTP画像取得・表示
 *
 * ボード  : XIAO ESP32-S3
 * ディスプレイ: 7.3インチ 6色電子ペーパー 800×480 (UC8179C)
 * ライブラリ : Seeed_GFX (TFT_eSPI ベース), WiFi, HTTPClient
 *
 * BMPファイルをPSRAMに全ダウンロードしてから描画する。
 * ストリーム途中切断の影響を受けない。
 */

#include "TFT_eSPI.h"
#include <WiFi.h>
#include <HTTPClient.h>

#ifdef EPAPER_ENABLE

#define BOARD_SCREEN_COMBO 521  // reTerminal E1002 (UC8179C)

// ---- 設定 ---------------------------------------------------------------
const char* WIFI_SSID = "wai-wai-fi";
const char* WIFI_PASSWORD = "658mypv8y7y";
const char* IMAGE_URL = "http://192.168.11.116:8000/render/image.bmp";
const unsigned long UPDATE_INTERVAL_MS = 15UL * 60UL * 1000UL;
// -------------------------------------------------------------------------

EPaper epaper;

uint16_t nearestEpaperColor(uint8_t r, uint8_t g, uint8_t b) {
  struct Ref {
    uint8_t r, g, b;
    uint16_t color;
  };
  static const Ref palette[] = {
    { 255, 255, 255, TFT_WHITE },
    { 0, 0, 0, TFT_BLACK },
    { 255, 255, 0, TFT_YELLOW },
    { 0, 255, 0, TFT_GREEN },
    { 0, 0, 255, TFT_BLUE },
    { 255, 0, 0, TFT_RED },
  };
  uint16_t best = TFT_WHITE;
  long minDist = LONG_MAX;
  for (const auto& p : palette) {
    long d = (long)(r - p.r) * (r - p.r) + (long)(g - p.g) * (g - p.g) + (long)(b - p.b) * (b - p.b);
    if (d < minDist) {
      minDist = d;
      best = p.color;
    }
  }
  return best;
}

void showMessage(const char* msg) {
  epaper.fillScreen(TFT_WHITE);
  epaper.setTextColor(TFT_BLACK);
  epaper.setTextSize(2);
  epaper.drawString(msg, 10, 10);
  epaper.update();
}

// 800×480 24bpp BMP の最大サイズ (800*480*3 + ヘッダ余裕)
static const size_t BMP_BUF_SIZE = 1200000UL;

bool fetchAndDisplay(const char* url) {
  Serial.printf("[HTTP] GET %s\n", url);

  HTTPClient http;
  http.begin(url);
  http.setTimeout(30000);

  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    Serial.printf("[HTTP] Error: %d\n", code);
    http.end();
    return false;
  }

  int contentLength = http.getSize();  // -1 = Content-Length なし（chunked等）
  Serial.printf("[HTTP] Content-Length: %d\n", contentLength);

  // ---- バッファ確保（PSRAMを優先、なければ通常RAM）--------------------
  uint8_t* buf = (uint8_t*)ps_malloc(BMP_BUF_SIZE);
  if (!buf) {
    Serial.println("[MEM] ps_malloc 失敗、通常RAMで試行");
    buf = (uint8_t*)malloc(BMP_BUF_SIZE);
  }
  if (!buf) {
    Serial.println("[MEM] メモリ確保失敗");
    Serial.println("      IDE: Tools > Partition Scheme > Huge APP を試してください");
    http.end();
    return false;
  }

  // ---- ダウンロード（Content-Length 既知・不明どちらも対応）-----------
  WiFiClient* stream = http.getStreamPtr();
  size_t received = 0;
  size_t maxRead = (contentLength > 0) ? min((size_t)contentLength, BMP_BUF_SIZE)
                                       : BMP_BUF_SIZE;
  unsigned long deadline = millis() + 30000UL;

  while (received < maxRead && millis() < deadline) {
    int got = stream->read(buf + received, maxRead - received);
    if (got > 0) {
      received += got;
      // Content-Length 不明の場合は接続が閉じたら完了
    } else if (!stream->connected()) {
      break;
    } else {
      delay(1);
    }
  }
  http.end();

  Serial.printf("[HTTP] 受信: %u bytes\n", received);

  if (received < 54) {
    Serial.println("[HTTP] データ不足");
    free(buf);
    return false;
  }

  // ---- BMP 解析（バッファから直接読む）----------------------------------
  if (buf[0] != 'B' || buf[1] != 'M') {
    Serial.println("[BMP] 不正なシグネチャ");
    free(buf);
    return false;
  }

  uint32_t dataOfs = (uint32_t)buf[10] | ((uint32_t)buf[11] << 8)
                     | ((uint32_t)buf[12] << 16) | ((uint32_t)buf[13] << 24);
  int32_t imgW = (int32_t)((uint32_t)buf[18] | ((uint32_t)buf[19] << 8)
                           | ((uint32_t)buf[20] << 16) | ((uint32_t)buf[21] << 24));
  int32_t imgH = (int32_t)((uint32_t)buf[22] | ((uint32_t)buf[23] << 8)
                           | ((uint32_t)buf[24] << 16) | ((uint32_t)buf[25] << 24));
  uint16_t bpp = (uint16_t)(buf[28] | (buf[29] << 8));

  Serial.printf("[BMP] %dx%d %dbpp, dataOfs=%u\n", imgW, imgH, bpp, dataOfs);

  if (bpp != 24) {
    Serial.println("[BMP] 24bit BMP のみ対応");
    free(buf);
    return false;
  }

  bool bottomUp = (imgH > 0);
  if (!bottomUp) imgH = -imgH;

  int rowBytes = ((imgW * 3 + 3) / 4) * 4;

  epaper.fillScreen(TFT_WHITE);

  for (int srcRow = 0; srcRow < imgH; srcRow++) {
    int dstY = bottomUp ? (imgH - 1 - srcRow) : srcRow;
    uint8_t* row = buf + dataOfs + (size_t)srcRow * rowBytes;

    for (int x = 0; x < imgW; x++) {
      uint8_t b = row[x * 3];
      uint8_t g = row[x * 3 + 1];
      uint8_t r = row[x * 3 + 2];
      epaper.drawPixel(x, dstY, nearestEpaperColor(r, g, b));
    }
  }

  free(buf);

  epaper.update();
  Serial.println("[EPaper] 表示更新完了");
  return true;
}

void goToSleep() {
    Serial.printf("[Sleep] %lu分後に起動\n", UPDATE_INTERVAL_MS / 60000UL);
    Serial.flush();

    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);

    esp_sleep_enable_timer_wakeup((uint64_t)UPDATE_INTERVAL_MS * 1000ULL); // ms → μs
    esp_deep_sleep_start(); // ここで停止、次は setup() から再起動
}

void setup() {
    Serial.begin(115200);

    epaper.begin();

    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    Serial.print("[WiFi] 接続中");

    unsigned long t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
        delay(500);
        Serial.print('.');
    }
    Serial.println();

    if (WiFi.status() != WL_CONNECTED) {
        showMessage("WiFi FAILED");
        Serial.println("[WiFi] 接続失敗");
    } else {
        Serial.println("[WiFi] 接続完了: " + WiFi.localIP().toString());
        if (!fetchAndDisplay(IMAGE_URL)) {
            showMessage("Image load failed");
        }
    }

    goToSleep();
}

void loop() {
    // deep sleep を使うため loop は実行されない
}

#endif  // EPAPER_ENABLE
