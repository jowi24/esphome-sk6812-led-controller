#pragma once

#ifdef USE_ESP32

#include "esphome/components/light/addressable_light.h"
#include "esphome/components/light/channel_colors.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/version.h"

#include <driver/spi_master.h>

// ESPHome 2026.11 replaced get_view_internal() with color accessors (esphome/esphome#21447)
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2026, 11, 0)
#define ESP32_SPI_LED_STRIP_USE_ACCESSOR
#endif

namespace esphome::esp32_spi_led_strip {

class ESP32SPILEDStripLightOutput final : public light::AddressableLight {
 public:
  void setup() override;
  void write_state(light::LightState *state) override;
  float get_setup_priority() const override { return setup_priority::HARDWARE; }
  void dump_config() override;

  int32_t size() const override { return this->num_leds_; }
  light::LightTraits get_traits() override {
    auto traits = light::LightTraits();
    if (this->colors_().has_white()) {
      traits.set_supported_color_modes({light::ColorMode::RGB_WHITE, light::ColorMode::WHITE});
    } else {
      traits.set_supported_color_modes({light::ColorMode::RGB});
    }
    return traits;
  }

  void set_pin(uint8_t pin) { this->pin_ = pin; }
  void set_num_leds(uint16_t num_leds) { this->num_leds_ = num_leds; }
  void set_channel_colors(light::ChannelColors channel_colors) { this->colors_() = channel_colors; }
  void set_max_refresh_rate(uint32_t interval_us) { this->max_refresh_rate_ = interval_us; }

  void clear_effect_data() override {
    uint8_t *effect_data = this->effect_data_();
    if (effect_data != nullptr)
      memset(effect_data, 0, this->num_leds_);
  }

 protected:
#ifdef ESP32_SPI_LED_STRIP_USE_ACCESSOR
  light::ChannelColors &colors_() { return this->internal_accessor_.channel_colors; }
  const light::ChannelColors &colors_() const { return this->internal_accessor_.channel_colors; }
  uint8_t *color_data_() const { return this->internal_accessor_.color_data; }
  uint8_t *effect_data_() const { return this->internal_accessor_.effect_data; }

  light::CorrectedBufferColorAccessor internal_accessor_{nullptr, nullptr, {0, 1, 2}, &this->correction_};
#else
  light::ChannelColors &colors_() { return this->channel_colors_; }
  const light::ChannelColors &colors_() const { return this->channel_colors_; }
  uint8_t *color_data_() const { return this->buf_; }
  uint8_t *effect_data_() const { return this->effect_buf_; }
  light::ESPColorView get_view_internal(int32_t index) const override;

  uint8_t *buf_{nullptr};
  uint8_t *effect_buf_{nullptr};
  light::ChannelColors channel_colors_{0, 1, 2, light::ChannelColors::NO_WHITE};
#endif

  size_t get_buffer_size_() const { return this->num_leds_ * this->colors_().bytes_per_led(); }
  bool wait_done_(TickType_t ticks);

  uint8_t *tx_buf_{nullptr};  // DMA-capable, 4 SPI bytes per LED byte plus reset gaps
  size_t tx_size_{0};
  spi_device_handle_t spi_{nullptr};
  spi_transaction_t trans_{};
  bool pending_{false};

  uint8_t pin_;
  uint16_t num_leds_;
  uint32_t last_refresh_{0};
  uint32_t max_refresh_rate_{0};
};

}  // namespace esphome::esp32_spi_led_strip

#endif  // USE_ESP32
