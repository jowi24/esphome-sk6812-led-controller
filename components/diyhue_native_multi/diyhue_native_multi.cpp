#include "diyhue_native_multi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "esphome/components/json/json_util.h"
#include "esphome/components/network/util.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::diyhue_native_multi {

static const char *const TAG = "diyhue_native_multi";
static constexpr size_t MAX_PUT_BODY = 2048;
static constexpr uint32_t ALERT_FLASH_MS = 1000;

// Color math. Hue reports brightness separately, so all colors here are normalized to max channel = 1.
// Linear RGB (sRGB primaries, D65); with gamma_correct 1.0 on the lights this matches the LEDs' linear response.

static void normalize(float rgb[3]) {
  float m = 0.0f;
  for (int i = 0; i < 3; i++) {
    rgb[i] = std::max(rgb[i], 0.0f);
    m = std::max(m, rgb[i]);
  }
  for (int i = 0; i < 3; i++)
    rgb[i] = m > 0.0f ? rgb[i] / m : 1.0f;
}

static void xy_to_rgb(float x, float y, float rgb[3]) {
  y = std::max(y, 0.0001f);
  const float big_x = x / y, big_z = (1.0f - x - y) / y;  // Y = 1
  rgb[0] = 3.2406f * big_x - 1.5372f - 0.4986f * big_z;
  rgb[1] = -0.9689f * big_x + 1.8758f + 0.0415f * big_z;
  rgb[2] = 0.0557f * big_x - 0.2040f + 1.0570f * big_z;
  normalize(rgb);
}

static void rgb_to_xy(float r, float g, float b, float &x, float &y) {
  const float big_x = 0.4124f * r + 0.3576f * g + 0.1805f * b;
  const float big_y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
  const float big_z = 0.0193f * r + 0.1192f * g + 0.9505f * b;
  const float sum = big_x + big_y + big_z;
  if (sum <= 0.0f) {
    x = 0.3127f;
    y = 0.3290f;
    return;
  }
  x = big_x / sum;
  y = big_y / sum;
}

// Black-body approximation by Tanner Helland, input in mired
static void ct_to_rgb(int mired, float rgb[3]) {
  const float t = 10000.0f / static_cast<float>(mired);  // Kelvin / 100
  float r, g, b;
  if (t <= 66.0f) {
    r = 255.0f;
    g = 99.4708025861f * logf(t) - 161.1195681661f;
    b = t <= 19.0f ? 0.0f : 138.5177312231f * logf(t - 10.0f) - 305.0447927307f;
  } else {
    r = 329.698727446f * powf(t - 60.0f, -0.1332047592f);
    g = 288.1221695283f * powf(t - 60.0f, -0.0755148492f);
    b = 255.0f;
  }
  rgb[0] = clamp(r, 0.0f, 255.0f) / 255.0f;
  rgb[1] = clamp(g, 0.0f, 255.0f) / 255.0f;
  rgb[2] = clamp(b, 0.0f, 255.0f) / 255.0f;
}

// Hue: 0..65535, sat: 0..254, value 1
static void hs_to_rgb(int hue, int sat, float rgb[3]) {
  const float s = clamp(sat, 0, 254) / 254.0f;
  const float h = (clamp(hue, 0, 65535) / 65536.0f) * 6.0f;
  const int i = static_cast<int>(h);
  const float f = h - i, p = 1.0f - s, q = 1.0f - s * f, t = 1.0f - s * (1.0f - f);
  switch (i) {
    case 0: rgb[0] = 1; rgb[1] = t; rgb[2] = p; break;
    case 1: rgb[0] = q; rgb[1] = 1; rgb[2] = p; break;
    case 2: rgb[0] = p; rgb[1] = 1; rgb[2] = t; break;
    case 3: rgb[0] = p; rgb[1] = q; rgb[2] = 1; break;
    case 4: rgb[0] = t; rgb[1] = p; rgb[2] = 1; break;
    default: rgb[0] = 1; rgb[1] = p; rgb[2] = q; break;
  }
}

static void rgb_to_hs(float r, float g, float b, uint16_t &hue, uint8_t &sat) {
  const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
  sat = mx > 0.0f ? static_cast<uint8_t>(lroundf(d / mx * 254.0f)) : 0;
  float h = 0.0f;
  if (d > 0.0f) {
    if (mx == r)
      h = fmodf((g - b) / d, 6.0f);
    else if (mx == g)
      h = (b - r) / d + 2.0f;
    else
      h = (r - g) / d + 4.0f;
    if (h < 0.0f)
      h += 6.0f;
  }
  hue = static_cast<uint16_t>(lroundf(h / 6.0f * 65535.0f));
}

static int to_hue_bri(float brightness) { return clamp(static_cast<int>(lroundf(brightness * 254.0f)), 1, 254); }

// Path of a request, without query string
static bool path_is(const char *uri, const char *path) {
  const size_t n = strlen(path);
  return strncmp(uri, path, n) == 0 && (uri[n] == '\0' || uri[n] == '?');
}

void DiyHueNativeMulti::add_light(light::LightState *state) { this->lights_.push_back(state); }

void DiyHueNativeMulti::setup() {
  this->hue_.resize(this->lights_.size());
  this->stream_colors_.assign(this->lights_.size(), Color::BLACK);

  this->base_->init();
  this->base_->add_handler(this);
  this->register_put_handler_();

  this->udp_->add_listener([this](std::span<const uint8_t> data) { this->on_packet_(data.data(), data.size()); });
}

void DiyHueNativeMulti::loop() {
  // The listener can be restarted (web_server_base deinit/init); our PUT handler then has to be added again
  this->register_put_handler_();

  if (this->entertainment_active_ && millis() - this->last_packet_ms_ > this->entertainment_timeout_)
    this->stop_entertainment_();
}

void DiyHueNativeMulti::dump_config() {
  uint8_t mac[6];
  get_mac_address_raw(mac);
  ESP_LOGCONFIG(TAG,
                "diyHue native_multi:\n"
                "  Name: %s\n"
                "  Model ID: %s, type: %s\n"
                "  MAC: %02X:%02X:%02X:%02X:%02X:%02X\n"
                "  Lights: %u\n"
                "  Entertainment timeout: %" PRIu32 " ms",
                this->name_, this->model_id_, this->light_type_, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                (unsigned) this->lights_.size(), this->entertainment_timeout_);
  for (size_t i = 0; i < this->lights_.size(); i++) {
    char name_buf[ENTITY_NAME_BUF_SIZE];
    ESP_LOGCONFIG(TAG, "  Light %u: %s (%" PRId32 " LEDs)", (unsigned) i + 1,
                  this->lights_[i]->get_name_to(name_buf).c_str(), this->output_(i)->size());
  }
  if (this->put_registered_on_ == nullptr)
    ESP_LOGE(TAG, "  PUT /state handler not registered");
}

// ---- HTTP: GET via web_server_base ----

bool DiyHueNativeMulti::canHandle(AsyncWebServerRequest *request) const {
  if (request->method() != HTTP_GET)
    return false;
  char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(url_buf);
  return url == "/detect" || url == "/state" || url == "/config";
}

void DiyHueNativeMulti::handleRequest(AsyncWebServerRequest *request) {
  char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(url_buf);
  std::string body;
  if (url == "/detect") {
    body = this->detect_json_();
  } else if (url == "/config") {
    body = this->config_json_();
  } else {
    int light = atoi(request->arg("light").c_str());
    if (light < 1 || light > static_cast<int>(this->lights_.size()))
      light = 1;
    body = this->state_json_(light - 1);
  }
  request->send(200, "application/json", body.c_str());
}

std::string DiyHueNativeMulti::detect_json_() const {
  uint8_t mac[6];
  get_mac_address_raw(mac);
  char mac_str[18];
  snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return json::build_json([&](JsonObject root) {
    root["name"] = this->name_;
    root["lights"] = this->lights_.size();
    root["protocol"] = "native_multi";
    root["modelid"] = this->model_id_;
    root["type"] = this->light_type_;
    root["mac"] = mac_str;
    root["version"] = 2;
  });
}

std::string DiyHueNativeMulti::state_json_(size_t index) const {
  const light::LightColorValues v = this->lights_[index]->remote_values;
  HueState h = this->hue_[index];
  const float now[4] = {v.get_red(), v.get_green(), v.get_blue(), v.get_white()};
  bool ours = h.mode != COLOR_MODE_NONE;
  for (int i = 0; ours && i < 4; i++)
    ours = fabsf(now[i] - h.applied[i]) < 0.01f;
  if (!ours) {
    // Changed outside diyHue (Home Assistant, web UI): describe the current color as well as Hue can
    if (now[3] > 0.01f) {
      h.mode = COLOR_MODE_CT;
    } else {
      h.mode = COLOR_MODE_XY;
      rgb_to_xy(now[0], now[1], now[2], h.x, h.y);
      rgb_to_hs(now[0], now[1], now[2], h.hue, h.sat);
    }
  }
  return json::build_json([&](JsonObject root) {
    root["on"] = v.is_on();
    root["bri"] = to_hue_bri(v.get_brightness());
    JsonArray xy = root["xy"].to<JsonArray>();
    xy.add(roundf(h.x * 10000.0f) / 10000.0f);
    xy.add(roundf(h.y * 10000.0f) / 10000.0f);
    root["ct"] = h.ct;
    root["hue"] = h.hue;
    root["sat"] = h.sat;
    root["colormode"] = h.mode == COLOR_MODE_CT ? "ct" : (h.mode == COLOR_MODE_HS ? "hs" : "xy");
  });
}

std::string DiyHueNativeMulti::config_json_() const {
  char ip[network::IP_ADDRESS_BUFFER_SIZE] = "";
  for (auto &addr : network::get_ip_addresses()) {
    if (addr.is_ip4()) {
      addr.str_to(ip);
      break;
    }
  }
  return json::build_json([&](JsonObject root) {
    root["name"] = this->name_;
    root["lightscount"] = this->lights_.size();
    int32_t pixels = 0;
    for (size_t i = 0; i < this->lights_.size(); i++) {
      int32_t n = this->output_(i)->size();
      pixels += n;
      char key[32];
      snprintf(key, sizeof(key), "dividedLight_%u", (unsigned) i);
      root[key] = n;
    }
    root["pixelcount"] = pixels;
    root["transitionleds"] = 0;
    root["rpct"] = 100;
    root["gpct"] = 100;
    root["bpct"] = 100;
    root["dhcp"] = 1;
    root["addr"] = ip;
    root["firmware"] = "esphome";
  });
}

// ---- HTTP: PUT /state directly on the ESP-IDF server (web_server_idf only routes GET/POST/OPTIONS) ----

void DiyHueNativeMulti::register_put_handler_() {
  auto *server = this->base_->get_server();
  if (server == nullptr)
    return;
  httpd_handle_t handle = server->get_server();
  if (handle == nullptr || handle == this->put_registered_on_)
    return;
  const httpd_uri_t put_uri = {
      .uri = "/state",
      .method = HTTP_PUT,
      .handler = DiyHueNativeMulti::put_handler_,
      .user_ctx = this,
  };
  esp_err_t err = httpd_register_uri_handler(handle, &put_uri);
  if (err != ESP_OK && err != ESP_ERR_HTTPD_HANDLER_EXISTS)
    ESP_LOGE(TAG, "Could not register PUT /state: %s", esp_err_to_name(err));
  this->put_registered_on_ = handle;  // do not retry every loop on error
}

// Runs in the httpd task: only parse here, the light calls are deferred to the main loop.
esp_err_t DiyHueNativeMulti::put_handler_(httpd_req_t *req) {
  auto *self = static_cast<DiyHueNativeMulti *>(req->user_ctx);
  if (!path_is(req->uri, "/state")) {
    httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, nullptr);
    return ESP_OK;
  }
  const size_t len = req->content_len;
  if (len == 0 || len > MAX_PUT_BODY) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Body missing or too large");
    return ESP_OK;
  }
  std::string body(len, '\0');
  for (size_t got = 0; got < len;) {
    int n = httpd_req_recv(req, &body[got], len - got);
    if (n == HTTPD_SOCK_ERR_TIMEOUT)
      continue;
    if (n <= 0)
      return ESP_FAIL;
    got += n;
  }

  std::vector<Command> commands;
  if (!self->parse_put_body_(body, commands)) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
    return ESP_OK;
  }
  self->defer([self, commands = std::move(commands)]() {
    for (const auto &cmd : commands)
      self->apply_command_(cmd);
  });

  httpd_resp_set_type(req, "text/plain");
  httpd_resp_send(req, body.c_str(), body.size());  // the Arduino firmware echoes the request
  return ESP_OK;
}

bool DiyHueNativeMulti::parse_put_body_(const std::string &body, std::vector<Command> &commands) const {
  JsonDocument doc = json::parse_json(body);
  if (!doc.is<JsonObject>())
    return false;
  for (JsonPair kv : doc.as<JsonObject>()) {
    const int nr = atoi(kv.key().c_str());
    if (nr < 1 || nr > static_cast<int>(this->lights_.size()) || !kv.value().is<JsonObject>())
      continue;
    JsonObject v = kv.value().as<JsonObject>();
    Command cmd;
    cmd.light = nr - 1;
    if (v["on"].is<bool>()) {
      cmd.has_on = true;
      cmd.on = v["on"].as<bool>();
    }
    if (v["bri"].is<float>()) {
      cmd.has_bri = true;
      cmd.bri = v["bri"].as<int>();
    }
    if (v["bri_inc"].is<float>()) {
      cmd.has_bri_inc = true;
      cmd.bri_inc = v["bri_inc"].as<int>();
    }
    // Same priority as the Arduino firmware: xy, then ct, then hue/sat
    if (v["xy"].is<JsonArray>() && v["xy"].size() >= 2) {
      cmd.mode = COLOR_MODE_XY;
      cmd.x = v["xy"][0].as<float>();
      cmd.y = v["xy"][1].as<float>();
    } else if (v["ct"].is<float>()) {
      cmd.mode = COLOR_MODE_CT;
      cmd.ct = v["ct"].as<int>();
    } else {
      if (v["hue"].is<float>()) {
        cmd.mode = COLOR_MODE_HS;
        cmd.has_hue = true;
        cmd.hue = v["hue"].as<int>();
      }
      if (v["sat"].is<float>()) {
        cmd.mode = COLOR_MODE_HS;
        cmd.has_sat = true;
        cmd.sat = v["sat"].as<int>();
      }
    }
    if (v["transitiontime"].is<float>())
      cmd.transitiontime = std::max(v["transitiontime"].as<int>(), 0);
    if (v["alert"].is<const char *>())
      cmd.alert = strcmp(v["alert"].as<const char *>(), "none") != 0;
    commands.push_back(cmd);
  }
  return true;
}

void DiyHueNativeMulti::apply_command_(const Command &cmd) {
  this->http_commands_++;
  light::LightState *state = this->lights_[cmd.light];
  HueState &h = this->hue_[cmd.light];
  auto call = state->make_call();

  if (cmd.has_on)
    call.set_state(cmd.on);
  if (cmd.has_bri)
    call.set_brightness(clamp(cmd.bri, 1, 254) / 254.0f);
  if (cmd.has_bri_inc) {
    int bri = to_hue_bri(state->remote_values.get_brightness()) + cmd.bri_inc;
    call.set_brightness(clamp(bri, 1, 254) / 254.0f);
  }

  float rgb[3];
  float white = 0.0f;
  switch (cmd.mode) {
    case COLOR_MODE_XY:
      h.x = cmd.x;
      h.y = cmd.y;
      xy_to_rgb(h.x, h.y, rgb);
      break;
    case COLOR_MODE_CT:
      h.ct = clamp(cmd.ct, 153, 500);
      ct_to_rgb(h.ct, rgb);
      white = 1.0f;  // like the Arduino firmware: white channel plus the RGB tint
      break;
    case COLOR_MODE_HS:
      if (cmd.has_hue)
        h.hue = clamp(cmd.hue, 0, 65535);
      if (cmd.has_sat)
        h.sat = clamp(cmd.sat, 0, 254);
      hs_to_rgb(h.hue, h.sat, rgb);
      break;
    default:
      break;
  }
  if (cmd.mode != COLOR_MODE_NONE) {
    h.mode = cmd.mode;
    call.set_rgbw(rgb[0], rgb[1], rgb[2], white);
    call.set_color_brightness(1.0f);
  }
  call.set_transition_length(static_cast<uint32_t>(cmd.transitiontime) * 100);
  call.perform();

  if (cmd.mode != COLOR_MODE_NONE) {
    const auto &v = state->remote_values;
    h.applied[0] = v.get_red();
    h.applied[1] = v.get_green();
    h.applied[2] = v.get_blue();
    h.applied[3] = v.get_white();
  }

  if (cmd.alert) {
    auto flash = state->make_call();
    flash.set_state(true);
    flash.set_brightness(1.0f);
    flash.set_rgbw(0.0f, 0.0f, 1.0f, 0.5f);
    flash.set_color_brightness(1.0f);
    flash.set_flash_length(ALERT_FLASH_MS);
    flash.perform();
  }
}

// ---- Entertainment: UDP frames of 4 bytes per light (number from 0, R, G, B) ----

void DiyHueNativeMulti::on_packet_(const uint8_t *data, size_t len) {
  if (len < 4) {
    this->udp_invalid_++;
    return;
  }
  this->udp_packets_++;
  this->last_packet_ms_ = millis();
  if (!this->entertainment_active_)
    this->start_entertainment_();

  for (size_t i = 0; i + 3 < len; i += 4) {
    const uint8_t nr = data[i];
    if (nr < this->stream_colors_.size())
      this->stream_colors_[nr] = this->correct_(data[i + 1], data[i + 2], data[i + 3]);
  }
  // Raw: diyHue sends final values, like the Arduino firmware no gamma or brightness on top (only stream_gain)
  const size_t count = this->lights_.size();
  const float half = this->blend_leds_ / 2.0f;
  for (size_t k = 0; k < count; k++) {
    auto *out = this->output_(k);
    const Color own = this->stream_colors_[k];
    const int32_t n = out->size();
    for (int32_t p = 0; p < n; p++) {
      Color c = own;
      // Lights are neighbours in list order; mix linearly towards 50 % at the shared edge
      if (half > 0.0f) {
        const float from_start = p + 0.5f, from_end = n - p - 0.5f;
        if (k > 0 && from_start < half)
          c = blend_(own, this->stream_colors_[k - 1], 0.5f - from_start / (2.0f * half));
        else if (k + 1 < count && from_end < half)
          c = blend_(own, this->stream_colors_[k + 1], 0.5f - from_end / (2.0f * half));
      }
      (*out)[p].set_raw(c);
    }
    out->schedule_show();
  }
}

Color DiyHueNativeMulti::correct_(uint8_t r, uint8_t g, uint8_t b) const {
  // Split into white part (gets the white balance) and color part (gets the mix between channels)
  // Then saturation (towards luminance, Rec. 709) and maximum brightness (plain scaling)
  const uint8_t in[3] = {r, g, b};
  const float white = std::min({r, g, b});
  float v[3];
  for (int to = 0; to < 3; to++) {
    v[to] = white * this->stream_gain_[to] + (in[to] - white);
    for (int from = 0; from < 3; from++)
      v[to] += this->stream_mix_[to][from] * (in[from] - white);
  }
  const float s = this->stream_saturation_;
  if (s < 1.0f) {
    const float luma = 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2];
    for (float &x : v)
      x = luma + s * (x - luma);
  }
  uint8_t out[3];
  for (int i = 0; i < 3; i++)
    out[i] = static_cast<uint8_t>(clamp(lroundf(v[i] * this->stream_max_brightness_), 0L, 255L));
  return Color(out[0], out[1], out[2], 0);
}

Color DiyHueNativeMulti::blend_(const Color &a, const Color &b, float t) {
  auto mix = [t](uint8_t x, uint8_t y) { return static_cast<uint8_t>(lroundf(x + (y - x) * t)); };
  return Color(mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b), mix(a.w, b.w));
}

void DiyHueNativeMulti::start_entertainment_() {
  ESP_LOGI(TAG, "Entertainment stream started");
  this->entertainment_active_ = true;
  // Keeps LightState transitions and state changes from drawing over the stream (they only fade brightness then)
  for (size_t k = 0; k < this->lights_.size(); k++)
    this->output_(k)->set_effect_active(true);
}

void DiyHueNativeMulti::stop_entertainment_() {
  ESP_LOGI(TAG, "Entertainment stream ended");
  this->entertainment_active_ = false;
  std::fill(this->stream_colors_.begin(), this->stream_colors_.end(), Color::BLACK);
  for (size_t k = 0; k < this->lights_.size(); k++) {
    auto *out = this->output_(k);
    out->set_effect_active(false);
    out->update_state(this->lights_[k]);  // back to the light's own state
  }
}

}  // namespace esphome::diyhue_native_multi
