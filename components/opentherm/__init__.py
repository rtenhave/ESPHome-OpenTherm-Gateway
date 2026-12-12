import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor, sensor, climate, number, switch
from esphome.core import CORE
from esphome.const import (
    CONF_ID,
    CONF_INDEX,
    CONF_MAX_VALUE,
    CONF_MIN_VALUE,
    CONF_NUMBER,
    CONF_SENSOR,
    CONF_TEMPERATURE,
    CONF_UPDATE_INTERVAL,
    DEVICE_CLASS_HEAT,
    DEVICE_CLASS_TEMPERATURE,
    DEVICE_CLASS_PRESSURE,
    DEVICE_CLASS_PROBLEM,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    ENTITY_CATEGORY_DIAGNOSTIC,
    UNIT_CELSIUS,
    UNIT_PERCENT,
    UNIT_HECTOPASCAL,
)
from esphome import config_validation as cv
import esphome.core as core


CODEOWNERS = ["@sakrut"]
# The C++ sources always include these platform headers, so load them even when
# the user's YAML has no top-level sensor/binary_sensor/climate/button sections.
AUTO_LOAD = ["sensor", "binary_sensor", "climate", "button", "number", "switch"]
# Component constants
CONF_FLAME = "flame"
CONF_CH_ACTIVE = "ch_active"
CONF_DHW_ACTIVE = "dhw_active"
CONF_FAULT = "fault"
CONF_DIAGNOSTIC = "diagnostic"
CONF_EXTERNAL_TEMPERATURE = "external_temperature"
CONF_RETURN_TEMPERATURE = "return_temperature"
CONF_BOILER_TEMPERATURE = "boiler_temperature"
CONF_EXHAUST_TEMPERATURE = "exhaust_temperature"
CONF_PRESSURE = "pressure"
CONF_MODULATION = "modulation"
CONF_HEATING_TARGET_TEMPERATURE = "heating_target_temperature"
CONF_ROOM_TEMPERATURE = "room_temperature"
CONF_ROOM_SETPOINT = "room_setpoint"
CONF_HOT_WATER_CLIMATE = "hot_water_climate"
CONF_HEATING_WATER_CLIMATE = "heating_water_climate"
CONF_BLOCK_CH_WHEN_OFF = "block_ch_when_off"
CONF_ROOM_CLIMATE = "room_climate"
CONF_CURRENT_TEMPERATURE_SENSOR = "current_temperature_sensor"
CONF_READ_SENSORS = "read_sensors"
CONF_MESSAGE_ID = "message_id"
CONF_DRIVER = "driver"
DRIVER_RMT = "rmt"
DRIVER_BITBANG = "bitbang"
CONF_IN_PIN = "in_pin"
CONF_OUT_PIN = "out_pin"
CONF_SLAVE_IN_PIN = "slave_in_pin"
CONF_SLAVE_OUT_PIN = "slave_out_pin"
CONF_OPENTHERM_ID = "opentherm_id"
CONF_CLIMATE_TYPE = "climate_type"
# Phase 1 features
CONF_MAX_CH_SETPOINT = "max_ch_setpoint"
CONF_MIN_CH_SETPOINT = "min_ch_setpoint"
CONF_MAX_MODULATION = "max_modulation"
CONF_OEM_FAULT_CODE = "oem_fault_code"
CONF_OEM_DIAGNOSTIC_CODE = "oem_diagnostic_code"
CONF_MASTER_OT_VERSION = "master_ot_version"
CONF_SLAVE_OT_VERSION = "slave_ot_version"
CONF_DROPPED_FRAMES = "dropped_frames"
CONF_REJECTED_FRAMES = "rejected_frames"
CONF_MISSED_RESPONSES = "missed_responses"
CONF_SILENT_RESPONSES = "silent_responses"
CONF_RESEND_AFTER_SILENCE = "resend_after_silence"
# CH (flow temperature) setpoint limit
CONF_CH_SETPOINT_LIMIT = "ch_setpoint_limit"
CONF_MAX_TEMPERATURE = "max_temperature"
CONF_NUMBER_ID = "number_id"
CONF_LIMIT_MAX_CH_SETPOINT = "limit_max_ch_setpoint"
CONF_MASK_FROM_THERMOSTAT = "mask_from_thermostat"
CONF_THERMOSTAT_SETPOINT = "thermostat_setpoint"
CONF_ACTIVE = "active"
# Manual flow setpoint mode
CONF_MANUAL_SETPOINT = "manual_setpoint"
CONF_SWITCH_ID = "switch_id"
CONF_FORCE_CH_ENABLE = "force_ch_enable"
CONF_TIMEOUT = "timeout"
CONF_FRAME_VALIDATION = "frame_validation"
CONF_CHECK_SPARE_BITS = "check_spare_bits"
CONF_CHECK_RESPONSE_ID = "check_response_id"
CONF_WRITE_CONFIRMATIONS = "write_confirmations"
CONF_TSP = "tsp"
CONF_SIGNED = "signed"
CONF_POLL_INTERVAL = "poll_interval"

# Generate namespaces
opentherm_ns = cg.esphome_ns.namespace("esphome::opentherm")
OpenthermComponent = opentherm_ns.class_("OpenthermComponent", cg.Component)
OpenthermClimate = opentherm_ns.class_("OpenthermClimate", climate.Climate, cg.Component)
OpenthermNumber = opentherm_ns.class_("OpenthermNumber", number.Number)
ClimateType = opentherm_ns.enum("ClimateType")


def validate_tsp_range(config):
    low, high = (-128, 127) if config[CONF_SIGNED] else (0, 255)
    if not low <= config[CONF_MIN_VALUE] <= config[CONF_MAX_VALUE] <= high:
        raise cv.Invalid(f"min_value..max_value must be ordered and within {low}..{high}")
    return config


TSP_SCHEMA = cv.All(
    cv.Schema({
        cv.Required(CONF_INDEX): cv.hex_uint8_t,
        cv.Optional(CONF_SIGNED, default=False): cv.boolean,
        cv.Required(CONF_MIN_VALUE): cv.int_,
        cv.Required(CONF_MAX_VALUE): cv.int_,
        cv.Optional(CONF_POLL_INTERVAL, default="5min"): cv.All(
            cv.positive_time_period_milliseconds, cv.Range(min=cv.TimePeriod(minutes=1))
        ),
        cv.Optional(CONF_SENSOR): sensor.sensor_schema(
            accuracy_decimals=0,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_NUMBER): number.number_schema(OpenthermNumber),
    }),
    validate_tsp_range,
)

# Climate types mapping
CLIMATE_TYPES = {
    "hot_water": ClimateType.HOT_WATER,
    "heating_water": ClimateType.HEATING_WATER,
}

# Validation schema
CONFIG_SCHEMA = cv.Schema({
    cv.GenerateID(): cv.declare_id(OpenthermComponent),
    cv.Required(CONF_IN_PIN): cv.int_,
    cv.Required(CONF_OUT_PIN): cv.int_,
    cv.Required(CONF_SLAVE_IN_PIN): cv.int_,
    cv.Required(CONF_SLAVE_OUT_PIN): cv.int_,
    # Physical layer: "rmt" (ESP32 RMT peripheral, exact timing, ESP-IDF or Arduino) or
    # "bitbang" (original library, Arduino only). Default: rmt where the chip has RMT.
    cv.Optional(CONF_DRIVER): cv.one_of(DRIVER_RMT, DRIVER_BITBANG, lower=True),
    cv.Optional(CONF_UPDATE_INTERVAL, default="30s"): cv.positive_time_period_milliseconds,
    cv.Optional(CONF_EXTERNAL_TEMPERATURE): sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=1,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_RETURN_TEMPERATURE): sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=1,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_BOILER_TEMPERATURE): sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=1,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_EXHAUST_TEMPERATURE): sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_PRESSURE): sensor.sensor_schema(
        unit_of_measurement=UNIT_HECTOPASCAL,
        accuracy_decimals=2,
        device_class=DEVICE_CLASS_PRESSURE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_MODULATION): sensor.sensor_schema(
        unit_of_measurement=UNIT_PERCENT,
        accuracy_decimals=1,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_HEATING_TARGET_TEMPERATURE): sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=1,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_ROOM_TEMPERATURE): sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=1,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_ROOM_SETPOINT): sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=1,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_READ_SENSORS): cv.ensure_list(
        sensor.sensor_schema(
            accuracy_decimals=2,
            state_class=STATE_CLASS_MEASUREMENT,
        ).extend({
            cv.Required(CONF_MESSAGE_ID): cv.int_range(min=0, max=255),
        })
    ),
    # Phase 1 sensors - Boiler limits and diagnostics
    cv.Optional(CONF_MAX_CH_SETPOINT): sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=1,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_MIN_CH_SETPOINT): sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=1,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_MAX_MODULATION): sensor.sensor_schema(
        unit_of_measurement=UNIT_PERCENT,
        accuracy_decimals=1,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_OEM_FAULT_CODE): sensor.sensor_schema(
        accuracy_decimals=0,
    ),
    cv.Optional(CONF_OEM_DIAGNOSTIC_CODE): sensor.sensor_schema(
        accuracy_decimals=0,
    ),
    cv.Optional(CONF_MASTER_OT_VERSION): sensor.sensor_schema(
        accuracy_decimals=2,
    ),
    cv.Optional(CONF_SLAVE_OT_VERSION): sensor.sensor_schema(
        accuracy_decimals=2,
    ),
    cv.Optional(CONF_DROPPED_FRAMES): sensor.sensor_schema(
        accuracy_decimals=0,
        state_class=STATE_CLASS_TOTAL_INCREASING,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        icon="mdi:alert-circle-outline",
    ),
    cv.Optional(CONF_MISSED_RESPONSES): sensor.sensor_schema(
        accuracy_decimals=0,
        state_class=STATE_CLASS_TOTAL_INCREASING,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        icon="mdi:message-alert-outline",
    ),
    # Requests the appliance did not answer at all (subset of missed_responses)
    cv.Optional(CONF_SILENT_RESPONSES): sensor.sensor_schema(
        accuracy_decimals=0,
        state_class=STATE_CLASS_TOTAL_INCREASING,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        icon="mdi:message-off-outline",
    ),
    # After a silence, resend the last sent TSet, room setpoint and room temperature as soon as the
    # appliance answers again (some appliances drop these values when they lose communication)
    cv.Optional(CONF_RESEND_AFTER_SILENCE, default=False): cv.boolean,
    cv.Optional(CONF_CH_SETPOINT_LIMIT): cv.All(
        cv.Schema({
            # Fixed limit; also the fallback while number_id has no state yet
            cv.Optional(CONF_MAX_TEMPERATURE): cv.float_range(min=10.0, max=90.0),
            # Adjustable limit from Home Assistant (e.g. a template number)
            cv.Optional(CONF_NUMBER_ID): cv.use_id(number.Number),
            # Also lower thermostat writes of Max CH setpoint (Data-ID 57)
            cv.Optional(CONF_LIMIT_MAX_CH_SETPOINT, default=True): cv.boolean,
            # Reply to the thermostat with its own value instead of the limited one
            cv.Optional(CONF_MASK_FROM_THERMOSTAT, default=False): cv.boolean,
            cv.Optional(CONF_THERMOSTAT_SETPOINT): sensor.sensor_schema(
                unit_of_measurement=UNIT_CELSIUS,
                accuracy_decimals=1,
                device_class=DEVICE_CLASS_TEMPERATURE,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_ACTIVE): binary_sensor.binary_sensor_schema(
                icon="mdi:thermometer-chevron-down",
            ),
        }),
        cv.has_at_least_one_key(CONF_MAX_TEMPERATURE, CONF_NUMBER_ID),
    ),
    cv.Optional(CONF_MANUAL_SETPOINT): cv.Schema({
        # Switch that turns manual mode on/off (e.g. a template switch)
        cv.Required(CONF_SWITCH_ID): cv.use_id(switch.Switch),
        # Number holding the manual flow setpoint in °C (10-90; capped by ch_setpoint_limit)
        cv.Required(CONF_NUMBER_ID): cv.use_id(number.Number),
        # Gateway sets the CH enable flag itself while manual mode is on (wins over block_ch_when_off)
        cv.Optional(CONF_FORCE_CH_ENABLE, default=True): cv.boolean,
        # Switch manual mode off automatically after this time (omit for no timeout)
        cv.Optional(CONF_TIMEOUT): cv.positive_time_period_milliseconds,
    }),
    cv.Optional(CONF_REJECTED_FRAMES): sensor.sensor_schema(
        accuracy_decimals=0,
        state_class=STATE_CLASS_TOTAL_INCREASING,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        icon="mdi:shield-alert-outline",
    ),
    cv.Optional(CONF_FRAME_VALIDATION, default={}): cv.Schema({
        cv.Optional(CONF_CHECK_SPARE_BITS, default=True): cv.boolean,
        cv.Optional(CONF_CHECK_RESPONSE_ID, default=True): cv.boolean,
        cv.Optional(CONF_WRITE_CONFIRMATIONS, default=2): cv.int_range(min=1, max=5),
    }),
    cv.Optional(CONF_TSP): cv.ensure_list(TSP_SCHEMA),
    cv.Optional(CONF_FLAME): binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_HEAT,
    ),
    cv.Optional(CONF_CH_ACTIVE): binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_HEAT,
    ),
    cv.Optional(CONF_DHW_ACTIVE): binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_HEAT,
    ),
    cv.Optional(CONF_FAULT): binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_PROBLEM,
    ),
    cv.Optional(CONF_DIAGNOSTIC): binary_sensor.binary_sensor_schema(),
    cv.Optional(CONF_HOT_WATER_CLIMATE): climate.climate_schema(
        OpenthermClimate,
    ),
    cv.Optional(CONF_HEATING_WATER_CLIMATE): climate.climate_schema(
        OpenthermClimate,
    ).extend({
        # Off was a no-op before; existing automations turning it off must not start blocking CH
        cv.Optional(CONF_BLOCK_CH_WHEN_OFF, default=False): cv.boolean,
    }),
    cv.Optional(CONF_ROOM_CLIMATE): climate.climate_schema(
        OpenthermClimate,
    ).extend({
        cv.Optional(CONF_CURRENT_TEMPERATURE_SENSOR): cv.use_id(sensor.Sensor),
    }),
}).extend(cv.COMPONENT_SCHEMA)


def _rmt_available():
    if not CORE.is_esp32:
        return False
    from esphome.components import esp32, esp32_rmt

    return esp32.get_esp32_variant() not in esp32_rmt.VARIANTS_NO_RMT


def _validate_driver(config):
    config = dict(config)
    driver = config.get(CONF_DRIVER)
    if driver is None:
        driver = DRIVER_RMT if _rmt_available() else DRIVER_BITBANG
    if driver == DRIVER_RMT and not _rmt_available():
        raise cv.Invalid("driver: rmt needs an ESP32 with an RMT peripheral", path=[CONF_DRIVER])
    if driver == DRIVER_BITBANG and not CORE.using_arduino:
        raise cv.Invalid(
            "driver: bitbang needs the Arduino framework; use driver: rmt with ESP-IDF",
            path=[CONF_DRIVER],
        )
    config[CONF_DRIVER] = driver
    return config


CONFIG_SCHEMA = cv.All(CONFIG_SCHEMA, _validate_driver)



async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID], config[CONF_UPDATE_INTERVAL])

    if config[CONF_DRIVER] == DRIVER_RMT:
        from esphome.components import esp32

        # Re-enable ESP-IDF's RMT driver (excluded by default to save compile time)
        esp32.include_builtin_idf_component("esp_driver_rmt")
        cg.add_define("OPENTHERM_USE_RMT")
    await cg.register_component(var, config)

    # Add pins to component
    cg.add(var.set_in_pin(config[CONF_IN_PIN]))
    cg.add(var.set_out_pin(config[CONF_OUT_PIN]))
    cg.add(var.set_slave_in_pin(config[CONF_SLAVE_IN_PIN]))
    cg.add(var.set_slave_out_pin(config[CONF_SLAVE_OUT_PIN]))

    # Register sensors
    if CONF_EXTERNAL_TEMPERATURE in config:
        sens = await sensor.new_sensor(config[CONF_EXTERNAL_TEMPERATURE])
        cg.add(var.set_external_temperature_sensor(sens))
    
    if CONF_RETURN_TEMPERATURE in config:
        sens = await sensor.new_sensor(config[CONF_RETURN_TEMPERATURE])
        cg.add(var.set_return_temperature_sensor(sens))
    
    if CONF_BOILER_TEMPERATURE in config:
        sens = await sensor.new_sensor(config[CONF_BOILER_TEMPERATURE])
        cg.add(var.set_boiler_temperature_sensor(sens))

    if CONF_EXHAUST_TEMPERATURE in config:
        sens = await sensor.new_sensor(config[CONF_EXHAUST_TEMPERATURE])
        cg.add(var.set_exhaust_temperature_sensor(sens))
    
    if CONF_PRESSURE in config:
        sens = await sensor.new_sensor(config[CONF_PRESSURE])
        cg.add(var.set_pressure_sensor(sens))
    
    if CONF_MODULATION in config:
        sens = await sensor.new_sensor(config[CONF_MODULATION])
        cg.add(var.set_modulation_sensor(sens))
    
    if CONF_HEATING_TARGET_TEMPERATURE in config:
        sens = await sensor.new_sensor(config[CONF_HEATING_TARGET_TEMPERATURE])
        cg.add(var.set_heating_target_temperature_sensor(sens))
    
    if CONF_ROOM_TEMPERATURE in config:
        sens = await sensor.new_sensor(config[CONF_ROOM_TEMPERATURE])
        cg.add(var.set_room_temperature_sensor(sens))

    if CONF_ROOM_SETPOINT in config:
        sens = await sensor.new_sensor(config[CONF_ROOM_SETPOINT])
        cg.add(var.set_room_setpoint_sensor(sens))

    for read_sensor_conf in config.get(CONF_READ_SENSORS, []):
        sens = await sensor.new_sensor(read_sensor_conf)
        cg.add(var.add_read_sensor(sens, read_sensor_conf[CONF_MESSAGE_ID]))

    # Phase 1 sensors
    if CONF_MAX_CH_SETPOINT in config:
        sens = await sensor.new_sensor(config[CONF_MAX_CH_SETPOINT])
        cg.add(var.set_max_ch_setpoint_sensor(sens))

    if CONF_MIN_CH_SETPOINT in config:
        sens = await sensor.new_sensor(config[CONF_MIN_CH_SETPOINT])
        cg.add(var.set_min_ch_setpoint_sensor(sens))

    if CONF_MAX_MODULATION in config:
        sens = await sensor.new_sensor(config[CONF_MAX_MODULATION])
        cg.add(var.set_max_modulation_sensor(sens))

    if CONF_OEM_FAULT_CODE in config:
        sens = await sensor.new_sensor(config[CONF_OEM_FAULT_CODE])
        cg.add(var.set_oem_fault_code_sensor(sens))

    if CONF_OEM_DIAGNOSTIC_CODE in config:
        sens = await sensor.new_sensor(config[CONF_OEM_DIAGNOSTIC_CODE])
        cg.add(var.set_oem_diagnostic_code_sensor(sens))

    if CONF_MASTER_OT_VERSION in config:
        sens = await sensor.new_sensor(config[CONF_MASTER_OT_VERSION])
        cg.add(var.set_master_ot_version_sensor(sens))

    if CONF_SLAVE_OT_VERSION in config:
        sens = await sensor.new_sensor(config[CONF_SLAVE_OT_VERSION])
        cg.add(var.set_slave_ot_version_sensor(sens))

    if CONF_DROPPED_FRAMES in config:
        sens = await sensor.new_sensor(config[CONF_DROPPED_FRAMES])
        cg.add(var.set_dropped_frames_sensor(sens))

    if CONF_REJECTED_FRAMES in config:
        sens = await sensor.new_sensor(config[CONF_REJECTED_FRAMES])
        cg.add(var.set_rejected_frames_sensor(sens))
    if CONF_MISSED_RESPONSES in config:
        sens = await sensor.new_sensor(config[CONF_MISSED_RESPONSES])
        cg.add(var.set_missed_responses_sensor(sens))
    if CONF_SILENT_RESPONSES in config:
        sens = await sensor.new_sensor(config[CONF_SILENT_RESPONSES])
        cg.add(var.set_silent_responses_sensor(sens))
    cg.add(var.set_resend_after_silence(config[CONF_RESEND_AFTER_SILENCE]))

    # CH setpoint limit
    if CONF_CH_SETPOINT_LIMIT in config:
        limit_conf = config[CONF_CH_SETPOINT_LIMIT]
        if CONF_MAX_TEMPERATURE in limit_conf:
            cg.add(var.set_ch_limit_default(limit_conf[CONF_MAX_TEMPERATURE]))
        if CONF_NUMBER_ID in limit_conf:
            num = await cg.get_variable(limit_conf[CONF_NUMBER_ID])
            cg.add(var.set_ch_limit_number(num))
        cg.add(var.set_ch_limit_max_tset(limit_conf[CONF_LIMIT_MAX_CH_SETPOINT]))
        cg.add(var.set_ch_limit_mask_ack(limit_conf[CONF_MASK_FROM_THERMOSTAT]))
        if CONF_THERMOSTAT_SETPOINT in limit_conf:
            sens = await sensor.new_sensor(limit_conf[CONF_THERMOSTAT_SETPOINT])
            cg.add(var.set_thermostat_ch_setpoint_sensor(sens))
        if CONF_ACTIVE in limit_conf:
            sens = await binary_sensor.new_binary_sensor(limit_conf[CONF_ACTIVE])
            cg.add(var.set_ch_limit_active_sensor(sens))

    # Manual flow setpoint mode
    if CONF_MANUAL_SETPOINT in config:
        manual_conf = config[CONF_MANUAL_SETPOINT]
        sw = await cg.get_variable(manual_conf[CONF_SWITCH_ID])
        cg.add(var.set_manual_switch(sw))
        num = await cg.get_variable(manual_conf[CONF_NUMBER_ID])
        cg.add(var.set_manual_number(num))
        cg.add(var.set_manual_force_ch_enable(manual_conf[CONF_FORCE_CH_ENABLE]))
        if CONF_TIMEOUT in manual_conf:
            cg.add(var.set_manual_timeout(int(manual_conf[CONF_TIMEOUT].total_milliseconds)))

    validation = config[CONF_FRAME_VALIDATION]
    cg.add(var.set_check_spare_bits(validation[CONF_CHECK_SPARE_BITS]))
    cg.add(var.set_check_response_id(validation[CONF_CHECK_RESPONSE_ID]))
    cg.add(var.set_write_confirmations(validation[CONF_WRITE_CONFIRMATIONS]))

    for tsp in config.get(CONF_TSP, []):
        sens = await sensor.new_sensor(tsp[CONF_SENSOR]) if CONF_SENSOR in tsp else cg.nullptr
        num = (
            await number.new_number(
                tsp[CONF_NUMBER],
                min_value=tsp[CONF_MIN_VALUE],
                max_value=tsp[CONF_MAX_VALUE],
                step=1,
            )
            if CONF_NUMBER in tsp
            else cg.nullptr
        )
        cg.add(var.add_tsp(
            tsp[CONF_INDEX],
            tsp[CONF_SIGNED],
            tsp[CONF_MIN_VALUE],
            tsp[CONF_MAX_VALUE],
            tsp[CONF_POLL_INTERVAL],
            sens,
            num,
        ))

    # Register binary sensors
    if CONF_FLAME in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_FLAME])
        cg.add(var.set_flame_sensor(sens))
    
    if CONF_CH_ACTIVE in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_CH_ACTIVE])
        cg.add(var.set_ch_active_sensor(sens))
    
    if CONF_DHW_ACTIVE in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_DHW_ACTIVE])
        cg.add(var.set_dhw_active_sensor(sens))
    
    if CONF_FAULT in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_FAULT])
        cg.add(var.set_fault_sensor(sens))
    
    if CONF_DIAGNOSTIC in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_DIAGNOSTIC])
        cg.add(var.set_diagnostic_sensor(sens))

    # Register climate controllers if defined
    if CONF_HOT_WATER_CLIMATE in config:
        hot_water_conf = config[CONF_HOT_WATER_CLIMATE]
        hot_water_var = cg.new_Pvariable(hot_water_conf[CONF_ID])
        await cg.register_component(hot_water_var, hot_water_conf)
        await climate.register_climate(hot_water_var, hot_water_conf)
        cg.add(hot_water_var.set_climate_type(ClimateType.HOT_WATER))
        cg.add(var.register_climate(hot_water_var))

    if CONF_HEATING_WATER_CLIMATE in config:
        heating_conf = config[CONF_HEATING_WATER_CLIMATE]
        heating_var = cg.new_Pvariable(heating_conf[CONF_ID])
        await cg.register_component(heating_var, heating_conf)
        await climate.register_climate(heating_var, heating_conf)
        cg.add(heating_var.set_climate_type(ClimateType.HEATING_WATER))
        cg.add(var.register_climate(heating_var))
        cg.add(var.set_block_ch_when_off(heating_conf[CONF_BLOCK_CH_WHEN_OFF]))
        cg.add(heating_var.set_persist_mode(heating_conf[CONF_BLOCK_CH_WHEN_OFF]))

    if CONF_ROOM_CLIMATE in config:
        room_conf = config[CONF_ROOM_CLIMATE]
        room_var = cg.new_Pvariable(room_conf[CONF_ID])
        await cg.register_component(room_var, room_conf)
        await climate.register_climate(room_var, room_conf)
        cg.add(room_var.set_climate_type(ClimateType.ROOM))
        cg.add(room_var.set_read_only(True))
        cg.add(var.register_climate(room_var))
        if CONF_CURRENT_TEMPERATURE_SENSOR in room_conf:
            ext_sensor = await cg.get_variable(room_conf[CONF_CURRENT_TEMPERATURE_SENSOR])
            cg.add(var.set_room_climate_external_sensor(ext_sensor))
    
    # Add library dependencies
    # OpenTherm Library 1.1.4 is vendored here (opentherm_lib.h/.cpp) with interrupt-safe
    # frame transmission on ESP32; no external library dependency.
