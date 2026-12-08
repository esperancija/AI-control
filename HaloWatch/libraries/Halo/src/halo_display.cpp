#include "halo_internal.h"
#include <SPI.h>
#include <esp_timer.h>

namespace {
constexpr int PanelWidth = 320;
constexpr int PanelHeight = 480;
constexpr int Top = (PanelHeight - PanelWidth) / 2;
constexpr uint32_t TickUs = 33333;
SPISettings settings(40000000, MSBFIRST, SPI_MODE0);
uint16_t logical[HALO_W * HALO_ROWS];
uint16_t pixels[PanelWidth * HALO_ROWS];
uint16_t source[PanelWidth];
uint64_t clockStart;
uint8_t brightness;
bool visible;
int scaleEdge(int x) { return (x * PanelWidth + HALO_W - 1) / HALO_W; }

void command(uint8_t code, const uint8_t *data = nullptr, size_t count = 0) {
  digitalWrite(46, LOW);
  SPI.transfer(code);
  if (!count) return;
  digitalWrite(46, HIGH);
  SPI.writeBytes(data, count);
}

void window(int x, int y, int w, int h) {
  const int right = x + w - 1, bottom = y + h - 1;
  const uint8_t columns[] = {uint8_t(x >> 8), uint8_t(x), uint8_t(right >> 8), uint8_t(right)};
  const uint8_t rows[] = {uint8_t(y >> 8), uint8_t(y), uint8_t(bottom >> 8), uint8_t(bottom)};
  command(0x2a, columns, sizeof(columns));
  command(0x2b, rows, sizeof(rows));
  command(0x2c);
  digitalWrite(46, HIGH);
}
void select() {
  SPI.beginTransaction(settings);
  digitalWrite(10, LOW);
}
void deselect() {
  digitalWrite(10, HIGH);
  SPI.endTransaction();
}
void panelCommand(uint8_t code, std::initializer_list<uint8_t> data = {}) {
  select();
  command(code, data.begin(), data.size());
  deselect();
}
}

bool hd_begin(uint32_t, int, uint8_t level) {
  pinMode(10, OUTPUT);
  digitalWrite(10, HIGH);
  pinMode(46, OUTPUT);
  pinMode(45, OUTPUT);
  digitalWrite(45, LOW);
  if (!ledcAttach(45, 12000, 8)) return false;
  SPI.begin(12, 13, 11, 10);
  panelCommand(0x01);
  delay(150);
  panelCommand(0x11);
  delay(120);
  panelCommand(0xf0, {0xc3});
  panelCommand(0xf0, {0x96});
  panelCommand(0x36, {0x48});  // BGR and column-order reversal (MX).
  panelCommand(0x3a, {0x05});
  panelCommand(0xb0, {0x80});
  panelCommand(0xb6, {0x00, 0x02});
  panelCommand(0xb5, {0x02, 0x03, 0x00, 0x04});
  panelCommand(0xb1, {0x80, 0x10});
  panelCommand(0xb4, {0x00});
  panelCommand(0xb7, {0xc6});
  panelCommand(0xc5, {0x1c});
  panelCommand(0xe4, {0x31});
  panelCommand(0xe8, {0x40, 0x8a, 0x00, 0x00, 0x29, 0x19, 0xa5, 0x33});
  panelCommand(0xc2, {0xa7});
  panelCommand(0xe0, {0xf0, 0x09, 0x13, 0x12, 0x12, 0x2b, 0x3c, 0x44, 0x4b, 0x1b, 0x18, 0x17, 0x1d, 0x21});
  panelCommand(0xe1, {0xf0, 0x09, 0x13, 0x0c, 0x0d, 0x27, 0x3b, 0x44, 0x4d, 0x0b, 0x17, 0x17, 0x1d, 0x21});
  panelCommand(0x21);
  panelCommand(0xf0, {0x3c});
  panelCommand(0xf0, {0x69});
  panelCommand(0x13);
  select();
  window(0, 0, PanelWidth, PanelHeight);
  for (int y = 0; y < PanelHeight; ++y) SPI.writeBytes(reinterpret_cast<uint8_t *>(pixels), PanelWidth * 2);
  deselect();
  for (int x = 0; x < PanelWidth; ++x) source[x] = x * HALO_W / PanelWidth;
  brightness = level;
  hd_set_power(true);
  clockStart = esp_timer_get_time();
  LOG("display: ES3C40P ST7796S 320x480, SPI 40 MHz, software frame clock\n");
  return true;
}

uint16_t *hd_buffer() { return logical; }
void hd_send(int x, int y, int w, int rows) {
  const int left = scaleEdge(x), right = scaleEdge(x + w);
  const int top = scaleEdge(y), bottom = scaleEdge(y + rows);
  if (left == right || top == bottom) return;
  uint16_t *out = pixels;
  for (int py = top; py < bottom; ++py) {
    const uint16_t *row = logical + (py * HALO_H / PanelWidth - y) * w;
    for (int px = left; px < right; ++px) *out++ = row[source[px] - x];
  }
  select();
  window(left, top + Top, right - left, bottom - top);
  SPI.writeBytes(reinterpret_cast<uint8_t *>(pixels), size_t(out - pixels) * 2);
  deselect();
}
void hd_wait_idle() {}
void hd_set_brightness(uint8_t level) {
  brightness = level;
  if (visible) ledcWrite(45, brightness);
}
void hd_set_power(bool on) {
  if (!on) ledcWrite(45, 0);
  panelCommand(on ? 0x29 : 0x28);
  visible = on;
  if (on) ledcWrite(45, brightness);
}
int hd_buffers() { return 1; }
void hd_state(int *flight, int *queued, int *free) { *flight = *queued = 0; *free = 1; }
void hd_regs(char *out, int n) { snprintf(out, n, "ST7796S SPI"); }
uint32_t hd_te_count() { return (esp_timer_get_time() - clockStart) / TickUs; }
uint32_t hd_te_period() { return TickUs; }
uint32_t hd_te_blank() { return 0; }
void hd_te_snapshot(uint32_t *count, uint32_t *rise) {
  *count = hd_te_count();
  *rise = clockStart + uint64_t(*count) * TickUs;
}
uint32_t hd_te_rise() {
  uint32_t count, rise;
  hd_te_snapshot(&count, &rise);
  return rise;
}
bool hd_wait_te(uint32_t count, uint32_t timeout) {
  const uint32_t start = millis();
  while (int32_t(hd_te_count() - count) < 0 && millis() - start < timeout) vTaskDelay(1);
  return int32_t(hd_te_count() - count) >= 0;
}
