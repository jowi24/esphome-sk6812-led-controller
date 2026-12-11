#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/select/select.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

namespace esphome::husb238_pd {

static constexpr uint8_t NUM_PDO = 6;
static constexpr uint8_t PDO_VOLTS[NUM_PDO] = {5, 9, 12, 15, 18, 20};

struct Status {
  bool ok{false};
  uint8_t contract_v{0};  // 0 = no PD contract
  uint16_t contract_ma{0};
  bool attached{false};
  uint8_t pd_response{0};
  bool type_c_5v{false};
  uint16_t type_c_5v_ma{0};  // 0 = default USB current
  uint16_t pdo_ma[NUM_PDO]{};  // 0 = not offered
};

class Husb238VoltageSelect;

class Husb238PD : public PollingComponent, public i2c::I2CDevice {
 public:
  void set_voltage_select(Husb238VoltageSelect *s) { this->voltage_select_ = s; }
  void set_contract_voltage_sensor(sensor::Sensor *s) { this->contract_voltage_sensor_ = s; }
  void set_contract_current_sensor(sensor::Sensor *s) { this->contract_current_sensor_ = s; }
  void set_contract_power_sensor(sensor::Sensor *s) { this->contract_power_sensor_ = s; }
  void set_status_text_sensor(text_sensor::TextSensor *s) { this->status_text_sensor_ = s; }
  void set_source_capabilities_text_sensor(text_sensor::TextSensor *s) { this->source_caps_text_sensor_ = s; }

  void setup() override;
  void update() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  /// Requests a fixed voltage. With remember, it becomes the voltage requested after every boot.
  void request_voltage(uint8_t volts, bool remember);

  const Status &get_status() const { return this->status_; }
  bool is_switching() const { return this->switching_; }

 protected:
  bool read_status_();
  void publish_();
  void finish_switch_(bool ok, const char *message);
  void set_message_(const char *fmt, ...) __attribute__((format(printf, 2, 3)));

  Husb238VoltageSelect *voltage_select_{nullptr};
  sensor::Sensor *contract_voltage_sensor_{nullptr};
  sensor::Sensor *contract_current_sensor_{nullptr};
  sensor::Sensor *contract_power_sensor_{nullptr};
  text_sensor::TextSensor *status_text_sensor_{nullptr};
  text_sensor::TextSensor *source_caps_text_sensor_{nullptr};

  Status status_;
  ESPPreferenceObject target_pref_;
  ESPPreferenceObject pending_pref_;
  uint8_t target_v_{0};  // 0 = keep what the HUSB238 negotiated
  bool boot_request_done_{false};
  bool boot_blocked_{false};

  bool switching_{false};
  bool switch_remember_{false};
  uint8_t switch_v_{0};
  uint8_t switch_stable_{0};
  uint32_t switch_start_{0};
  uint32_t switch_last_check_{0};
  char message_[64]{};
};

class Husb238VoltageSelect : public select::Select, public Parented<Husb238PD> {
 protected:
  void control(size_t index) override;
};

}  // namespace esphome::husb238_pd
