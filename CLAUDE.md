# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

ESPHome OpenTherm Gateway - An ESPHome external component that acts as a man-in-the-middle gateway between an OpenTherm boiler controller (thermostat) and the boiler itself. It enables monitoring and control of OpenTherm heating systems through Home Assistant integration.

## Key Architecture

### Component Structure

This is an ESPHome external component with the standard structure:
- `components/opentherm/` - Main component directory
  - `__init__.py` - Main component registration, defines the opentherm hub and all directly attached sensors/binary sensors
  - `opentherm_component.{h,cpp}` - Core C++ gateway implementation
  - `opentherm_climate.{h,cpp}` - Climate entity implementation for HA
  - `ch_limit.h` - Pure frame helpers for the CH setpoint limit and manual mode (clamp, manual TSet, force CH enable, status echo restore), unit-tested in `tests/ch_limit_unit/`
  - `opentherm_lib.{h,cpp}` - Vendored OpenTherm Library 1.1.4 (MIT). Changes: Arduino only without `OPENTHERM_USE_RMT`; its bit-banged physical layer (`begin`, `isReady`, `sendRequest`, `sendResponse`, `process`, `end`, ...) is compiled only without `OPENTHERM_USE_RMT`, and on ESP32 its frame transmission runs inside `portENTER_CRITICAL` (see Component Dependencies). Protocol helpers (`buildRequest`, `parity`, `getFloat`, ...) are shared. `opentherm_component.h` includes `OpenTherm.h` instead when one is on the include path (the host test stub), and `opentherm_lib.cpp`/`opentherm_rmt.cpp` compile to nothing then
  - `opentherm_rmt.cpp` - Physical layer on the ESP32 RMT peripheral (`driver: rmt`, define `OPENTHERM_USE_RMT`): same `OpenTherm` public API, one RMT TX + one RX channel per instance (2 + 2 for the gateway). TX output inverted (RMT level 1 = active = pin LOW, idle HIGH also before the first frame). Master `sendRequest()`: transmit, then arm RX (own frame never captured), wait up to 1 s polling `esphome::delay(1)`, abort the receive on timeout. Slave: RX always armed; the receive-done ISR sets a flag for a frame (see noise below); `process()` (from `loop()`) decodes, calls `processRequest`, then re-arms. Captures with fewer than `MIN_FRAME_SYMBOLS` (16; a frame has 18-34) are noise: the receive-done ISR re-arms the receiver itself (`rmt_receive` is ISR-safe and the driver re-enables the channel before the callback), so a frame right after a spike is not missed; if that fails they are not passed on as frames (master keeps waiting for the real answer), counted, and reported at most every 10 s as WARN `Noise on GPIOx`. An undecodable frame logs its runs at DEBUG (`+us` active, `-us` idle) for diagnosis. `isReady()` is false only while a received frame is unprocessed
  - `opentherm_manchester.h` - Pure Manchester encode/decode (34 bits, 500 µs half-bits, '1' = active-idle). The decoder takes the active level from the first captured run (polarity independent), merges equal runs, accepts runs of 250-1250 µs, treats the last idle run (or its absence) as the stop bit's second half, and rejects anything else (`DecodeResult`). Unit-tested in `tests/manchester_unit/`
  - `sensor.py`, `binary_sensor.py`, `climate.py` - **Separate platform integrations** (alternative configuration style, not used in main examples)

**Important**: This component supports two configuration patterns:
1. **Hub pattern** (used in examples): Define sensors directly under the `opentherm:` component
2. **Platform pattern**: Define sensors separately under `sensor:`, `binary_sensor:`, `climate:` platforms (requires `opentherm_id` reference)

### Gateway Architecture (Critical)

The component operates in **gateway mode** with 4 pins:
- `in_pin`/`out_pin` - Communication with the boiler (acts as Master)
- `slave_in_pin`/`slave_out_pin` - Communication with the thermostat (acts as Slave)

The component intercepts OpenTherm requests from the thermostat, forwards them to the boiler, and relays responses back. This allows monitoring and optional override of setpoints while the original thermostat remains in control.

Key implementation details:
- Two OpenTherm library instances: `ot_` (master) and `slave_ot_` (slave)
- Static singleton pattern (`instance_`) for interrupt handlers
- `processRequest()` is the core intercept function that forwards requests and caches sensor values. It forwards only frames the library reports as `SUCCESS`; `INVALID`/`TIMEOUT` frames (partial or late) are dropped and counted, because forwarding them sends random type/id/data to the boiler. `SUCCESS` frames then pass `frame_validation` (see Frame Safety) before forwarding
- `last_status_response_` caches the most recent status for sensor publishing
- Component polls every 30 seconds (PollingComponent base)
- **Smart caching**: Values intercepted from thermostat↔boiler communication are cached with 1-minute timeout
- Only stale cached values trigger actual requests to the boiler, minimizing bus overhead. These reads are queued and sent one at a time from `loop()` right after a relayed thermostat frame, so they never block thermostat traffic
- Physical layer selectable with `driver:` (validated in `_validate_driver()` in `__init__.py`): `rmt` (default where the ESP32 variant has RMT; adds `OPENTHERM_USE_RMT` and re-enables the excluded `esp_driver_rmt` IDF component) or `bitbang` (interrupt-driven via `IRAM_ATTR` handlers; Arduino framework only, rejected with ESP-IDF). If RMT channels can't be created, `setup()` calls `mark_failed()`
- The component uses ESPHome's `millis()`/`delay()` (`esphome/core/hal.h`), so it builds without Arduino
- Immediate verification after temperature setpoint changes

### Climate Entity Pattern

`OpenthermClimate` provides Home Assistant climate entities for:
- Hot water temperature control
- Central heating temperature control

Each climate entity uses a callback pattern to communicate temperature changes back to the main component, which then sends OpenTherm WRITE commands.

Heating climate mode is persisted only with `block_ch_when_off: true` (`persist_mode_`), in its own preference key (`mode_pref_`, saved in `control()`), not `restore_state_()`: older firmware saved Off as a no-op, and restoring it after an upgrade would silently block CH. No saved key = HEAT. With `heating_water_climate.block_ch_when_off: true` (default false, opt-in because Off used to be a no-op), Off blocks CH: `processRequest()` clears the master CH enable bit (bit 8) in the thermostat's READ Status (Data-ID 0) frame, after frame validation (`buildRequest()` recomputes parity, so rewriting first would hide a corrupted frame). The boiler's Status response echoes the cleared bit back to the thermostat. Manual mode with `force_ch_enable` wins over this block (see CH Setpoint Limit and Manual Flow Setpoint).

## Build and Test Commands

### Local Build with Docker (Recommended)
```bash
# Create secrets file (required for build)
echo -e "wifi_ssid: 'test_ssid'\nwifi_password: 'test_password'\nesphome_fallback_password: 'fallback'" > secrets.yaml

# Build using Docker
docker run --rm -v "${PWD}":/config esphome/esphome compile build.yaml

# Build example configuration (includes all sensors)
docker run --rm -v "${PWD}":/config esphome/esphome compile example_opentherm.yaml
```

### Local Build with ESPHome Installed
```bash
# Install ESPHome (if not already installed)
pip install esphome

# Create secrets file
echo -e "wifi_ssid: 'test_ssid'\nwifi_password: 'test_password'\nesphome_fallback_password: 'fallback'" > secrets.yaml

# Compile
esphome compile build.yaml
```

### Host Tests (gateway logic, no device)
`tests/host/test_gateway.cpp` compiles the real `opentherm_component.cpp` and `opentherm_climate.cpp` against stubs in `tests/host/stubs` (fake ESPHome entities, fake `OpenTherm` bus recording frames sent to boiler/thermostat, fake `millis()`). Covers frame validation, write confirmations, TSP read/set/range, CH blocking, climate mode restore, CH setpoint limit, manual mode (incl. precedence over CH blocking), `missed_responses`/`silent_responses` and `resend_after_silence`. The fake bus reports `bus.zero_status` (default `TIMEOUT`) as the status of a 0 answer. `ch_limit.h` has its own unit test: `g++ -std=c++17 -I components/opentherm tests/ch_limit_unit/ch_limit_test.cpp -o t && ./t`. New library or ESPHome calls in the component need a matching stub.
```bash
g++ -std=gnu++20 -Wall -Wextra -I tests/host/stubs -I components/opentherm tests/host/test_gateway.cpp components/opentherm/opentherm_component.cpp components/opentherm/opentherm_climate.cpp -o host_tests && ./host_tests
# Windows without g++:
docker run --rm -v "${PWD}":/src -w /src gcc:14 sh -c "g++ -std=gnu++20 -Wall -Wextra -I tests/host/stubs -I components/opentherm tests/host/test_gateway.cpp components/opentherm/opentherm_component.cpp components/opentherm/opentherm_climate.cpp -o host_tests && /src/host_tests"
```

### Validation Without Full Build
```bash
# Validate Python syntax
python -m py_compile components/opentherm/__init__.py
python -m py_compile components/opentherm/sensor.py
python -m py_compile components/opentherm/binary_sensor.py
python -m py_compile components/opentherm/climate.py

# ESPHome config validation (faster than full compile)
esphome config build.yaml
```

### CI/CD
The GitHub Actions workflow (`.github/workflows/build.yml`) automatically builds `build.yaml` on push/PR to main. The workflow:
1. Creates a dummy `secrets.yaml` with placeholder values
2. Installs the latest ESPHome release from PyPI (avoids Docker Hub pull rate limits; catches upstream breaking changes early)
3. Runs host tests (`tests/host`, g++), then validates the component compiles successfully
4. Compiles `tests/minimal_hub/minimal_hub_test.yaml` (hub-only config with no top-level platform sections, regression test for issue #17)
5. Compiles `tests/tsp/tsp_test.yaml` (`frame_validation`, `rejected_frames`, `tsp` with sensor/number)
6. Runs the `ch_limit.h` unit test and compiles `tests/ch_setpoint_limit/ch_setpoint_limit_test.yaml` (ESP32-S3 Arduino, default `driver: rmt`: `ch_setpoint_limit`, `manual_setpoint`, `missed_responses`)
7. Runs the Manchester unit test (`tests/manchester_unit`) and compiles `tests/esp32c6_rmt/esp32c6_rmt_test.yaml` (ESP32-C6, ESP-IDF, `driver: rmt`)

The release workflow (`.github/workflows/release.yml`) runs on `v*` tag push: it reuses the build workflow (`workflow_call`) and, only if that passes, creates the GitHub release with auto-generated notes. It sets `permissions: contents: write` because the repo's default `GITHUB_TOKEN` is read-only. To release, push a tag (`git tag v2.4.0 && git push origin v2.4.0`) and edit the release text afterwards if needed; do not create the release manually first.

## Component Dependencies

- ESPHome 2022.5.0 or newer; `driver: rmt` needs ESP-IDF 5 (ESPHome 2025+). Frameworks: ESP-IDF (ESP32, `driver: rmt`) or Arduino (ESP8266 `bitbang`, ESP32 either driver)
- OpenTherm Library 1.1.4, vendored as `components/opentherm/opentherm_lib.{h,cpp}` (no `cg.add_library()`). With `driver: bitbang` on ESP32 the bit-banged transmission of a frame (~34 ms) runs inside `portENTER_CRITICAL`, because Arduino's `noInterrupts()`/`interrupts()` don't nest on ESP32 (the library calls `interrupts()` itself) and WiFi/flash interrupts would otherwise stretch the 500 µs half-bits
- Required ESPHome platforms: binary_sensor, sensor, climate, button, number, switch (auto-loaded via `AUTO_LOAD` in `__init__.py`; no empty top-level sections needed)

## OpenTherm Protocol Documentation

Official OpenTherm Protocol Specification v2.2 is available in [doc/Opentherm Protocol v2-2.pdf](doc/Opentherm Protocol v2-2.pdf). This document contains:
- Physical layer specifications (Manchester encoding, 1000 bits/sec)
- Data-link layer protocol (32-bit frames with parity)
- Application layer with 7 data classes
- Complete list of 128 predefined Data IDs (0-127)

Key protocol facts:
- Point-to-point Master/Slave communication (Room Unit = Master, Boiler = Slave)
- Manchester encoding at 1000 bits/sec nominal
- 32-bit frames: Parity(1) + MsgType(3) + Spare(4) + DataID(8) + DataValue(16)
- Message types: READ-DATA, WRITE-DATA, INVALID-DATA, and corresponding ACK/responses
- Timing: Master must communicate every 1 sec (+15%), Slave responds in 20-800ms
- Two-wire polarity-free connection with concurrent power supply and data

## Configuration Notes

### Pin Configuration
Default pins match NodeMCU/ESP8266 layout:
- in_pin: 4 (D2)
- out_pin: 5 (D1)
- slave_in_pin: 12 (D6)
- slave_out_pin: 13 (D7)

ESP32-C6 (`example_weheat_flint_c6.yaml`, ESP-IDF, `driver: rmt`): avoid strapping pins 4, 5, 8, 9, 15, USB 12/13, UART0 16/17. The C6 has exactly 2 RMT TX + 2 RX channels, all used by the gateway.

### Important Behavioral Notes
- The original thermostat (Master Controller) remains in control
- Temperature setpoints can be overridden via the climate entities
- If the boiler has heating curves enabled, it may ignore the setpoint override
- All sensors are optional in the configuration
- **Polling interval**: Configurable via `update_interval` (default: 30 seconds) - determines how often sensor states are published to Home Assistant
  - Example: `update_interval: 60s` for slower updates
  - Valid units: `s` (seconds), `min` (minutes), `ms` (milliseconds)
- **Smart caching**: Sensor values are cached from intercepted thermostat↔boiler communication (1-minute timeout)
  - If termostat regularly requests a value, gateway uses the cached value (zero additional bus traffic)
  - If cache expires (no request from thermostat for >1 minute), gateway requests it directly
  - **WRITE-DATA caching**: For WRITE requests the component caches the frame actually sent to the boiler (after limit / manual mode), not the WRITE-ACK data: some appliances (e.g. Weheat Flint) acknowledge every write with data 0
- **Immediate feedback**: When setting temperatures via climate entities, the component verifies the setpoint immediately and updates the UI
- **Room climate (read-only)**: `room_climate` displays room data; `target_temperature` follows intercepted thermostat TrSet
- **External room source**: `room_climate.current_temperature_sensor` can override `current_temperature` (fallback to intercepted Tr)

### Phase 1 Features - Boiler Limits & Diagnostics

The component includes Phase 1 diagnostic and limit sensors that are read automatically:

**Startup-time sensors** (read once during `setup()`):
- `max_ch_setpoint` - Maximum CH water setpoint supported by boiler (Data-ID 57)
- `max_modulation` - Maximum relative modulation level (Data-ID 14)
- `master_ot_version` - OpenTherm protocol version of thermostat (Data-ID 124)
- `slave_ot_version` - OpenTherm protocol version of boiler (Data-ID 125)

**Dynamic diagnostic sensors** (read during `update()` when fault/diagnostic active):
- `oem_fault_code` - Manufacturer-specific fault code (Data-ID 5, low byte)
- `oem_diagnostic_code` - Manufacturer-specific diagnostic code (Data-ID 115)

Example configuration:
```yaml
opentherm:
  id: opentherm_gateway
  # ... pin configuration ...

  # Phase 1 - Boiler Limits (read once at startup)
  max_ch_setpoint:
    name: "Max CH Setpoint"

  max_modulation:
    name: "Max Modulation"

  master_ot_version:
    name: "Master OT Version"

  slave_ot_version:
    name: "Slave OT Version"

  # Phase 1 - Diagnostics (read when fault/diagnostic active)
  oem_fault_code:
    name: "OEM Fault Code"

  oem_diagnostic_code:
    name: "OEM Diagnostic Code"
```

**Benefits**:
- Users can see their boiler's actual maximum temperature limit (helps understand why certain setpoints are rejected)
- Better error reporting with manufacturer-specific diagnostic codes
- Protocol version detection for compatibility checking
- Minimal bus overhead (static values read once, diagnostics only when needed)

### Boiler Reset Button

The component provides an optional reset button that sends the OpenTherm BLOR (Boiler Lock-Out Reset) command. This is useful for:
- Recovering from fault conditions without physical access to the boiler
- Clearing lockout states remotely via Home Assistant
- Can be used in Home Assistant automations for automatic recovery based on sensor conditions

Example configuration:
```yaml
button:
  - platform: opentherm
    opentherm_id: opentherm_gateway
    name: "OpenTherm Reset Boiler"
    icon: "mdi:restart-alert"
```

The button sends a WRITE-DATA command with Data ID 4 (Command) and Command-Code 1 (BLOR) as per OpenTherm Protocol Specification section 5.3.3.
BLOR success should be treated as an OpenTherm `WRITE_ACK` response type.

## Testing Configuration

Use `example_opentherm.yaml` as a reference for testing. It includes:
- All available sensors and binary sensors
- Both climate entities
- Template sensors demonstrating how to use the exposed values
- Local external_components configuration for development

For testing as an external component (production usage):
```yaml
external_components:
  - source: github://sakrut/ESPHome-OpenTherm-Gateway
    components: [ opentherm ]
```

### Configuration Options

The component supports the following optional parameters:

```yaml
opentherm:
  id: opentherm_gateway
  # Pin configuration (required)
  in_pin: 4
  out_pin: 5
  slave_in_pin: 12
  slave_out_pin: 13

  # Update interval (optional, default: 30s)
  update_interval: 60s  # Can be in seconds (s), minutes (min), or milliseconds (ms)

  # All sensors, binary sensors, and climate entities are optional
  # See example_opentherm.yaml for complete list
```

## Code Modification Guidelines

### Adding New Sensors to Main Component
When adding sensors to the hub pattern (recommended approach):

1. **In `__init__.py`:**
   - Add constant: `CONF_NEW_SENSOR = "new_sensor"`
   - Add to `CONFIG_SCHEMA` with appropriate `sensor.sensor_schema()` or `binary_sensor.binary_sensor_schema()`
   - Add registration in `to_code()`:
     ```python
     if CONF_NEW_SENSOR in config:
         sens = await sensor.new_sensor(config[CONF_NEW_SENSOR])
         cg.add(var.set_new_sensor(sens))
     ```

2. **In `opentherm_component.h`:**
   - Add pointer: `sensor::Sensor *new_sensor_{nullptr};`
   - Add setter: `void set_new_sensor(sensor::Sensor *sensor) { new_sensor_ = sensor; }`

3. **In `opentherm_component.cpp`:**
   - Implement reading in `update()`:
     ```cpp
     float new_value = getNewValue();  // Add getter if needed
     if (new_sensor_ != nullptr && !std::isnan(new_value))
         new_sensor_->publish_state(new_value);
     ```
   - Add getter method if reading from boiler:
     ```cpp
     float OpenthermComponent::getNewValue() {
         unsigned long response = ot_->sendRequest(
             ot_->buildRequest(OpenThermRequestType::READ, OpenThermMessageID::NewID, 0));
         return ot_->isValidResponse(response) ? ot_->getFloat(response) : NAN;
     }
     ```

### Adding Platform Sensors (Alternative)
For platform-based sensors (separate `sensor:`, `binary_sensor:` sections), modify the respective platform files (`sensor.py`, `binary_sensor.py`, `climate.py`) instead of `__init__.py`. Note: This pattern requires users to reference the hub via `opentherm_id`.

### OpenTherm Protocol Details

**Request Construction:**
```cpp
unsigned long request = ot_->buildRequest(
    OpenThermRequestType::READ,      // or WRITE
    OpenThermMessageID::TSet,        // Message ID from OpenTherm library
    data                              // 0 for READ, actual data for WRITE
);
unsigned long response = ot_->sendRequest(request);
```

**Common Message IDs (from OpenTherm spec):**
- `0` - Status flags (Master and Slave) - **MANDATORY**
- `1` - Control setpoint (TSet) - CH water temp setpoint - **MANDATORY**
- `3` - Slave configuration flags - **MANDATORY**
- `5` - Application-specific fault flags / OEM fault code - **Phase 1: oem_fault_code**
- `14` - Maximum relative modulation level setting - **Phase 1: max_modulation**
- `17` - Relative modulation level - **MANDATORY**
- `18` - CH water pressure
- `25` - Boiler water temperature - **MANDATORY**
- `26` - DHW temperature (Tdhw)
- `27` - Outside temperature (Toutside)
- `28` - Return water temperature (Tret)
- `56` - DHW setpoint (TdhwSet)
- `57` - Max CH water setpoint - **Phase 1: max_ch_setpoint**
- `115` - OEM diagnostic code - **Phase 1: oem_diagnostic_code**
- `124/125` - OpenTherm version (Master/Slave) - **Phase 1: master_ot_version / slave_ot_version**

**Data Classes (Section 5.3 of spec):**
1. Control and Status Information (IDs 0, 1, 5, 8, 115)
2. Configuration Information (IDs 2, 3, 124-127)
3. Remote Commands (ID 4)
4. Sensor and Informational Data (IDs 16-33, 116-123)
5. Pre-Defined Remote Boiler Parameters (IDs 6, 48-63)
6. Transparent Slave Parameters (IDs 10-11)
7. Fault History Data (IDs 12-13)
8. Control of Special Applications (IDs 7, 9, 14-15, 100)

**Response Handling:**
- Always check `ot_->isValidResponse(response)` before using data
- Extract float values: `ot_->getFloat(response)`
- Convert temperatures for WRITE: `ot_->temperatureToData(float_temp)`
- Extract status bits: `ot_->isFlameOn(response)`, `ot_->isCentralHeatingActive(response)`, etc.

### Interrupt Safety
With `driver: bitbang`, all interrupt handlers must be marked `IRAM_ATTR` and access only static members or members via the static `instance_` pointer. With `driver: rmt` the only ISR is the RMT receive-done callback, which just stores the symbol count and sets `rxDone`. The handlers (`handleInterrupt()`, `slaveHandleInterrupt()`) follow this pattern. `processRequest()` is not an interrupt handler: the library calls it from `slave_ot_->process()`, i.e. from `loop()`.

### Component Lifecycle
1. **setup()** - Initialize OpenTherm instances, register climate callbacks
2. **loop()** - Process slave OpenTherm communication (`slave_ot_->process()`), intercepted responses, and at most one queued boiler read (`fetchPendingValue()`)
3. **update()** - Called at the configured `update_interval` (default: 30s) to publish cached values to Home Assistant and queue reads for stale ones (non-blocking)
4. **processRequest()** - Static callback for intercepting thermostat requests and caching sensor values

### Smart Caching System

The component implements intelligent caching to minimize OpenTherm bus traffic:

**How it works**:
1. All thermostat→boiler communication flows through `processRequest()` (called from `loop()`)
2. Responses are stored and processed later in `loop()`
3. When a response contains sensor data (temperature, pressure, modulation, etc.), it's cached with a timestamp
4. When Home Assistant requests sensor updates (every 30s), the component checks cache first:
   - **Cache fresh** (< 1 minute old): Use cached value, **zero bus traffic**
   - **Cache stale but recent** (> 1 min, < 5s since last fetch): Use stale value, **prevent spam**
   - **Cache very stale** (> 5s since last fetch): Queue a read; `loop()` sends it within 200ms after the next relayed thermostat frame, at most one own request per relayed frame (or, with the thermostat silent for 3s, one per second). The new value is published on the next `update()`
   - Values with no configured sensor/climate consuming them are never read

**Cached Data IDs**:
- `Toutside` (27) - External temperature
- `Tret` (28) - Return water temperature
- `Tboiler` (25) - Boiler water temperature
- `CHPressure` (18) - Central heating pressure
- `RelModLevel` (17) - Relative modulation level
- `TSet` (1) - CH water temperature setpoint
- `Tdhw` (26) - DHW temperature
- `TdhwSet` (56) - DHW setpoint

**Safety Features**:
- **Interrupt safety**: Cache updates happen in `loop()`, not interrupt context
- **Rate limiting**: Minimum 5 seconds between fetch requests for the same sensor; at most one gateway request (read or resend) per thermostat cycle (`own_request_since_relay_`, cleared by each relayed frame)
- **Conversation gap**: every request to the appliance goes through `talkToAppliance()`, which waits until `MIN_CONVERSATION_GAP_` (120 ms) after the previous conversation ended (OpenTherm 2.2 §4.3: the master waits 100 ms after the end of a conversation). This spaces own requests after a relayed frame and a relayed frame after an own request; never call `ot_->sendRequest()` directly
- **Millis overflow safe**: Uses unsigned arithmetic that handles 49-day overflow correctly
- **Failure handling**: Failed fetches don't spam the bus (timestamp updated even on failure)

**Benefits**:
- Reduces active polling requests by ~80-90% if thermostat regularly queries these values
- Gateway remains transparent - doesn't add delay to thermostat↔boiler communication
- Fallback polling ensures values are available even if thermostat doesn't request them
- Robust against edge cases (overflow, failures, spam scenarios)

**Configuration** (in [opentherm_component.h](components/opentherm/opentherm_component.h#L132-L133)):
```cpp
const unsigned long CACHE_TIMEOUT_{60000};        // 1 minute - cache freshness
const unsigned long MIN_FETCH_INTERVAL_{5000};    // 5 seconds - rate limit
const unsigned long FETCH_WINDOW_{200};           // own reads start within 200ms after a relayed frame
const unsigned long THERMOSTAT_SILENT_{3000};     // no thermostat traffic for 3s: read without waiting
static constexpr uint32_t MIN_CONVERSATION_GAP_ = 120;   // ms between conversations (spec: >= 100)
static constexpr uint32_t OWN_REQUEST_INTERVAL_ = 1000;  // own requests while the thermostat is silent
```

### Frame Safety and Anomaly Logging

- Thermostat frames with library status `INVALID` (partial Manchester frame) or `TIMEOUT` (late/stuck) are **not forwarded**. Each one logs `WARN Dropped thermostat frame 0x... (INVALID|TIMEOUT)` and increments the optional `dropped_frames` sensor (diagnostic, `total_increasing`), so HA history records them without a log listener.
- A boiler response that is `0` (no answer) or has bad parity is not relayed to the thermostat; the thermostat times out and retries. A response of 0 increments the optional `missed_responses` sensor (diagnostic, `total_increasing`; the gateway's own requests count too) and logs WARN `No answer ...` when the library status is `TIMEOUT` (silence) or `No readable answer ...` otherwise (RMT: answer arrived but did not decode). An answer that fails `isValidReply()` counts in `rejected_frames` instead.
- Silence tracking (`noteApplianceAnswer()`): a silent request increments `silent_responses`; the first one after an answer logs WARN `Appliance silent` and dumps the flight recorder (`exchange_log_`, last 20 exchanges: relayed and own, with thermostat frame, sent frame, answer, kind). The first valid answer afterwards logs `Appliance answering again after x s` and, with `resend_after_silence: true` (default false), queues the last sent WRITE frames of TSet (1), TrSet (16) and Tr (24) (`last_sent_write_`, the frames actually sent, so after limit/manual rewrites). `sendPendingResend()` sends one per own-request window (`ownRequestWindowOpen()`: one per relayed thermostat frame, shared with `fetchPendingValue()`, which it takes priority over), so the three go out in three consecutive thermostat cycles. An id the thermostat rewrote meanwhile is dropped, including the write that itself ended the silence (`noteApplianceAnswer()` runs before the resend bit is cleared). Gives up after 6 failed attempts.
- `processRequest()` logs nothing between receiving a thermostat frame and answering it (except rejections, which end the exchange): log output (USB serial, API over WiFi) delays the exchange and causes boiler timeouts, worst at VERBOSE. Logging follows `slave_ot_->sendResponse()`.
- `last_status_response_` is only updated from valid Status responses.
- Every thermostat WRITE-DATA frame is tracked per data-id (per TSP index for Data-ID 11): the first write logs at WARN (expected once per key after boot), changed data logs at DEBUG. A WARN for a new key long after boot points to a corrupted frame.
- Parity passes for ~50% of corrupted frames (root cause of the Beretta heating curve jumping to about -100: a corrupted `WRITE ID 11` TSP 0xF0 frame landing on 0xFA). `frame_validation` (defaults on, OT 2.2 rules) adds:
  - `check_spare_bits`: request with bits 27..24 set is rejected; same for responses.
  - `check_response_id`: boiler response must be a response type with the request's Data-ID (and the requested index for a TSP READ_ACK), else it is not relayed. `isValidReply()` implements this; the gateway's own queued reads use it too.
  - `write_confirmations` (default 2, 1 = off): a changed WRITE to a persistent parameter (Data-ID 11, 13, 14, 56, 57 or >=128) is forwarded only after that many identical frames within `CONFIRM_WINDOW_` (30 s) (`checkThermostatWrite()`). The first gets no answer; the thermostat retries. TSet (1, rewritten every cycle, self-heals) and Command (4, one-shot) are not held. A pending write replaced by different data or expired logs WARN "Discarded unconfirmed" (corruption signature). Pending map capped at 8, oldest evicted.
- Rejected frames are not forwarded/answered, log WARN `Rejected frame 0x... (reason)` and increment optional `rejected_frames` (diagnostic, `total_increasing`).
- Validation runs on the original thermostat frame, before any rewrite. Rewrite order after validation: manual mode (TSet, CH enable), CH setpoint limit, then CH blocking (skipped while manual mode forces CH enable).

```yaml
opentherm:
  dropped_frames:
    name: "Dropped Frames"
  rejected_frames:
    name: "Rejected Frames"
  frame_validation:
    check_spare_bits: true
    check_response_id: true
    write_confirmations: 2
```

### CH Setpoint Limit and Manual Flow Setpoint (opt-in)

Logic in `ch_limit.h` (pure, no Arduino), wired in `processRequest()`:
- `ch_setpoint_limit`: `max_temperature` and/or `number_id` (number wins once it has a state; outside 10..90 °C = no limit). Thermostat WRITE TSet (1) above the limit is lowered; MaxTSet (57) too with `limit_max_ch_setpoint` (default true), after its write confirmation. `mask_from_thermostat` echoes the thermostat's own value in the WRITE-ACK. `setHeatingTargetTemperature()` (climate override) is capped as well. Sensors: `thermostat_setpoint` (raw thermostat TSet), `active` (binary).
- `manual_setpoint`: `switch_id` + `number_id`. While on, every thermostat TSet write is replaced by the number (capped by the limit); with `force_ch_enable` (default true) bit 8 is set in READ Status and the thermostat gets its own master flags back in the response (`restore_master_status_echo`). Optional `timeout` turns the switch off (`checkManualTimeout()` in `loop()`). Needs the thermostat connected: the gateway only rewrites its frames.

### Transparent Slave Parameters (opt-in)

TSP indexes are manufacturer-specific, so `tsp:` entries are never enabled by default and MemberID is not used for auto-detection. Per entry (`TspParam` in `tsp_params_`):
- `index`, `signed` (int8 decode), `min_value`/`max_value`.
- `poll_interval` (default 5min, min 1min): READ queued through `pending_fetches_` (`PendingFetch.data` = index << 8), result checked in `update()` by `checkTsp()`.
- `sensor`, `number` (`OpenthermNumber`, header-only, control callback set in `setup()`): `writeTsp()` writes WRITE ID 11, requires WRITE_ACK, reads back to verify. Blocking, like climate setpoint writes.
- Thermostat WRITE ID 11 to a configured index with a value outside min..max is rejected in `checkThermostatWrite()` before confirmations (repetition does not help a bad value).
- No on-device guard (owner decision): an out-of-range read logs WARN, the sensor gets the real value, the number gets NAN (unknown); restoring is an HA automation triggered on the sensor.

Known mapping: Beretta Exclusive Green (MemberID 31), index 0xFA = heating curve offset, int8, -5..+5 (found by test, no public doc).

## Debugging and Common Issues

### Enable Debug Logging
Add to your YAML configuration:
```yaml
logger:
  level: DEBUG
  logs:
    opentherm.component: DEBUG
    opentherm.climate: DEBUG
```

### Key Debugging Points
1. **No sensor readings**: Check that `last_status_response_` is being updated in `processRequest()`
2. **Climate controls not working**: Verify the callback is set in `setup()` and that WRITE requests return valid responses
3. **Gateway not intercepting**: Ensure `slave_ot_->process()` is called in `loop()` and pins are correctly configured
4. **Interrupt issues**: Verify IRAM_ATTR marking and static instance pointer access
5. **Sensors stuck at 0 or not updating**:
   - Check cache initialization - there was a bug where `last_update == 0` caused overflow in time calculations
   - Enable VERBOSE logging to see if values are being intercepted and cached
   - Verify thermostat is actually requesting these values (VERBOSE logs show "Relayed 0x... -> 0x...")

### Recent Bug Fixes

**Cache Initialization Issue** (Fixed):
- **Problem**: Sensors remained at 0 or didn't update for extended periods
- **Root Cause**: When `last_update == 0`, the expression `now - last_update` resulted in a huge number, triggering rate limiting
- **Solution**: Special handling for `last_update == 0` to immediately fetch value on first access
- **Impact**: Fixes sensors that weren't initializing properly

**TSet WRITE-DATA Caching** (Fixed):
- **Problem**: `heating_target_temperature` stayed at 0 even though thermostat was setting it
- **Root Cause**: Thermostats typically use WRITE (not READ) for TSet, and component only cached READ responses
- **Solution**: `processRequest()` now caches READ responses and the sent WRITE requests
- **Impact**: TSet and other setpoint sensors now update when thermostat sets them

**BLOR Enhanced Logging** (Added):
- **Enhancement**: Added detailed hex logging for BLOR command request/response with high/low byte breakdown
- **Purpose**: Help diagnose why boiler reset isn't working (usually boiler isn't in lockout state)
- **Note**: BLOR only works when boiler is actually in lockout/fault state

### Common OpenTherm Request Patterns
- **Status requests** are periodic and critical - they update `last_status_response_` which feeds all binary sensors
- **Temperature reads** use smart caching - if thermostat requested the value recently (<1 min), cached value is used
- **Temperature writes** happen immediately when climate entity target is changed, with immediate verification
- The component forwards thermostat requests unchanged, except clearing the CH enable bit in Status while `heating_water_climate` is Off and `block_ch_when_off: true`, and the opt-in `ch_setpoint_limit` / `manual_setpoint` rewrites (corrupt INVALID/TIMEOUT frames are dropped; frames failing `frame_validation` or unconfirmed protected writes are not forwarded)

### Temperature Setpoint Verification

When setting DHW or CH temperatures via climate entities, the component implements robust verification with retry logic:

**Process**:
1. **User sets temperature** in Home Assistant
2. **Component sends WRITE command** to boiler with the requested temperature
3. **100ms delay** - Allows boiler to process the write command
4. **Verification with retry** - Component reads back the actual setpoint from the boiler
   - Up to 3 retry attempts with exponential backoff (50ms, 100ms, 200ms)
   - Handles cases where boiler is slow to update internal state
5. **UI update** - Climate entity is updated with the verified value (not the requested value)
6. **Warning logged** if boiler clamped the value due to min/max limits

**Reliability improvements**:
- Retry logic handles transient failures and timing issues
- Exponential backoff prevents bus spam
- Write success even if verification fails (assumes write worked, logs warning)
- DRY implementation via `setTemperatureWithVerification()` helper

This provides instant, reliable feedback if the boiler rejects or modifies the setpoint (e.g., user sets 20°C but boiler minimum is 35°C).

Example log output:
```
[I][opentherm.component] Setting DHW temperature to 20.0°C
[I][opentherm.component] DHW setpoint verified: 35.0°C (requested: 20.0°C)
[W][opentherm.component] DHW setpoint was adjusted by boiler from 20.0°C to 35.0°C (min/max limits?)
```

Implementation in [opentherm_component.cpp](components/opentherm/opentherm_component.cpp#L177-L265) `setTemperatureWithVerification()` helper.


IMPORTANT: Whenever you modify, remove, or add anything described in this file, you must update all related sections to ensure full consistency with the changes. No change should exist in isolation—every dependent reference, rule, or description must be aligned accordingly.
