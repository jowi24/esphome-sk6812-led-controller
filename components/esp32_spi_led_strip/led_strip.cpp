#ifdef USE_ESP32

#include "led_strip.h"

#include "esphome/core/log.h"

#include <cstring>
#include <esp_heap_caps.h>

namespace esphome::esp32_spi_led_strip {

static const char *const TAG = "esp32_spi_led_strip";

// 3.2 MHz SPI clock, 4 SPI bits per LED bit (312.5 ns each):
//   0 -> 1000 (0.31 us high, 0.94 us low), 1 -> 1100 (0.63 us high, 0.63 us low)
// Fits SK6812 and WS2812 timing. One SPI byte encodes two LED bits.
static constexpr uint32_t SPI_CLOCK_HZ = 3200000;
static constexpr uint8_t LUT[4] = {0x88, 0x8C, 0xC8, 0xCC};
// 40 zero bytes = 100 us low before and after the frame (reset needs > 80 us)
static constexpr size_t RESET_BYTES = 40;

void ESP32SPILEDStripLightOutput::setup() {
  size_t buffer_size = this->get_buffer_size_();
  RAMAllocator<uint8_t> allocator(RAMAllocator<uint8_t>::ALLOC_INTERNAL);
#ifdef ESP32_SPI_LED_STRIP_USE_ACCESSOR
  bool ok = this->internal_accessor_.allocate(allocator, this->num_leds_);
#else
  this->buf_ = allocator.allocate(buffer_size);
  this->effect_buf_ = allocator.allocate(this->num_leds_);
  bool ok = this->buf_ != nullptr && this->effect_buf_ != nullptr;
#endif
  this->tx_size_ = RESET_BYTES + buffer_size * 4 + RESET_BYTES;
  this->tx_buf_ = static_cast<uint8_t *>(heap_caps_malloc(this->tx_size_, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  if (!ok || this->tx_buf_ == nullptr) {
    ESP_LOGE(TAG, "Cannot allocate LED buffers");
    this->mark_failed();
    return;
  }
  memset(this->color_data_(), 0, buffer_size);
  this->clear_effect_data();
  memset(this->tx_buf_, 0, this->tx_size_);
#ifdef ESP32_SPI_LED_STRIP_USE_ACCESSOR
  this->accessor_ = &this->internal_accessor_;
#endif

  spi_bus_config_t bus = {};
  bus.mosi_io_num = this->pin_;
  bus.miso_io_num = -1;
  bus.sclk_io_num = -1;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.max_transfer_sz = this->tx_size_;
  esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "spi_bus_initialize failed: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }

  spi_device_interface_config_t dev = {};
  dev.clock_speed_hz = SPI_CLOCK_HZ;
  dev.mode = 0;
  dev.spics_io_num = -1;
  dev.queue_size = 1;
  err = spi_bus_add_device(SPI2_HOST, &dev, &this->spi_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "spi_bus_add_device failed: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }
}

bool ESP32SPILEDStripLightOutput::wait_done_(TickType_t ticks) {
  if (!this->pending_)
    return true;
  spi_transaction_t *result;
  if (spi_device_get_trans_result(this->spi_, &result, ticks) != ESP_OK)
    return false;
  this->pending_ = false;
  return true;
}

void ESP32SPILEDStripLightOutput::write_state(light::LightState *state) {
  uint32_t now = micros();
  if (this->max_refresh_rate_ != 0 && (now - this->last_refresh_) < this->max_refresh_rate_) {
    this->schedule_show();
    return;
  }
  // The previous frame (80 RGBW LEDs: ~3.4 ms) is still being sent: retry in the next loop instead of blocking.
  if (!this->wait_done_(0)) {
    this->schedule_show();
    return;
  }
  this->last_refresh_ = now;
  this->mark_shown_();

  const uint8_t *src = this->color_data_();
  uint8_t *out = this->tx_buf_ + RESET_BYTES;
  for (size_t i = 0, n = this->get_buffer_size_(); i < n; i++) {
    uint8_t b = src[i];
    *out++ = LUT[(b >> 6) & 3];
    *out++ = LUT[(b >> 4) & 3];
    *out++ = LUT[(b >> 2) & 3];
    *out++ = LUT[b & 3];
  }

  memset(&this->trans_, 0, sizeof(this->trans_));
  this->trans_.length = this->tx_size_ * 8;
  this->trans_.tx_buffer = this->tx_buf_;
  esp_err_t err = spi_device_queue_trans(this->spi_, &this->trans_, 0);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "SPI queue error: %s", esp_err_to_name(err));
    this->status_set_warning();
    return;
  }
  this->pending_ = true;
  this->status_clear_warning();
}

#ifndef ESP32_SPI_LED_STRIP_USE_ACCESSOR
light::ESPColorView ESP32SPILEDStripLightOutput::get_view_internal(int32_t index) const {
  const light::ChannelColors &colors = this->channel_colors_;
  uint8_t *led = this->buf_ + (index * colors.bytes_per_led());
  return {led + colors.r,
          led + colors.g,
          led + colors.b,
          colors.has_white() ? led + colors.w : nullptr,
          &this->effect_buf_[index],
          &this->correction_};
}
#endif

void ESP32SPILEDStripLightOutput::dump_config() {
  char channel_colors[5];
  ESP_LOGCONFIG(TAG,
                "ESP32 SPI LED Strip (DMA):\n"
                "  Pin: %u\n"
                "  Channel colors: %s\n"
                "  Number of LEDs: %u\n"
                "  Max refresh rate: %" PRIu32 " us",
                this->pin_, this->colors_().to_string(channel_colors), this->num_leds_,
                this->max_refresh_rate_);
}

}  // namespace esphome::esp32_spi_led_strip

#endif  // USE_ESP32
