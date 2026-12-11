#pragma once

#include <cmath>
#include <string>
#include <vector>

#include "esphome/components/light/addressable_light.h"
#include "esphome/components/udp/udp_component.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include <esp_http_server.h>

namespace esphome::diyhue_native_multi {

enum ColorMode : uint8_t { COLOR_MODE_NONE = 0, COLOR_MODE_XY, COLOR_MODE_CT, COLOR_MODE_HS };

/// Hue view of one light. Kept because Hue values (xy, ct, hue/sat) cannot be recovered exactly from RGBW.
struct HueState {
  ColorMode mode{COLOR_MODE_NONE};
  float x{0.3127f};
  float y{0.3290f};
  uint16_t ct{366};
  uint16_t hue{0};
  uint8_t sat{0};
  /// RGBW the light had right after the last Hue color command; if it differs now, someone else changed it.
  float applied[4]{-1.0f, -1.0f, -1.0f, -1.0f};
};

/// One light's part of a PUT /state body.
struct Command {
  uint8_t light{0};
  bool has_on{false}, on{false};
  bool has_bri{false};
  int bri{0};
  bool has_bri_inc{false};
  int bri_inc{0};
  ColorMode mode{COLOR_MODE_NONE};
  float x{0}, y{0};
  int ct{0};
  bool has_hue{false};
  int hue{0};
  bool has_sat{false};
  int sat{0};
  int transitiontime{4};  // 1/10 s, Hue default
  bool alert{false};
};

class DiyHueNativeMulti : public AsyncWebHandler, public Component {
 public:
  explicit DiyHueNativeMulti(web_server_base::WebServerBase *base) : base_(base) {}

  void set_udp(udp::UDPComponent *udp) { this->udp_ = udp; }
  void set_name(const char *name) { this->name_ = name; }
  void set_model_id(const char *model_id) { this->model_id_ = model_id; }
  void set_light_type(const char *light_type) { this->light_type_ = light_type; }
  void set_entertainment_timeout(uint32_t timeout_ms) { this->entertainment_timeout_ = timeout_ms; }
  void add_light(light::LightState *state);
  // Entertainment only: white balance, factor per channel (0 = red, 1 = green, 2 = blue) on the white part
  // (min of R, G, B) of each stream color, e.g. to warm up the TV's bluish white. Pure colors stay untouched.
  void set_stream_gain(uint8_t channel, float gain) {
    if (channel < 3)
      this->stream_gain_[channel] = clamp(gain, 0.0f, 2.0f);
  }
  // Entertainment only: adds factor × color part of channel `from` to channel `to`,
  // e.g. red → green to make the strip's deep red look like the TV's more orange red. Grays are not affected.
  void set_stream_mix(uint8_t to, uint8_t from, float factor) {
    if (to < 3 && from < 3 && to != from)
      this->stream_mix_[to][from] = clamp(factor, -1.0f, 1.0f);
  }
  // Entertainment only: color saturation, 1 = unchanged, 0 = gray (each color pulled towards its luminance)
  void set_stream_saturation(float s) { this->stream_saturation_ = clamp(s, 0.0f, 1.0f); }
  // Entertainment only: maximum brightness, all values are scaled by this factor (1 = full)
  void set_stream_max_brightness(float b) { this->stream_max_brightness_ = clamp(b, 0.0f, 1.0f); }
  // Entertainment only: number of LEDs that fade between neighbouring lights (0 = hard edges)
  void set_blend_leds(uint16_t leds) { this->blend_leds_ = leds; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::WIFI - 1.0f; }

  bool canHandle(AsyncWebServerRequest *request) const override;
  void handleRequest(AsyncWebServerRequest *request) override;

  bool is_entertainment_active() const { return this->entertainment_active_; }
  uint32_t get_udp_packets() const { return this->udp_packets_; }
  uint32_t get_udp_invalid() const { return this->udp_invalid_; }
  uint32_t get_http_commands() const { return this->http_commands_; }

 protected:
  static esp_err_t put_handler_(httpd_req_t *req);
  void register_put_handler_();
  bool parse_put_body_(const std::string &body, std::vector<Command> &commands) const;
  void apply_command_(const Command &cmd);

  std::string detect_json_() const;
  std::string state_json_(size_t index) const;
  std::string config_json_() const;

  void on_packet_(const uint8_t *data, size_t len);
  static Color blend_(const Color &a, const Color &b, float t);
  Color correct_(uint8_t r, uint8_t g, uint8_t b) const;
  void start_entertainment_();
  void stop_entertainment_();

  light::AddressableLight *output_(size_t index) const {
    return static_cast<light::AddressableLight *>(this->lights_[index]->get_output());
  }

  web_server_base::WebServerBase *base_;
  udp::UDPComponent *udp_{nullptr};
  const char *name_{""};
  const char *model_id_{"LST002"};
  const char *light_type_{"sk6812_strip"};
  uint32_t entertainment_timeout_{1500};

  std::vector<light::LightState *> lights_;
  std::vector<HueState> hue_;
  std::vector<Color> stream_colors_;
  float stream_gain_[3]{1.0f, 1.0f, 1.0f};
  float stream_mix_[3][3]{};
  float stream_saturation_{1.0f};
  float stream_max_brightness_{1.0f};
  uint16_t blend_leds_{0};

  httpd_handle_t put_registered_on_{nullptr};
  bool entertainment_active_{false};
  uint32_t last_packet_ms_{0};
  uint32_t udp_packets_{0};
  uint32_t udp_invalid_{0};
  uint32_t http_commands_{0};
};

}  // namespace esphome::diyhue_native_multi
