# ESPHome OpenTherm Gateway

[![build](https://github.com/sakrut/ESPHome-OpenTherm-Gateway/actions/workflows/build.yml/badge.svg)](https://github.com/sakrut/ESPHome-OpenTherm-Gateway/actions/workflows/build.yml)

An ESPHome external component for OpenTherm boilers using [Ihor Melnyk's adapter](http://ihormelnyk.com/opentherm_adapter) or [DIYLESS Gateway](https://diyless.com/product/esp8266-opentherm-gateway). Works as a **man-in-the-middle gateway** between your thermostat and boiler.

## Features

- ✅ **Monitor**: Status (flame, heating, DHW, fault), temperatures, pressure, modulation
- ✅ **Control**: Override heating/DHW temperature setpoints via Home Assistant
- ✅ **Block heating**: Opt-in `block_ch_when_off`: heating climate Off blocks CH regardless of thermostat
- ✅ **Flow temperature limit**: Opt-in `ch_setpoint_limit` caps the CH setpoint the thermostat sends (heat pumps: better COP)
- ✅ **Manual flow setpoint**: Opt-in `manual_setpoint` switch replaces the thermostat's setpoint and can request heating itself
- ✅ **Smart persistence**: User-set temperatures don't reset (fixed for heating curves)
- ✅ **Diagnostics**: Max setpoints, OEM fault/diagnostic codes, OpenTherm versions
- ✅ **Reset button**: Remote BLOR (Boiler Lock-Out Reset) command
- ✅ **Smart caching**: 80-90% reduction in OpenTherm bus traffic
- ✅ **Configurable update interval** (default 30s)

## Installation

```yaml
external_components:
  - source: github://sakrut/ESPHome-OpenTherm-Gateway
    components: [ opentherm ]
```

## Quick Start

### Minimal Configuration

```yaml
opentherm:
  id: opentherm_gateway
  in_pin: 4           # D2 - to boiler IN
  out_pin: 5          # D1 - to boiler OUT
  slave_in_pin: 12    # D6 - to thermostat OUT
  slave_out_pin: 13   # D7 - to thermostat IN
```

### Full Configuration

See [`example_opentherm.yaml`](example_opentherm.yaml) for complete example.

```yaml
opentherm:
  id: opentherm_gateway
  in_pin: 4
  out_pin: 5
  slave_in_pin: 12
  slave_out_pin: 13
  update_interval: 30s  # Optional

  # Binary sensors
  flame:
    name: "Boiler Flame"
  ch_active:
    name: "Central Heating Active"
  dhw_active:
    name: "Hot Water Active"
  fault:
    name: "Boiler Fault"
  diagnostic:
    name: "Boiler Diagnostic"

  # Temperature sensors
  external_temperature:
    name: "External Temperature"
  return_temperature:
    name: "Return Temperature"
  boiler_temperature:
    name: "Boiler Temperature"
  exhaust_temperature:
    name: "Exhaust Temperature"
  dropped_frames:
    name: "Dropped Frames"  # Corrupt thermostat frames not forwarded to boiler
  rejected_frames:
    name: "Rejected Frames"  # Parity-valid frames failing frame_validation
  missed_responses:
    name: "Missed Responses"  # Boiler gave no usable answer
  silent_responses:
    name: "Silent Responses"  # Boiler did not answer at all (subset of missed)
  resend_after_silence: true  # After a silence, resend TSet / room setpoint / room temperature
  heating_target_temperature:
    name: "Heating Target"  # What boiler actually uses
  room_temperature:
    name: "Room Temperature"  # Intercepted Tr (Data-ID 24)
  room_setpoint:
    name: "Room Setpoint"  # Intercepted TrSet (Data-ID 16)

  # System sensors
  pressure:
    name: "System Pressure"
  modulation:
    name: "Modulation Level"

  # Generic OpenTherm read sensors.
  # message_id is decoded automatically by the component.
  # message_id 0 (Status) is read from intercepted traffic, not polled.
  # More examples and full ID list: doc/read_sensors.md
  read_sensors:
    - message_id: 19
      name: "DHW Flow Rate"
      unit_of_measurement: "L/min"
      accuracy_decimals: 2
      state_class: measurement

    - message_id: 36
      name: "Flame Current"
      unit_of_measurement: "uA"
      accuracy_decimals: 2
      state_class: measurement

    - message_id: 97
      name: "Boiler Power Cycles"
      accuracy_decimals: 0
      state_class: total_increasing

  # Diagnostics (read once at startup)
  max_ch_setpoint:
    name: "Max CH Setpoint"
  max_modulation:
    name: "Max Modulation"
  master_ot_version:
    name: "Master OT Version"
  slave_ot_version:
    name: "Slave OT Version"

  # Fault codes (when active)
  oem_fault_code:
    name: "OEM Fault Code"
  oem_diagnostic_code:
    name: "OEM Diagnostic Code"

  # Climate controls
  hot_water_climate:
    name: "Hot Water"
  heating_water_climate:
    name: "Central Heating"
  room_climate:
    name: "Room Climate"
    # Optional: use external sensor for current room temperature
    # current_temperature_sensor: living_room_temp

# Optional external temperature source for room_climate current_temperature
# sensor:
#   - platform: homeassistant
#     id: living_room_temp
#     entity_id: sensor.living_room_temperature

# Boiler reset button
button:
  - platform: opentherm
    opentherm_id: opentherm_gateway
    name: "Reset Boiler"
    icon: "mdi:restart-alert"
```

## CH Setpoint Limit (flow temperature cap)

The thermostat stays in control, but any flow temperature it requests above the limit is lowered before it reaches the appliance. Useful for heat pumps, where a lower flow temperature means a better COP.

```yaml
number:
  - platform: template
    id: flow_limit
    name: "Max flow temperature"
    min_value: 25
    max_value: 60
    step: 0.5
    initial_value: 40
    optimistic: true
    restore_value: true

opentherm:
  # ...pins...
  ch_setpoint_limit:
    max_temperature: 40          # fixed limit / fallback (10-90 °C)
    number_id: flow_limit        # optional: adjustable from Home Assistant
    limit_max_ch_setpoint: true  # also lower writes of Max CH setpoint (Data-ID 57)
    mask_from_thermostat: false  # true: ACK to thermostat carries its own value
    thermostat_setpoint:
      name: "Thermostat requested flow setpoint"
    active:
      name: "Flow limit active"
```

- Only thermostat `WRITE-DATA` frames for Data-ID 1 (TSet) and, optionally, 57 (MaxTSet) are changed; all other traffic is relayed untouched.
- Requests at or below the limit, including 0 (heating off), pass unchanged.
- An invalid limit (outside 10-90 °C, or no value) disables limiting: the gateway falls back to plain relaying.
- `frame_validation` runs first, on the thermostat's own frame; only a frame that passes is limited. A changed MaxTSet write is confirmed (`write_confirmations`) before it is lowered.
- Overrides via `heating_water_climate` are capped by the same limit.
- `heating_target_temperature` shows what the appliance actually received.

The clamp logic lives in `components/opentherm/ch_limit.h` and has a host unit test:
`g++ -std=c++17 -I components/opentherm tests/ch_limit_unit/ch_limit_test.cpp -o t && ./t`

## Manual Flow Setpoint

With the manual switch on, every TSet write from the thermostat is replaced by your own setpoint (still capped by `ch_setpoint_limit`). With `force_ch_enable`, the gateway also sets the CH enable flag in the Status request, so the appliance heats even when the thermostat does not ask for heat. The thermostat gets its own status flags echoed back.

```yaml
number:
  - platform: template
    id: manual_flow_setpoint
    name: "Manual flow setpoint"
    min_value: 20
    max_value: 60
    step: 0.5
    initial_value: 35
    optimistic: true
    restore_value: true

switch:
  - platform: template
    id: manual_flow
    name: "Manual flow temperature"
    optimistic: true
    restore_mode: ALWAYS_OFF     # back to thermostat control after a reboot

opentherm:
  # ...pins...
  manual_setpoint:
    switch_id: manual_flow
    number_id: manual_flow_setpoint
    force_ch_enable: true        # gateway requests heating itself while on
    timeout: 4h                  # optional: switch off automatically
```

- Manual mode wins over `block_ch_when_off`: with `force_ch_enable` the CH enable flag is set even while the heating climate is Off.
- Manual mode only works while the thermostat is connected: the gateway changes the thermostat's frames and does not talk to the appliance on its own.
- A manual value outside 10-90 °C (or no value) is ignored and the thermostat stays in control.
- `thermostat_setpoint` keeps showing what the thermostat asked for; `heating_target_temperature` shows what the appliance received.

## Wiring (Gateway Mode)

```
[Thermostat] ←→ [ESP Gateway] ←→ [Boiler]
                    ↓
              [Home Assistant]
```

**Boiler side (Master):**
- `in_pin` (4/D2) → Adapter IN
- `out_pin` (5/D1) → Adapter OUT

**Thermostat side (Slave):**
- `slave_in_pin` (12/D6) → Thermostat OUT
- `slave_out_pin` (13/D7) → Thermostat IN

### Physical layer driver (`driver`)

```yaml
opentherm:
  driver: rmt      # default on ESP32 chips with RMT; "bitbang" otherwise
```

- `rmt`: the ESP32's RMT peripheral sends and times every half-bit in hardware, so WiFi, Thread, flash writes and other interrupts can't disturb the signal, also on single-core chips (ESP32-C6, H2, C3). Works with the ESP-IDF framework (no Arduino needed) and with Arduino. Uses 2 RMT TX + 2 RX channels: all of them on an ESP32-C6/C3, so other RMT users (`remote_transmitter`, `remote_receiver`, `esp32_rmt_led_strip`) don't fit there.
- `bitbang`: the original OpenTherm Library, Arduino framework only (ESP8266 and ESP32). On ESP32 frame transmission runs with interrupts disabled.

ESP32-C6 example (ESP-IDF, hand-wired shields): [`example_weheat_flint_c6.yaml`](example_weheat_flint_c6.yaml). Avoid the C6 strapping pins 4, 5, 8, 9, 15, USB 12/13 and UART0 16/17.

## How It Works

### Temperature Control with Heating Curves

- **Thermostat stays in control** - gateway intercepts and monitors
- **Override via climate entities** - set your own temperature in HA
- **Smart persistence** - your temperature doesn't reset to boiler value
- `heating_target_temperature` sensor shows **what boiler uses**
- Climate entity shows **what you requested**
- Boilers with heating curves calculate water temp based on outdoor temp
- `room_climate` is read-only and follows thermostat setpoint (TrSet)
- `room_climate.current_temperature` priority: external sensor, then OpenTherm Tr

### Blocking Central Heating

Opt-in, because Off used to do nothing and existing automations may turn it off:

```yaml
opentherm:
  heating_water_climate:
    name: "Central Heating"
    block_ch_when_off: true   # default false: Off does nothing, as before
```

- **Heating climate Off** - gateway clears CH enable bit in thermostat's Status request (Data-ID 0)
- **Heating climate Heat** - requests forwarded unchanged (default on first boot)
- With the flag on, Off survives reboot/OTA (without it nothing is stored). On ESP8266 power loss needs `restore_from_flash: true`, and a change is written to flash only after `preferences: flash_write_interval` (default 1 min)
- With `block_ch_when_off: true`, HA automations, scenes or voice commands that turn this climate off really block CH
- Upgrading from an older version always starts in Heat, even if HA showed Off before
- Thermostat keeps controlling comfort whenever heating is allowed
- TSet override is overwritten by the thermostat's next TSet write - use Off for reliable blocking

### Smart Caching

- Intercepts thermostat↔boiler communication
- Caches responses (60s timeout)
- Only fetches when cache expires
- Rate limiting (5s minimum between fetches)
- Own reads are queued and sent between thermostat frames (never block the thermostat)
- Corrupt thermostat frames (INVALID/TIMEOUT) are dropped, not forwarded, and counted in `dropped_frames`
- **Result: ~80-90% less bus traffic**

### Frame Validation

Parity catches only half of corrupted frames. Defaults (OpenTherm 2.2 rules, all boilers):

```yaml
opentherm:
  rejected_frames:
    name: "Rejected Frames"
  frame_validation:
    check_spare_bits: true     # request/response bits 27..24 must be 0
    check_response_id: true    # boiler response Data-ID must match the request
    write_confirmations: 2     # 1 = off
```

- A changed WRITE to a persistent boiler parameter (Data-ID 11, 13, 14, 56, 57 or >=128) reaches the boiler only after `write_confirmations` identical frames within 30 s (per TSP index for Data-ID 11). The first frame gets no answer; the thermostat retries. TSet (1) is rewritten every cycle and commands (4) are one-shot, so they are not held.
- Rejected frames are not forwarded or answered, logged at WARN and counted in `rejected_frames`.
- A request without a usable boiler answer is counted in `missed_responses` (relayed and the gateway's own requests). If the boiler did not answer at all, it also counts in `silent_responses`, and the first silence logs the last 20 exchanges at WARN (flight recorder), so DEBUG logging is enough to see what came before it. Many misses point to timing or wiring on the boiler side; see Troubleshooting.
- Some appliances (e.g. Weheat Flint) drop the room setpoint and room temperature after a silence until the thermostat writes them again, which can take a minute or more. `resend_after_silence: true` (default off) makes the gateway resend the last sent TSet (1), room setpoint (16) and room temperature (24) as soon as the boiler answers again, one per thermostat cycle, skipping any the thermostat already rewrote; it gives up after 6 failed attempts.
- Every request to the boiler, relayed or the gateway's own, starts at least 120 ms after the previous conversation ended (OpenTherm 2.2 §4.3 requires 100 ms), and the gateway sends at most one own request per thermostat cycle.

### Transparent Slave Parameters (TSP)

TSP indexes (Data-ID 11) are manufacturer-specific, so nothing is enabled by default. Example: Beretta Exclusive Green / Riello (MemberID 31), heating curve offset at index 0xFA, signed, -5..+5:

```yaml
opentherm:
  tsp:
    - index: 0xFA
      signed: true
      min_value: -5
      max_value: 5
      poll_interval: 5min      # min 1min
      sensor:
        name: "Heating Curve Offset"
      number:
        name: "Heating Curve Offset"
```

- `sensor`: value read every `poll_interval`, between thermostat frames.
- `number`: HA control; writes, then reads back to verify. Values outside min..max are refused.
- Thermostat writes to the index outside min..max are rejected (counted in `rejected_frames`); in-range changes need `write_confirmations` like any Data-ID 11 write.
- Boiler value outside min..max: logged at WARN, `sensor` shows the real value, `number` shows unknown. A restore automation in HA must trigger on the `sensor`, then set the `number`.

## Troubleshooting

### Common Issues

**Climate temperature resets**
- ✅ **Fixed** - Upgrade to latest version
- `heating_target_temperature` sensor shows boiler value
- Climate entity keeps your override

**Sensor shows 0 or doesn't update**
- Enable DEBUG logging (see below)
- Check if thermostat requests these values
- Verify pin wiring

**Build fails (CLIMATE_SCHEMA)**
- Update to ESPHome 2025.12.4+

**Reset doesn't work**
- BLOR only works when boiler is in fault/lockout
- Success is detected from OpenTherm `WRITE_ACK` response type
- Check DEBUG logs for details

### Debug Logging

```yaml
logger:
  level: DEBUG
  logs:
    opentherm.component: DEBUG
    opentherm.climate: DEBUG
```

Look for:
- `Intercepted msg_id` - What's captured
- `Cached X: Y°C` - Cache working
- `Setting X temperature` - Writes
- `X setpoint verified` - Verification

### Many missed responses

`missed_responses` counts requests the boiler did not answer. With `driver: bitbang` the 1 kbit/s signal is timed in software, so interrupt latency matters (`driver: rmt` on ESP32 avoids this):
- Keep logging at DEBUG; VERBOSE adds log output on every frame. `logger: baud_rate: 0` disables serial logging (API logs keep working).
- `wifi: power_save_mode: none` and a decent WiFi signal reduce radio activity during frames.

## Hardware

**Adapters:**
- [Ihor Melnyk OpenTherm adapter](http://ihormelnyk.com/opentherm_adapter)
- [DIYLESS ESP8266 Gateway](https://diyless.com/product/esp8266-opentherm-gateway)

**Tested Boilers:**
- Beretta (with heating curves)
- Various OpenTherm-compatible boilers

## Technical Details

**Architecture:**
- Gateway mode: Master (to boiler) + Slave (from thermostat)
- Physical layer: ESP32 RMT peripheral (`driver: rmt`) or interrupt-driven bit-banging (`driver: bitbang`)
- Smart caching with timeout & rate limiting
- Response processing in `loop()` (not interrupt)

**Dependencies:**
- ESPHome 2022.5.0+ (tested 2025.12.4)
- OpenTherm Library 1.1.4, vendored as `components/opentherm/opentherm_lib.{h,cpp}` (MIT); its physical layer is replaced by `opentherm_rmt.cpp` with `driver: rmt`
- ESP8266 (Arduino) or ESP32 (ESP-IDF or Arduino; ESP-IDF needs `driver: rmt`)

## Documentation

- [`example_opentherm.yaml`](example_opentherm.yaml) - Complete config
- [`docs/upgrade-2.1.0.md`](docs/upgrade-2.1.0.md) - Upgrade from `2.0.0` to `2.1.0` and new config options
- [`CLAUDE.md`](CLAUDE.md) - Architecture & development guide
- [OpenTherm Protocol v2.2](doc/Opentherm%20Protocol%20v2-2.pdf) - Full spec

## Contributing

Contributions welcome! Please:
- Test thoroughly
- Follow existing code style
- Update documentation
- Create PR with clear description

## Credits

- [Ihor Melnyk's OpenTherm Library](https://github.com/ihormelnyk/opentherm_library)
- OpenTherm community
- [rsciriano ESPHome-OpenTherm](https://github.com/rsciriano/ESPHome-OpenTherm)

---

![OpenTherm Gateway](https://github.com/user-attachments/assets/26b1cef0-c159-4238-ae4a-82fa8ff81236)
