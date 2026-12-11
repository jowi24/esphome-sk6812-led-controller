"""SK6812/WS2812 output via SPI with DMA (ESP32-C3 and other ESP32 variants).

Unlike esp32_rmt_led_strip, a whole frame is sent by DMA without refill
interrupts, so Wi-Fi interrupts on single-core chips cannot corrupt it.
"""

from esphome import pins
import esphome.codegen as cg
from esphome.components import esp32, light
from esphome.components.const import CONF_CHANNEL_COLORS
from esphome.components.esp32 import include_builtin_idf_component
import esphome.config_validation as cv
from esphome.const import CONF_MAX_REFRESH_RATE, CONF_NUM_LEDS, CONF_OUTPUT_ID, CONF_PIN

CODEOWNERS = ["@jowi24"]
DEPENDENCIES = ["esp32"]

esp32_spi_led_strip_ns = cg.esphome_ns.namespace("esp32_spi_led_strip")
ESP32SPILEDStripLightOutput = esp32_spi_led_strip_ns.class_(
    "ESP32SPILEDStripLightOutput", light.AddressableLight
)

CONFIG_SCHEMA = cv.All(
    light.ADDRESSABLE_LIGHT_SCHEMA.extend(
        {
            cv.GenerateID(CONF_OUTPUT_ID): cv.declare_id(ESP32SPILEDStripLightOutput),
            cv.Required(CONF_PIN): pins.internal_gpio_output_pin_number,
            cv.Required(CONF_NUM_LEDS): cv.int_range(min=1, max=2000),
            cv.Required(CONF_CHANNEL_COLORS): light.validate_channel_colors,
            cv.Optional(CONF_MAX_REFRESH_RATE): cv.positive_time_period_microseconds,
        }
    ),
    cv.only_on_esp32,
)


async def to_code(config):
    include_builtin_idf_component("esp_driver_spi")

    var = cg.new_Pvariable(config[CONF_OUTPUT_ID])
    await light.register_light(var, config)
    await cg.register_component(var, config)

    cg.add(var.set_pin(config[CONF_PIN]))
    cg.add(var.set_num_leds(config[CONF_NUM_LEDS]))
    cg.add(
        var.set_channel_colors(light.channel_colors_struct(config[CONF_CHANNEL_COLORS]))
    )
    if CONF_MAX_REFRESH_RATE in config:
        cg.add(var.set_max_refresh_rate(config[CONF_MAX_REFRESH_RATE]))
