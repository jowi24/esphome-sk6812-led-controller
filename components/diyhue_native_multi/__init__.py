"""diyHue "native_multi" light protocol for ESPHome.

Makes an ESPHome node look like a diyHue Arduino multi-light strip
(Generic_SK6812_Strip / Generic_WS2812_Strip): diyHue discovers it via
GET /detect, controls each segment via GET/PUT /state and streams
Entertainment frames to UDP port 2100. Each light is an addressable
light, usually a `partition` of one strip.
"""

import esphome.codegen as cg
from esphome.components import light, udp, web_server_base
from esphome.components.web_server_base import CONF_WEB_SERVER_BASE_ID
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_NAME

CODEOWNERS = ["@jowi24"]
DEPENDENCIES = ["esp32", "network"]
AUTO_LOAD = ["web_server_base", "json"]

CONF_LIGHTS = "lights"
CONF_UDP_ID = "udp_id"
CONF_MODEL_ID = "model_id"
CONF_LIGHT_TYPE = "light_type"
CONF_ENTERTAINMENT_TIMEOUT = "entertainment_timeout"

diyhue_ns = cg.esphome_ns.namespace("diyhue_native_multi")
DiyHueNativeMulti = diyhue_ns.class_("DiyHueNativeMulti", cg.Component)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(DiyHueNativeMulti),
            cv.GenerateID(CONF_WEB_SERVER_BASE_ID): cv.use_id(
                web_server_base.WebServerBase
            ),
            cv.Required(CONF_UDP_ID): cv.use_id(udp.UDPComponent),
            cv.Required(CONF_NAME): cv.All(cv.string, cv.Length(max=32)),
            cv.Required(CONF_LIGHTS): cv.All(
                cv.ensure_list(cv.use_id(light.AddressableLightState)),
                cv.Length(min=1, max=10),
            ),
            cv.Optional(CONF_MODEL_ID, default="LST002"): cv.string,
            cv.Optional(CONF_LIGHT_TYPE, default="sk6812_strip"): cv.string,
            cv.Optional(
                CONF_ENTERTAINMENT_TIMEOUT, default="1500ms"
            ): cv.positive_time_period_milliseconds,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
)


async def to_code(config):
    base = await cg.get_variable(config[CONF_WEB_SERVER_BASE_ID])
    var = cg.new_Pvariable(config[CONF_ID], base)
    await cg.register_component(var, config)

    udp_var = await cg.get_variable(config[CONF_UDP_ID])
    cg.add(udp_var.set_should_listen())
    cg.add(var.set_udp(udp_var))

    cg.add(var.set_name(config[CONF_NAME]))
    cg.add(var.set_model_id(config[CONF_MODEL_ID]))
    cg.add(var.set_light_type(config[CONF_LIGHT_TYPE]))
    cg.add(var.set_entertainment_timeout(config[CONF_ENTERTAINMENT_TIMEOUT]))
    for light_id in config[CONF_LIGHTS]:
        cg.add(var.add_light(await cg.get_variable(light_id)))
