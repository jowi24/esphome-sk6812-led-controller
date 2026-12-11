#include "husb238_pd.h"

#include <cinttypes>
#include <cstdarg>
#include <cstdio>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::husb238_pd {

static const char *const TAG = "husb238_pd";

// Register map: Hynetek "HUSB238 Register Information" Rev. 1.1
static constexpr uint8_t REG_PD_STATUS0 = 0x00;
static constexpr uint8_t REG_PD_STATUS1 = 0x01;
static constexpr uint8_t REG_SRC_PDO_5V = 0x02;  // 0x02..0x07: 5, 9, 12, 15, 18, 20 V
static constexpr uint8_t REG_SRC_PDO = 0x08;
static constexpr uint8_t REG_GO_COMMAND = 0x09;
static constexpr uint8_t GO_REQUEST_PDO = 0x01;
// PDO_SELECT in SRC_PDO[7:4]; the codes are not consecutive
static constexpr uint8_t PDO_SELECT[NUM_PDO] = {0x10, 0x20, 0x30, 0x80, 0x90, 0xA0};
static constexpr uint16_t CURRENT_MA[16] = {500,  700,  1000, 1250, 1500, 1750, 2000, 2250,
                                            2500, 2750, 3000, 3250, 3500, 4000, 4500, 5000};
static constexpr uint16_t TYPE_C_5V_MA[4] = {0, 1500, 2400, 3000};
static const char *const PD_RESPONSE[8] = {"no response",    "success",          "reserved", "invalid command",
                                           "not supported", "transaction fail", "reserved", "reserved"};

static constexpr uint32_t SWITCH_TIMEOUT_MS = 3000;
static constexpr uint32_t SWITCH_CHECK_MS = 50;
static constexpr uint8_t SWITCH_STABLE_READS = 3;
static constexpr uint32_t BOOT_CONTRACT_WAIT_MS = 15000;

static int8_t volt_index(uint8_t volts) {
  for (uint8_t i = 0; i < NUM_PDO; i++) {
    if (PDO_VOLTS[i] == volts)
      return i;
  }
  return -1;
}

void Husb238PD::setup() {
  this->target_pref_ = global_preferences->make_preference<uint8_t>(fnv1_hash("husb238_pd_target"), true);
  this->pending_pref_ = global_preferences->make_preference<uint8_t>(fnv1_hash("husb238_pd_pending"), true);
  if (!this->target_pref_.load(&this->target_v_) || volt_index(this->target_v_) < 0)
    this->target_v_ = 0;
  uint8_t pending = 0;
  if (this->pending_pref_.load(&pending) && pending != 0) {
    // A reset during the last switch (e.g. the supply collapsed): do not try the same again on every boot
    this->boot_blocked_ = true;
    this->set_message_("switch to %u V was interrupted by a reset, not requested at boot", pending);
    ESP_LOGW(TAG, "%s", this->message_);
    pending = 0;
    this->pending_pref_.save(&pending);
    global_preferences->sync();
  }
  if (!this->read_status_())
    ESP_LOGW(TAG, "HUSB238 not responding");
  this->disable_loop();
}

bool Husb238PD::read_status_() {
  uint8_t regs[REG_SRC_PDO_5V + NUM_PDO];
  for (uint8_t r = 0; r < sizeof(regs); r++) {
    if (this->read_register(r, &regs[r], 1) != i2c::ERROR_OK) {
      this->status_.ok = false;
      return false;
    }
  }
  Status &s = this->status_;
  s.ok = true;
  const uint8_t vcode = regs[REG_PD_STATUS0] >> 4;
  s.contract_v = (vcode >= 1 && vcode <= NUM_PDO) ? PDO_VOLTS[vcode - 1] : 0;
  s.contract_ma = s.contract_v ? CURRENT_MA[regs[REG_PD_STATUS0] & 0x0F] : 0;
  const uint8_t s1 = regs[REG_PD_STATUS1];
  s.attached = s1 & 0x40;
  s.pd_response = (s1 >> 3) & 0x07;
  s.type_c_5v = s1 & 0x04;
  s.type_c_5v_ma = TYPE_C_5V_MA[s1 & 0x03];
  for (uint8_t i = 0; i < NUM_PDO; i++) {
    const uint8_t p = regs[REG_SRC_PDO_5V + i];
    s.pdo_ma[i] = (p & 0x80) ? CURRENT_MA[p & 0x0F] : 0;
  }
  return true;
}

void Husb238PD::update() {
  if (this->switching_)
    return;
  const uint8_t old_v = this->status_.contract_v;
  const bool old_ok = this->status_.ok;
  this->read_status_();
  if (this->status_.contract_v != old_v || this->status_.ok != old_ok) {
    if (!this->status_.ok)
      ESP_LOGW(TAG, "HUSB238 not responding");
    else
      ESP_LOGI(TAG, "Contract: %u V / %u mA", this->status_.contract_v, this->status_.contract_ma);
  }

  if (!this->boot_request_done_ && (this->status_.contract_v != 0 || millis() > BOOT_CONTRACT_WAIT_MS)) {
    this->boot_request_done_ = true;
    if (this->target_v_ != 0 && this->status_.contract_v != 0 && this->target_v_ != this->status_.contract_v) {
      if (this->boot_blocked_) {
        ESP_LOGW(TAG, "Boot: %u V not requested (last switch was interrupted)", this->target_v_);
      } else {
        ESP_LOGI(TAG, "Boot: requesting stored %u V", this->target_v_);
        this->request_voltage(this->target_v_, false);
        return;
      }
    }
  }
  this->publish_();
}

void Husb238PD::request_voltage(uint8_t volts, bool remember) {
  const int8_t idx = volt_index(volts);
  if (this->switching_) {
    this->set_message_("switch to %u V still running", this->switch_v_);
  } else if (idx < 0) {
    this->set_message_("%u V is not a PD voltage", volts);
  } else if (!this->read_status_()) {
    this->set_message_("I2C error");
  } else if (this->status_.contract_v == 0) {
    this->set_message_("no PD contract, source offers 5 V only");
  } else if (this->status_.pdo_ma[idx] == 0) {
    this->set_message_("%u V not offered by the source", volts);
  } else if (this->status_.contract_v == volts) {
    if (remember && this->target_v_ != volts) {
      this->target_v_ = volts;
      this->target_pref_.save(&this->target_v_);
    }
    this->message_[0] = '\0';
    this->publish_();
    return;
  } else {
    // Stored before the request: if the board resets during the switch, the next boot sees it
    uint8_t pending = volts;
    this->pending_pref_.save(&pending);
    global_preferences->sync();
    if (!this->write_byte(REG_SRC_PDO, PDO_SELECT[idx]) || !this->write_byte(REG_GO_COMMAND, GO_REQUEST_PDO)) {
      this->finish_switch_(false, "I2C write error");
      return;
    }
    ESP_LOGI(TAG, "Requesting %u V", volts);
    this->switching_ = true;
    this->switch_remember_ = remember;
    this->switch_v_ = volts;
    this->switch_stable_ = 0;
    this->switch_start_ = this->switch_last_check_ = millis();
    this->set_message_("switching to %u V", volts);
    this->publish_();
    this->enable_loop();
    return;
  }
  ESP_LOGW(TAG, "Request %u V rejected: %s", volts, this->message_);
  this->publish_();  // also puts the select back to the actual voltage
}

void Husb238PD::loop() {
  if (!this->switching_) {
    this->disable_loop();
    return;
  }
  const uint32_t now = millis();
  if (now - this->switch_last_check_ < SWITCH_CHECK_MS)
    return;
  this->switch_last_check_ = now;
  uint8_t s0;
  if (this->read_register(REG_PD_STATUS0, &s0, 1) == i2c::ERROR_OK) {
    const uint8_t vcode = s0 >> 4;
    const uint8_t v = (vcode >= 1 && vcode <= NUM_PDO) ? PDO_VOLTS[vcode - 1] : 0;
    this->switch_stable_ = (v == this->switch_v_) ? this->switch_stable_ + 1 : 0;
    if (this->switch_stable_ >= SWITCH_STABLE_READS) {
      this->finish_switch_(true, "");
      return;
    }
  } else {
    this->switch_stable_ = 0;
  }
  if (now - this->switch_start_ >= SWITCH_TIMEOUT_MS)
    this->finish_switch_(false, "timeout, contract not confirmed");
}

void Husb238PD::finish_switch_(bool ok, const char *message) {
  const uint32_t duration = millis() - this->switch_start_;
  this->switching_ = false;
  uint8_t pending = 0;
  this->pending_pref_.save(&pending);
  if (ok && this->switch_remember_) {
    this->target_v_ = this->switch_v_;
    this->target_pref_.save(&this->target_v_);
  }
  global_preferences->sync();
  this->read_status_();
  if (ok) {
    this->message_[0] = '\0';
    ESP_LOGI(TAG, "Switched to %u V in %" PRIu32 " ms (%u mA)", this->switch_v_, duration, this->status_.contract_ma);
  } else {
    this->set_message_("switch to %u V failed: %s", this->switch_v_, message);
    ESP_LOGW(TAG, "%s (PD response: %s)", this->message_, PD_RESPONSE[this->status_.pd_response]);
  }
  this->publish_();
}

void Husb238PD::set_message_(const char *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  vsnprintf(this->message_, sizeof(this->message_), fmt, args);
  va_end(args);
}

void Husb238PD::publish_() {
  const Status &s = this->status_;
  if (this->contract_voltage_sensor_ != nullptr)
    this->contract_voltage_sensor_->publish_state(s.ok ? (s.contract_v ? s.contract_v : 5.0f) : NAN);
  if (this->contract_current_sensor_ != nullptr) {
    const uint16_t ma = s.contract_v ? s.contract_ma : s.type_c_5v_ma;
    this->contract_current_sensor_->publish_state(s.ok && ma ? ma / 1000.0f : NAN);
  }
  if (this->contract_power_sensor_ != nullptr) {
    const float w = s.contract_v ? s.contract_v * s.contract_ma / 1000.0f : 5.0f * s.type_c_5v_ma / 1000.0f;
    this->contract_power_sensor_->publish_state(s.ok && w > 0 ? w : NAN);
  }
  if (this->voltage_select_ != nullptr && s.ok)
    this->voltage_select_->publish_state(static_cast<size_t>(volt_index(s.contract_v ? s.contract_v : 5)));

  if (this->status_text_sensor_ != nullptr) {
    char buf[128];
    int n;
    if (!s.ok) {
      n = snprintf(buf, sizeof(buf), "I2C error");
    } else if (this->switching_) {
      n = snprintf(buf, sizeof(buf), "switching to %u V", this->switch_v_);
    } else if (s.contract_v) {
      n = snprintf(buf, sizeof(buf), "PD %u V / %.2f A", s.contract_v, s.contract_ma / 1000.0f);
    } else if (!s.attached) {
      n = snprintf(buf, sizeof(buf), "no source attached");
    } else if (s.type_c_5v_ma) {
      n = snprintf(buf, sizeof(buf), "no PD, Type-C 5 V / %.1f A", s.type_c_5v_ma / 1000.0f);
    } else {
      n = snprintf(buf, sizeof(buf), "no PD, USB default current");
    }
    if (!this->switching_ && this->message_[0] != '\0' && n > 0 && static_cast<size_t>(n) < sizeof(buf))
      snprintf(buf + n, sizeof(buf) - n, " (%s)", this->message_);
    this->status_text_sensor_->publish_state(buf);
  }
  if (this->source_caps_text_sensor_ != nullptr) {
    char buf[96] = "";
    size_t pos = 0;
    for (uint8_t i = 0; i < NUM_PDO && s.ok; i++) {
      if (s.pdo_ma[i] == 0)
        continue;
      int n = snprintf(buf + pos, sizeof(buf) - pos, "%s%u V %.2g A", pos ? ", " : "", PDO_VOLTS[i],
                       s.pdo_ma[i] / 1000.0f);
      if (n < 0 || static_cast<size_t>(n) >= sizeof(buf) - pos)
        break;
      pos += n;
    }
    this->source_caps_text_sensor_->publish_state(s.ok ? (pos ? buf : "none (no PD)") : "unknown");
  }
}

void Husb238PD::dump_config() {
  ESP_LOGCONFIG(TAG, "HUSB238 USB-PD:");
  LOG_I2C_DEVICE(this);
  LOG_UPDATE_INTERVAL(this);
  if (!this->status_.ok) {
    ESP_LOGE(TAG, "  Communication failed");
    return;
  }
  ESP_LOGCONFIG(TAG, "  Contract: %u V / %u mA\n  Stored voltage: %u V%s", this->status_.contract_v,
                this->status_.contract_ma, this->target_v_, this->target_v_ ? "" : " (none, keep negotiated)");
  LOG_SELECT("  ", "Voltage", this->voltage_select_);
  LOG_SENSOR("  ", "Contract voltage", this->contract_voltage_sensor_);
  LOG_SENSOR("  ", "Contract current", this->contract_current_sensor_);
  LOG_SENSOR("  ", "Contract power", this->contract_power_sensor_);
  LOG_TEXT_SENSOR("  ", "Status", this->status_text_sensor_);
  LOG_TEXT_SENSOR("  ", "Source capabilities", this->source_caps_text_sensor_);
}

void Husb238VoltageSelect::control(size_t index) {
  if (index < NUM_PDO)
    this->parent_->request_voltage(PDO_VOLTS[index], true);
}

}  // namespace esphome::husb238_pd
