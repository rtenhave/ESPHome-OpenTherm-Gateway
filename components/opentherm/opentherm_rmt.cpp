// ESPHome-OpenTherm-Gateway: OpenTherm physical layer on the ESP32 RMT peripheral.
//
// Replaces the bit-banged begin/sendRequest/sendResponse/process of the vendored OpenTherm Library
// when the component is built with `driver: rmt` (OPENTHERM_USE_RMT). The RMT hardware sends and
// times every half-bit itself, so WiFi, Thread, flash writes and other interrupts can't disturb
// the signal, also on single-core chips (ESP32-C6, H2). Needs ESP-IDF 5 (new RMT driver); works
// with both the ESP-IDF and the Arduino framework.
//
// Each OpenTherm instance uses one RMT TX channel (out pin) and one RX channel (in pin). The
// gateway needs two instances: 2 TX + 2 RX, which is exactly what an ESP32-C6 has.
//
// Line levels, as in the bit-banged library: the out pin is LOW when the line is active and HIGH
// when idle (TX channel output inverted, so RMT level 1 = active); the in pin is HIGH when the
// line is active. The decoder takes the active level from the first captured edge, so it does
// not depend on the input polarity.

#if !__has_include("OpenTherm.h")
#include "opentherm_lib.h"

#ifdef OPENTHERM_USE_RMT

#include <cstdio>
#include <cstring>
#include <driver/rmt_encoder.h>
#include <driver/rmt_rx.h>
#include <driver/rmt_tx.h>
#include <esp_clk_tree.h>
#include <soc/soc_caps.h>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "opentherm_manchester.h"

static const char *const TAG = "opentherm.rmt";

namespace
{
  constexpr uint32_t RMT_RESOLUTION_HZ = 1000000; // 1 tick = 1 us
  constexpr uint32_t RESPONSE_TIMEOUT_MS = 1000;  // as the bit-banged library
  constexpr uint32_t TX_TIMEOUT_MS = 100;         // a frame takes 34 ms
  constexpr uint32_t GLITCH_FILTER_NS = 3000;     // pulses shorter than this are ignored

  bool IRAM_ATTR on_receive_done(rmt_channel_handle_t, const rmt_rx_done_event_data_t *event, void *arg)
  {
    static_cast<OpenTherm *>(arg)->rmtReceiveDone(event->num_symbols);
    return false; // no higher-priority task woken
  }
} // namespace

void IRAM_ATTR OpenTherm::rmtReceiveDone(size_t numSymbols)
{
  // A capture too short for a frame is a spike. Listen again right here, in the interrupt: waiting
  // for loop() would miss the start of a frame that follows the spike within milliseconds.
  if (numSymbols < opentherm_phy::MIN_FRAME_SYMBOLS)
  {
    rmt_receive_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.signal_range_min_ns = rxFilterNs;
    cfg.signal_range_max_ns = opentherm_phy::FRAME_END_IDLE_US * 1000u;
    if (rmt_receive(rmtRx, rxSymbols, sizeof(rxSymbols), &cfg) == ESP_OK) // allowed in ISR context
    {
      noiseCount = noiseCount + 1;
      return;
    }
  }
  rxCount = numSymbols;
  rxDone = true;
}

bool OpenTherm::rmtSetup()
{
  esp_err_t err;

  rmt_tx_channel_config_t tx;
  memset(&tx, 0, sizeof(tx));
  tx.gpio_num = static_cast<gpio_num_t>(outPin);
  tx.clk_src = RMT_CLK_SRC_DEFAULT;
  tx.resolution_hz = RMT_RESOLUTION_HZ;
  tx.mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL; // 48 or 64, a frame needs 35
  tx.trans_queue_depth = 1;
  tx.flags.invert_out = 1; // level 1 = active = pin LOW; idle (level 0) = pin HIGH, also before the first frame
  err = rmt_new_tx_channel(&tx, &rmtTx);
  if (err != ESP_OK)
  {
    ESP_LOGE(TAG, "rmt_new_tx_channel(GPIO%d) failed: %s%s", outPin, esp_err_to_name(err),
             err == ESP_ERR_NOT_FOUND ? " (no free RMT TX channel: other components using RMT?)" : "");
    return false;
  }

  rmt_copy_encoder_config_t enc;
  memset(&enc, 0, sizeof(enc));
  err = rmt_new_copy_encoder(&enc, &rmtEncoder);
  if (err != ESP_OK)
  {
    ESP_LOGE(TAG, "rmt_new_copy_encoder failed: %s", esp_err_to_name(err));
    return false;
  }
  err = rmt_enable(rmtTx);
  if (err != ESP_OK)
  {
    ESP_LOGE(TAG, "rmt_enable(TX GPIO%d) failed: %s", outPin, esp_err_to_name(err));
    return false;
  }

  rmt_rx_channel_config_t rx;
  memset(&rx, 0, sizeof(rx));
  rx.gpio_num = static_cast<gpio_num_t>(inPin);
  rx.clk_src = RMT_CLK_SRC_DEFAULT;
  rx.resolution_hz = RMT_RESOLUTION_HZ;
  rx.mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL; // a frame is at most 35 symbols
  err = rmt_new_rx_channel(&rx, &rmtRx);
  if (err != ESP_OK)
  {
    ESP_LOGE(TAG, "rmt_new_rx_channel(GPIO%d) failed: %s%s", inPin, esp_err_to_name(err),
             err == ESP_ERR_NOT_FOUND ? " (no free RMT RX channel: other components using RMT?)" : "");
    return false;
  }

  rmt_rx_event_callbacks_t cbs;
  memset(&cbs, 0, sizeof(cbs));
  cbs.on_recv_done = on_receive_done;
  err = rmt_rx_register_event_callbacks(rmtRx, &cbs, this);
  if (err != ESP_OK)
  {
    ESP_LOGE(TAG, "rmt_rx_register_event_callbacks failed: %s", esp_err_to_name(err));
    return false;
  }
  err = rmt_enable(rmtRx);
  if (err != ESP_OK)
  {
    ESP_LOGE(TAG, "rmt_enable(RX GPIO%d) failed: %s", inPin, esp_err_to_name(err));
    return false;
  }

  // The glitch filter counts in RMT source clock cycles (8 bits)
  uint32_t src_hz = 80000000;
  esp_clk_tree_src_get_freq_hz((soc_module_clk_t) RMT_CLK_SRC_DEFAULT, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED, &src_hz);
  uint32_t max_filter_ns = UINT8_MAX * 1000u / (src_hz / 1000000u);
  rxFilterNs = GLITCH_FILTER_NS < max_filter_ns ? GLITCH_FILTER_NS : max_filter_ns;

  ESP_LOGCONFIG(TAG, "OpenTherm %s on RMT: out GPIO%d, in GPIO%d", isSlave ? "slave (thermostat side)" : "master (boiler side)",
                outPin, inPin);
  return true;
}

bool OpenTherm::rmtArm()
{
  rmt_receive_config_t cfg;
  memset(&cfg, 0, sizeof(cfg));
  cfg.signal_range_min_ns = rxFilterNs;
  cfg.signal_range_max_ns = opentherm_phy::FRAME_END_IDLE_US * 1000u; // quiet line ends the frame
  rxDone = false;
  rxCount = 0;
  esp_err_t err = rmt_receive(rmtRx, rxSymbols, sizeof(rxSymbols), &cfg);
  if (err != ESP_OK)
  {
    ESP_LOGW(TAG, "rmt_receive(GPIO%d) failed: %s", inPin, esp_err_to_name(err));
    return false;
  }
  rxArmed = true;
  return true;
}

void OpenTherm::rmtAbortReceive()
{
  // Disabling the channel cancels a pending receive
  rmt_disable(rmtRx);
  rmt_enable(rmtRx);
  rxArmed = false;
  rxDone = false;
}

bool OpenTherm::rmtTransmit(unsigned long frame)
{
  bool half[opentherm_phy::FRAME_HALF_BITS];
  opentherm_phy::encode_frame(static_cast<uint32_t>(frame), half);

  rmt_symbol_word_t symbols[opentherm_phy::FRAME_BITS];
  for (size_t k = 0; k < opentherm_phy::FRAME_BITS; k++)
  {
    symbols[k].level0 = half[2 * k] ? 1 : 0;
    symbols[k].duration0 = opentherm_phy::HALF_BIT_US;
    symbols[k].level1 = half[2 * k + 1] ? 1 : 0;
    symbols[k].duration1 = opentherm_phy::HALF_BIT_US;
  }

  rmt_transmit_config_t cfg;
  memset(&cfg, 0, sizeof(cfg));
  cfg.loop_count = 0;
  cfg.flags.eot_level = 0; // idle after the frame
  esp_err_t err = rmt_transmit(rmtTx, rmtEncoder, symbols, sizeof(symbols), &cfg);
  if (err == ESP_OK)
    err = rmt_tx_wait_all_done(rmtTx, TX_TIMEOUT_MS);
  if (err != ESP_OK)
  {
    ESP_LOGW(TAG, "Transmit on GPIO%d failed: %s", outPin, esp_err_to_name(err));
    return false;
  }
  return true;
}

unsigned long OpenTherm::rmtTakeFrame(bool &decoded, bool &noise)
{
  const auto *sym = reinterpret_cast<const rmt_symbol_word_t *>(rxSymbols);
  size_t count = rxCount;
  if (count > RMT_RX_SYMBOLS)
    count = RMT_RX_SYMBOLS;
  rxDone = false;
  rxArmed = false;
  decoded = false;

  noise = count < opentherm_phy::MIN_FRAME_SYMBOLS;
  if (noise)
  {
    noiseCount++;
    return 0;
  }

  bool levels[RMT_RX_SYMBOLS * 2];
  uint32_t durations[RMT_RX_SYMBOLS * 2];
  size_t n = 0;
  for (size_t i = 0; i < count; i++)
  {
    levels[n] = sym[i].level0;
    durations[n++] = sym[i].duration0;
    levels[n] = sym[i].level1;
    durations[n++] = sym[i].duration1;
  }

  uint32_t frame = 0;
  opentherm_phy::DecodeResult r = opentherm_phy::decode_runs(levels, durations, n, frame);
  decoded = (r == opentherm_phy::DecodeResult::OK);
  if (!decoded)
  {
    // Show what was measured: +us = active level, -us = idle level, up to the end marker
    char buf[420];
    size_t len = 0;
    for (size_t i = 0; i < n && durations[i] != 0 && len < sizeof(buf) - 8; i++)
      len += snprintf(buf + len, sizeof(buf) - len, " %c%u", levels[i] == levels[0] ? '+' : '-',
                      static_cast<unsigned>(durations[i]));
    buf[len] = 0;
    ESP_LOGD(TAG, "Undecodable frame on GPIO%d (%s, %u symbols):%s", inPin, opentherm_phy::decode_result_to_string(r),
             static_cast<unsigned>(count), buf);
  }
  return decoded ? frame : 0;
}

void OpenTherm::rmtReportNoise()
{
  const uint32_t now = esphome::millis();
  if (now - noiseReportMs < 10000)
    return;
  if (noiseCount > 0)
    ESP_LOGW(TAG, "Noise on GPIO%d: %u short pulses in the last %u s (floating input or interference?)", inPin,
             static_cast<unsigned>(noiseCount), static_cast<unsigned>((now - noiseReportMs) / 1000));
  noiseCount = 0;
  noiseReportMs = now;
}

// ---- Public API, same behaviour as the bit-banged library ----

void OpenTherm::begin(void (*handleInterruptCallback)(void), void (*processResponseCallback)(unsigned long, OpenThermResponseStatus))
{
  this->handleInterruptCallback = handleInterruptCallback; // unused: RMT has its own interrupt
  this->processResponseCallback = processResponseCallback;
  rmtOk = rmtSetup();
  if (!rmtOk)
  {
    status = OpenThermStatus::NOT_INITIALIZED;
    return;
  }
  status = OpenThermStatus::READY;
  if (isSlave)
    rmtArm(); // always listening for the thermostat
}

void OpenTherm::begin(void (*handleInterruptCallback)(void))
{
  begin(handleInterruptCallback, NULL);
}

bool OpenTherm::isReady()
{
  // A frame is captured by the hardware whenever it arrives; only an unprocessed one counts as busy
  return rmtOk && !rxDone;
}

void OpenTherm::handleInterrupt()
{
  // Not used with RMT
}

unsigned long OpenTherm::sendRequest(unsigned long request)
{
  response = 0;
  responseStatus = OpenThermResponseStatus::NONE;
  if (!rmtOk)
    return 0;

  if (rxArmed)
    rmtAbortReceive();
  if (!rmtTransmit(request))
  {
    responseStatus = OpenThermResponseStatus::INVALID;
    return 0;
  }

  // Listen only after the request is out, so our own transmission is never captured
  if (!rmtArm())
  {
    responseStatus = OpenThermResponseStatus::INVALID;
    return 0;
  }

  const uint32_t start = esphome::millis();
  bool decoded = false;
  unsigned long frame = 0;
  for (;;)
  {
    while (!rxDone && esphome::millis() - start < RESPONSE_TIMEOUT_MS)
      esphome::delay(1);
    if (!rxDone)
    {
      rmtAbortReceive();
      rmtReportNoise();
      responseStatus = OpenThermResponseStatus::TIMEOUT;
      return 0;
    }
    bool noise;
    frame = rmtTakeFrame(decoded, noise);
    if (!noise)
      break;
    if (!rmtArm()) // a spike is not the answer: keep listening until the timeout
    {
      responseStatus = OpenThermResponseStatus::TIMEOUT;
      return 0;
    }
  }
  rmtReportNoise();
  response = frame;
  responseStatus = (decoded && isValidResponse(frame)) ? OpenThermResponseStatus::SUCCESS : OpenThermResponseStatus::INVALID;
  return frame;
}

bool OpenTherm::sendResponse(unsigned long request)
{
  if (!rmtOk)
    return false;
  // The receiver is idle here: process() re-arms it after the request callback returns
  return rmtTransmit(request);
}

unsigned long OpenTherm::getLastResponse()
{
  return response;
}

OpenThermResponseStatus OpenTherm::getLastResponseStatus()
{
  return responseStatus;
}

void OpenTherm::process()
{
  if (!rmtOk || !isSlave)
    return;

  if (rxDone)
  {
    bool decoded, noise;
    unsigned long frame = rmtTakeFrame(decoded, noise);
    if (!noise) // a spike is not a thermostat frame: only counted for the noise report
    {
      response = frame;
      responseStatus = (decoded && isValidRequest(frame)) ? OpenThermResponseStatus::SUCCESS : OpenThermResponseStatus::INVALID;
      if (processResponseCallback != NULL)
        processResponseCallback(response, responseStatus); // may call sendResponse()
    }
  }

  if (!rxArmed)
    rmtArm();
  rmtReportNoise();
}

void OpenTherm::end()
{
  if (rmtRx != nullptr)
  {
    rmt_disable(rmtRx);
    rmt_del_channel(rmtRx);
    rmtRx = nullptr;
  }
  if (rmtTx != nullptr)
  {
    rmt_disable(rmtTx);
    rmt_del_channel(rmtTx);
    rmtTx = nullptr;
  }
  if (rmtEncoder != nullptr)
  {
    rmt_del_encoder(rmtEncoder);
    rmtEncoder = nullptr;
  }
  rmtOk = false;
}

#endif // OPENTHERM_USE_RMT
#endif // !__has_include("OpenTherm.h")
