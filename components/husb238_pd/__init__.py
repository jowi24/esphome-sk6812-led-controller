"""USB-PD voltage selection with the Hynetek HUSB238 sink controller.

The HUSB238 negotiates a contract on its own (by its VSET resistor). Over I2C
it reports the contract and the source's PDOs, and it can request another
fixed voltage. This component exposes that as a select (5/9/12/15/18/20 V),
stores the choice in flash and requests it again after a reboot.

ESPHome's own `husb238` component only reports attach and CC direction.
"""

import esphome.codegen as cg
from esphome.components import i2c, select, sensor, text_sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_STATUS,
    CONF_VOLTAGE,
    DEVICE_CLASS_CURRENT,
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_VOLTAGE,
    ENTITY_CATEGORY_CONFIG,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_AMPERE,
    UNIT_VOLT,
    UNIT_WATT,
)

CODEOWNERS = ["@jowi24"]
DEPENDENCIES = ["i2c"]
AUTO_LOAD = ["select", "sensor", "text_sensor"]

CONF_CONTRACT_VOLTAGE = "contract_voltage"
CONF_CONTRACT_CURRENT = "contract_current"
CONF_CONTRACT_POWER = "contract_power"
CONF_SOURCE_CAPABILITIES = "source_capabilities"

VOLTAGE_OPTIONS = ["5 V", "9 V", "12 V", "15 V", "18 V", "20 V"]

husb238_pd_ns = cg.esphome_ns.namespace("husb238_pd")
Husb238PD = husb238_pd_ns.class_("Husb238PD", cg.PollingComponent, i2c.I2CDevice)
Husb238VoltageSelect = husb238_pd_ns.class_(
    "Husb238VoltageSelect", select.Select, cg.Parented.template(Husb238PD)
)

DIAGNOSTIC_TEXT = text_sensor.text_sensor_schema(
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(Husb238PD),
            cv.Optional(CONF_VOLTAGE): select.select_schema(
                Husb238VoltageSelect,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon="mdi:flash",
            ),
            cv.Optional(CONF_CONTRACT_VOLTAGE): sensor.sensor_schema(
                unit_of_measurement=UNIT_VOLT,
                accuracy_decimals=0,
                device_class=DEVICE_CLASS_VOLTAGE,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_CONTRACT_CURRENT): sensor.sensor_schema(
                unit_of_measurement=UNIT_AMPERE,
                accuracy_decimals=2,
                device_class=DEVICE_CLASS_CURRENT,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_CONTRACT_POWER): sensor.sensor_schema(
                unit_of_measurement=UNIT_WATT,
                accuracy_decimals=1,
                device_class=DEVICE_CLASS_POWER,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_STATUS): DIAGNOSTIC_TEXT,
            cv.Optional(CONF_SOURCE_CAPABILITIES): DIAGNOSTIC_TEXT,
        }
    )
    .extend(cv.polling_component_schema("2s"))
    .extend(i2c.i2c_device_schema(0x08))
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await i2c.register_i2c_device(var, config)

    if conf := config.get(CONF_VOLTAGE):
        sel = await select.new_select(conf, options=VOLTAGE_OPTIONS)
        await cg.register_parented(sel, var)
        cg.add(var.set_voltage_select(sel))
    for key, setter in (
        (CONF_CONTRACT_VOLTAGE, var.set_contract_voltage_sensor),
        (CONF_CONTRACT_CURRENT, var.set_contract_current_sensor),
        (CONF_CONTRACT_POWER, var.set_contract_power_sensor),
    ):
        if conf := config.get(key):
            cg.add(setter(await sensor.new_sensor(conf)))
    for key, setter in (
        (CONF_STATUS, var.set_status_text_sensor),
        (CONF_SOURCE_CAPABILITIES, var.set_source_capabilities_text_sensor),
    ):
        if conf := config.get(key):
            cg.add(setter(await text_sensor.new_text_sensor(conf)))
