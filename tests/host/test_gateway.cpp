#include "opentherm_component.h"

#include <cstdio>

using namespace esphome;
using namespace esphome::opentherm;

static int failures = 0;

#define CHECK(cond)                                                \
  do                                                               \
  {                                                                \
    if (!(cond))                                                   \
    {                                                              \
      std::printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
      failures++;                                                  \
    }                                                              \
  } while (0)

static unsigned long frame(OpenThermMessageType type, uint8_t id, uint16_t data)
{
  return OpenTherm::buildResponse(type, static_cast<OpenThermMessageID>(id), data);
}

struct Gateway
{
  OpenthermComponent component{30000};
  sensor::Sensor rejected;

  Gateway()
  {
    bus = FakeBus{};
    fake_preferences.clear();
    fake_millis = 10000;
    component.set_rejected_frames_sensor(&rejected);
  }

  void start() { component.setup(); }

  // Relays one thermostat frame; returns the frames sent to the boiler
  std::vector<unsigned long> relay(unsigned long request)
  {
    bus.clear();
    fake_millis += 1000;
    OpenthermComponent::processRequest(request, OpenThermResponseStatus::SUCCESS);
    return bus.to_boiler;
  }

  bool forwards(unsigned long request) { return relay(request) == std::vector<unsigned long>{request}; }

  float rejectedCount()
  {
    component.update();
    return rejected.state;
  }
};

static void normal_traffic_is_never_rejected()
{
  Gateway gw;
  gw.start();
  const std::vector<unsigned long> cycle = {
      frame(READ_DATA, 0, 0x0A00), frame(WRITE_DATA, 1, 0x0500), frame(READ_DATA, 3, 0),
      frame(READ_DATA, 5, 0), frame(READ_DATA, 11, 0xF100), frame(WRITE_DATA, 11, 0xF014),
      frame(WRITE_DATA, 16, 0x1600), frame(WRITE_DATA, 24, 0x15CC), frame(WRITE_DATA, 24, 0x1600),
      frame(READ_DATA, 25, 0), frame(READ_DATA, 26, 0), frame(READ_DATA, 27, 0),
      frame(READ_DATA, 48, 0), frame(READ_DATA, 49, 0), frame(READ_DATA, 56, 0), frame(READ_DATA, 57, 0),
  };

  for (unsigned long request : cycle)
    CHECK(gw.forwards(request) == (request != frame(WRITE_DATA, 11, 0xF014))); // first TSP write held
  for (unsigned long request : cycle)
    CHECK(gw.forwards(request));
  CHECK(gw.rejectedCount() == 0);
}

static void single_corrupt_tsp_write_is_held_and_discarded()
{
  Gateway gw;
  gw.start();
  gw.forwards(frame(WRITE_DATA, 11, 0xF014));
  CHECK(gw.forwards(frame(WRITE_DATA, 11, 0xF014)));

  CHECK(!gw.forwards(frame(WRITE_DATA, 11, 0xF094)));
  CHECK(gw.forwards(frame(WRITE_DATA, 11, 0xF014)));
  CHECK(gw.rejectedCount() == 1);
}

static void repeated_write_is_forwarded_on_confirmation()
{
  Gateway gw;
  gw.start();
  CHECK(!gw.forwards(frame(WRITE_DATA, 11, 0xFAFF)));
  CHECK(gw.forwards(frame(WRITE_DATA, 11, 0xFAFF)));
  CHECK(gw.forwards(frame(WRITE_DATA, 11, 0xFAFF)));
}

static void pending_write_expires()
{
  Gateway gw;
  gw.start();
  CHECK(!gw.forwards(frame(WRITE_DATA, 11, 0xFA94)));
  fake_millis += 31000;
  CHECK(!gw.forwards(frame(WRITE_DATA, 11, 0xFA94)));
  CHECK(gw.forwards(frame(WRITE_DATA, 11, 0xFA94)));
}

static void tset_and_command_are_not_held()
{
  Gateway gw;
  gw.start();
  CHECK(gw.forwards(frame(WRITE_DATA, 1, 0x0500)));
  CHECK(gw.forwards(frame(WRITE_DATA, 1, 0x2800)));
  CHECK(gw.forwards(frame(WRITE_DATA, 4, 0x0100)));
}

static void manufacturer_specific_write_is_held()
{
  Gateway gw;
  gw.start();
  CHECK(!gw.forwards(frame(WRITE_DATA, 200, 0x1234)));
  CHECK(gw.forwards(frame(WRITE_DATA, 200, 0x1234)));
}

static void write_confirmations_one_disables_holding()
{
  Gateway gw;
  gw.component.set_write_confirmations(1);
  gw.start();
  CHECK(gw.forwards(frame(WRITE_DATA, 11, 0xF094)));
}

static void spare_bits_are_rejected()
{
  Gateway gw;
  gw.start();
  CHECK(gw.relay(frame(READ_DATA, 0, 0x0300) ^ 0x81000000).empty());
  CHECK(gw.rejectedCount() == 1);

  Gateway lenient;
  lenient.component.set_check_spare_bits(false);
  lenient.start();
  CHECK(lenient.relay(frame(READ_DATA, 0, 0x0300) ^ 0x81000000).size() == 1);
}

static void mismatched_boiler_response_is_not_relayed()
{
  Gateway gw;
  gw.start();
  bus.boiler = [](unsigned long) { return frame(READ_ACK, 26, 0x3000); };
  gw.relay(frame(READ_DATA, 25, 0));
  CHECK(bus.to_thermostat.empty());
  CHECK(gw.rejectedCount() == 1);

  bus.boiler = [](unsigned long) { return frame(READ_ACK, 25, 0x3000) ^ 0x1; };
  gw.relay(frame(READ_DATA, 25, 0));
  CHECK(bus.to_thermostat.empty());
}

static void error_responses_are_relayed()
{
  Gateway gw;
  gw.start();
  bus.boiler = [](unsigned long) { return frame(UNKNOWN_DATA_ID, 16, 0x1600); };
  gw.relay(frame(WRITE_DATA, 16, 0x1600));
  CHECK(bus.to_thermostat == std::vector<unsigned long>{frame(UNKNOWN_DATA_ID, 16, 0x1600)});

  bus.boiler = [](unsigned long) { return frame(DATA_INVALID, 11, 0x3300); };
  gw.relay(frame(READ_DATA, 11, 0x3300));
  CHECK(bus.to_thermostat.size() == 1);
}

static void tsp_read_ack_with_wrong_index_is_not_relayed()
{
  Gateway gw;
  gw.start();
  bus.boiler = [](unsigned long) { return frame(READ_ACK, 11, 0xFA58); };
  gw.relay(frame(READ_DATA, 11, 0xF100));
  CHECK(bus.to_thermostat.empty());
}

struct TspGateway : Gateway
{
  sensor::Sensor value;
  OpenthermNumber number;

  TspGateway()
  {
    component.add_tsp(0xFA, true, -5, 5, 300000, &value, &number);
    start();
  }
};

static void configured_tsp_rejects_out_of_range_thermostat_writes()
{
  TspGateway gw;
  for (int i = 0; i < 3; i++)
    CHECK(!gw.forwards(frame(WRITE_DATA, 11, 0xFA9C)));
  CHECK(!gw.forwards(frame(WRITE_DATA, 11, 0xFA06)));
  CHECK(!gw.forwards(frame(WRITE_DATA, 11, 0xFA06)));
  CHECK(gw.rejectedCount() == 5);

  CHECK(!gw.forwards(frame(WRITE_DATA, 11, 0xFAFF)));
  CHECK(gw.forwards(frame(WRITE_DATA, 11, 0xFAFF)));
  CHECK(!gw.forwards(frame(WRITE_DATA, 11, 0xEE14))); // unconfigured index: confirmation only
  CHECK(gw.forwards(frame(WRITE_DATA, 11, 0xEE14)));
}

static void tsp_is_polled_and_out_of_range_shows_unknown_number()
{
  TspGateway gw;
  bus.tsp[0xFA] = 0xFF;
  gw.component.update();
  fake_millis += 5000; // thermostat silent: queued read goes out
  gw.component.loop();
  CHECK(bus.to_boiler == std::vector<unsigned long>{frame(READ_DATA, 11, 0xFA00)});
  gw.component.update();
  CHECK(gw.value.state == -1);
  CHECK(gw.number.state == -1);

  bus.tsp[0xFA] = 0x9C;
  fake_millis += 300000;
  gw.component.update();
  fake_millis += 5000;
  gw.component.loop();
  gw.component.update();
  CHECK(gw.value.state == -100);
  CHECK(std::isnan(gw.number.state));
}

static void number_writes_with_read_back_and_refuses_out_of_range()
{
  TspGateway gw;
  bus.clear();
  gw.number.set(-1);
  CHECK(bus.to_boiler == (std::vector<unsigned long>{frame(WRITE_DATA, 11, 0xFAFF), frame(READ_DATA, 11, 0xFA00)}));
  CHECK(gw.number.state == -1);
  CHECK(gw.value.state == -1);

  bus.clear();
  gw.number.set(6);
  CHECK(bus.to_boiler.empty());
}

struct ClimateGateway : Gateway
{
  OpenthermClimate heating;

  explicit ClimateGateway(climate::ClimateMode mode)
  {
    heating.set_climate_type(ClimateType::HEATING_WATER);
    component.register_climate(&heating);
    component.set_block_ch_when_off(true);
    start();
    heating.setup();
    heating.mode = mode;
  }
};

static void ch_off_clears_ch_enable_in_status()
{
  ClimateGateway gw(climate::CLIMATE_MODE_OFF);
  auto sent = gw.relay(frame(READ_DATA, 0, 0x0300));
  CHECK(sent == std::vector<unsigned long>{frame(READ_DATA, 0, 0x0200)});
  CHECK(!OpenTherm::parity(sent.at(0)));

  CHECK(gw.forwards(frame(WRITE_DATA, 1, 0x0500))); // only Status is touched
  CHECK(gw.forwards(frame(WRITE_DATA, 0, 0x0300))); // a WRITE Status is not turned into a READ
}

static void ch_off_does_not_launder_corrupted_status()
{
  ClimateGateway gw(climate::CLIMATE_MODE_OFF);
  CHECK(gw.relay(frame(READ_DATA, 0, 0x0300) ^ 0x81000000).empty());
}

static void status_relayed_before_climate_setup_is_unchanged()
{
  Gateway gw;
  OpenthermClimate heating;
  heating.set_climate_type(ClimateType::HEATING_WATER);
  gw.component.register_climate(&heating);
  gw.component.set_block_ch_when_off(true);
  gw.start();
  CHECK(gw.forwards(frame(READ_DATA, 0, 0x0300)));
}

static void ch_off_without_opt_in_forwards_status_unchanged()
{
  ClimateGateway gw(climate::CLIMATE_MODE_OFF);
  gw.component.set_block_ch_when_off(false);
  CHECK(gw.forwards(frame(READ_DATA, 0, 0x0300)));
}

static void ch_heat_forwards_status_unchanged()
{
  ClimateGateway gw(climate::CLIMATE_MODE_HEAT);
  CHECK(gw.forwards(frame(READ_DATA, 0, 0x0300)));
}

static climate::ClimateMode boot_heating_climate(bool persist = true)
{
  OpenthermClimate heating;
  heating.set_climate_type(ClimateType::HEATING_WATER);
  heating.set_persist_mode(persist);
  heating.setup();
  return heating.mode;
}

static void set_heating_mode(climate::ClimateMode mode, bool persist = true)
{
  OpenthermClimate heating;
  heating.set_climate_type(ClimateType::HEATING_WATER);
  heating.set_persist_mode(persist);
  heating.setup();
  climate::ClimateCall call;
  call.mode = mode;
  heating.control(call);
}

static void climate_off_is_not_persisted_without_opt_in()
{
  fake_preferences.clear();
  set_heating_mode(climate::CLIMATE_MODE_OFF, false);
  CHECK(fake_preferences.empty());
  CHECK(boot_heating_climate() == climate::CLIMATE_MODE_HEAT);
}

static void climate_off_survives_reboot()
{
  fake_preferences.clear();
  CHECK(boot_heating_climate() == climate::CLIMATE_MODE_HEAT);

  set_heating_mode(climate::CLIMATE_MODE_OFF);
  CHECK(boot_heating_climate() == climate::CLIMATE_MODE_OFF);
  set_heating_mode(climate::CLIMATE_MODE_HEAT);
  CHECK(boot_heating_climate() == climate::CLIMATE_MODE_HEAT);
  fake_preferences.clear();
}

// ---- CH setpoint limit and manual flow setpoint ----

struct TestNumber : number::Number
{
  explicit TestNumber(float value) { state = value; }

protected:
  void control(float value) override { state = value; }
};

struct ManualGateway : Gateway
{
  switch_::Switch manual_switch;
  TestNumber manual_setpoint{35.0f};

  ManualGateway()
  {
    component.set_manual_switch(&manual_switch);
    component.set_manual_number(&manual_setpoint);
    start();
  }
};

static void limit_lowers_tset_above_limit_only()
{
  Gateway gw;
  gw.component.set_ch_limit_default(40.0f);
  gw.start();
  CHECK(gw.relay(frame(WRITE_DATA, 1, 0x3700)) == std::vector<unsigned long>{frame(WRITE_DATA, 1, 0x2800)});
  CHECK(gw.forwards(frame(WRITE_DATA, 1, 0x1E00))); // 30 °C passes
  CHECK(gw.forwards(frame(WRITE_DATA, 1, 0x0000))); // heating off passes
  CHECK(gw.forwards(frame(WRITE_DATA, 16, 0x3C00))); // other setpoints are not limited
}

static void limit_number_overrides_default()
{
  Gateway gw;
  TestNumber limit{35.0f};
  gw.component.set_ch_limit_default(50.0f);
  gw.component.set_ch_limit_number(&limit);
  gw.start();
  CHECK(gw.relay(frame(WRITE_DATA, 1, 0x2D00)) == std::vector<unsigned long>{frame(WRITE_DATA, 1, 0x2300)});
}

static void limited_max_tset_is_confirmed_first_then_lowered()
{
  Gateway gw;
  gw.component.set_ch_limit_default(45.0f);
  gw.start();
  // MaxTSet is a protected write: held until repeated, validated on the thermostat's own value
  CHECK(gw.relay(frame(WRITE_DATA, 57, 0x5000)).empty());
  CHECK(gw.relay(frame(WRITE_DATA, 57, 0x5000)) == std::vector<unsigned long>{frame(WRITE_DATA, 57, 0x2D00)});
}

static void corrupted_tset_is_rejected_before_limiting()
{
  Gateway gw;
  gw.component.set_ch_limit_default(40.0f);
  gw.start();
  // Spare bits set: rejected, never rewritten into a frame with fresh (valid) parity
  CHECK(gw.relay(frame(WRITE_DATA, 1, 0x3700) ^ 0x81000000).empty());
}

static void manual_replaces_tset_and_forces_ch_enable()
{
  ManualGateway gw;
  gw.manual_switch.turn_on();
  CHECK(gw.relay(frame(WRITE_DATA, 1, 0x0A00)) == std::vector<unsigned long>{frame(WRITE_DATA, 1, 0x2300)});

  // Thermostat asks DHW only; the boiler gets CH enable, the thermostat sees its own flags back
  CHECK(gw.relay(frame(READ_DATA, 0, 0x0200)) == std::vector<unsigned long>{frame(READ_DATA, 0, 0x0300)});
  CHECK(bus.to_thermostat == std::vector<unsigned long>{frame(READ_ACK, 0, 0x0200)});
}

static void manual_is_capped_by_limit()
{
  ManualGateway gw;
  gw.component.set_ch_limit_default(30.0f);
  gw.manual_switch.turn_on();
  CHECK(gw.relay(frame(WRITE_DATA, 1, 0x0A00)) == std::vector<unsigned long>{frame(WRITE_DATA, 1, 0x1E00)});
}

static void manual_off_leaves_thermostat_in_control()
{
  ManualGateway gw;
  CHECK(gw.forwards(frame(WRITE_DATA, 1, 0x0A00)));
  CHECK(gw.forwards(frame(READ_DATA, 0, 0x0200)));
}

static void manual_wins_over_block_ch_when_off()
{
  ClimateGateway gw(climate::CLIMATE_MODE_OFF);
  switch_::Switch manual_switch;
  TestNumber manual_setpoint{35.0f};
  gw.component.set_manual_switch(&manual_switch);
  gw.component.set_manual_number(&manual_setpoint);

  manual_switch.turn_on();
  CHECK(gw.relay(frame(READ_DATA, 0, 0x0200)) == std::vector<unsigned long>{frame(READ_DATA, 0, 0x0300)});

  manual_switch.turn_off(); // climate Off blocks CH again
  CHECK(gw.relay(frame(READ_DATA, 0, 0x0300)) == std::vector<unsigned long>{frame(READ_DATA, 0, 0x0200)});
}

static void silent_boiler_counts_missed_not_rejected()
{
  Gateway gw;
  sensor::Sensor missed;
  gw.component.set_missed_responses_sensor(&missed);
  gw.start();
  bus.boiler = [](unsigned long) { return 0ul; };
  gw.relay(frame(READ_DATA, 25, 0));
  CHECK(bus.to_thermostat.empty());
  CHECK(gw.rejectedCount() == 0);
  CHECK(missed.state == 1);
}

// ---- Appliance silence: counters and resend ----

struct SilenceGateway : Gateway
{
  sensor::Sensor missed, silent;
  bool boiler_quiet = false;

  explicit SilenceGateway(bool resend)
  {
    component.set_missed_responses_sensor(&missed);
    component.set_silent_responses_sensor(&silent);
    component.set_resend_after_silence(resend);
    start();
    bus.boiler = [this](unsigned long request) -> unsigned long {
      if (boiler_quiet)
        return 0;
      uint8_t type = (request >> 28) & 0x7;
      OpenThermMessageType ack = type == WRITE_DATA ? WRITE_ACK : READ_ACK;
      return frame(ack, (request >> 16) & 0xFF, request & 0xFFFF);
    };
  }

  // Runs loop() once; returns what the gateway sent to the boiler on its own
  std::vector<unsigned long> loopOnce()
  {
    bus.clear();
    component.loop();
    return bus.to_boiler;
  }
};

static void silence_and_unreadable_answers_are_counted_apart()
{
  SilenceGateway gw(false);
  gw.boiler_quiet = true;
  gw.relay(frame(READ_DATA, 25, 0));
  bus.zero_status = INVALID; // an answer arrived but could not be read
  gw.relay(frame(READ_DATA, 25, 0));
  gw.component.update();
  CHECK(gw.missed.state == 2);
  CHECK(gw.silent.state == 1);
  CHECK(bus.to_thermostat.empty());
}

static void resend_after_silence_sends_last_setpoints_once_answering_again()
{
  SilenceGateway gw(true);
  const unsigned long tset = frame(WRITE_DATA, 1, 0x0A00), trset = frame(WRITE_DATA, 16, 0x1400),
                      tr = frame(WRITE_DATA, 24, 0x1499);
  CHECK(gw.forwards(tset));
  CHECK(gw.forwards(trset));
  CHECK(gw.forwards(tr));

  gw.boiler_quiet = true;
  gw.relay(frame(READ_DATA, 25, 0));
  CHECK(gw.loopOnce().empty()); // nothing to resend while silent

  gw.boiler_quiet = false;
  gw.relay(frame(READ_DATA, 25, 0)); // answering again
  // One own request per thermostat cycle
  CHECK(gw.loopOnce() == std::vector<unsigned long>{tset});
  CHECK(gw.loopOnce().empty());
  gw.relay(frame(READ_DATA, 25, 0));
  CHECK(gw.loopOnce() == std::vector<unsigned long>{trset});
  gw.relay(frame(READ_DATA, 25, 0));
  CHECK(gw.loopOnce() == std::vector<unsigned long>{tr});
  gw.relay(frame(READ_DATA, 25, 0));
  CHECK(gw.loopOnce().empty());
}

static void resend_skips_values_the_thermostat_already_refreshed()
{
  SilenceGateway gw(true);
  const unsigned long trset = frame(WRITE_DATA, 16, 0x1400), tr = frame(WRITE_DATA, 24, 0x1499);
  gw.relay(trset);
  gw.relay(tr);
  gw.boiler_quiet = true;
  gw.relay(frame(READ_DATA, 0, 0x0200));
  gw.boiler_quiet = false;
  gw.relay(frame(READ_DATA, 0, 0x0200));
  const unsigned long tr_new = frame(WRITE_DATA, 24, 0x14A0);
  CHECK(gw.forwards(tr_new)); // thermostat writes Tr itself before the resend
  CHECK(gw.loopOnce() == std::vector<unsigned long>{trset});
  gw.relay(frame(READ_DATA, 25, 0));
  CHECK(gw.loopOnce().empty());
}

static void resend_is_off_by_default()
{
  SilenceGateway gw(false);
  gw.relay(frame(WRITE_DATA, 16, 0x1400));
  gw.boiler_quiet = true;
  gw.relay(frame(READ_DATA, 25, 0));
  gw.boiler_quiet = false;
  gw.relay(frame(READ_DATA, 25, 0));
  CHECK(gw.loopOnce().empty());
}

static void resend_uses_the_frame_actually_sent()
{
  SilenceGateway gw(true);
  switch_::Switch manual_switch;
  TestNumber manual_setpoint{27.0f};
  gw.component.set_manual_switch(&manual_switch);
  gw.component.set_manual_number(&manual_setpoint);
  manual_switch.turn_on();
  CHECK(gw.relay(frame(WRITE_DATA, 1, 0x0A00)) == std::vector<unsigned long>{frame(WRITE_DATA, 1, 0x1B00)});
  gw.boiler_quiet = true;
  gw.relay(frame(READ_DATA, 25, 0));
  gw.boiler_quiet = false;
  gw.relay(frame(READ_DATA, 25, 0));
  CHECK(gw.loopOnce() == std::vector<unsigned long>{frame(WRITE_DATA, 1, 0x1B00)});
}

static void resend_gives_up_after_repeated_failures()
{
  SilenceGateway gw(true);
  gw.relay(frame(WRITE_DATA, 16, 0x1400));
  gw.boiler_quiet = true;
  gw.relay(frame(READ_DATA, 25, 0));
  gw.boiler_quiet = false;
  gw.relay(frame(READ_DATA, 25, 0));
  bus.boiler = [](unsigned long) { return 0ul; }; // resends get no answer
  bus.zero_status = INVALID;
  for (int i = 0; i < 6; i++)
  {
    gw.relay(frame(READ_DATA, 25, 0));
    CHECK(gw.loopOnce().size() == 1);
  }
  gw.relay(frame(READ_DATA, 25, 0));
  CHECK(gw.loopOnce().empty());
}

static void recovering_write_is_not_resent()
{
  SilenceGateway gw(true);
  const unsigned long tset = frame(WRITE_DATA, 1, 0x1B00), trset = frame(WRITE_DATA, 16, 0x1400),
                      tr = frame(WRITE_DATA, 24, 0x1499);
  gw.relay(trset);
  gw.relay(tr);
  gw.boiler_quiet = true;
  gw.relay(tset); // silence on the TSet write itself
  gw.boiler_quiet = false;
  CHECK(gw.forwards(tset)); // the thermostat's retry is the first answer again
  CHECK(gw.loopOnce() == std::vector<unsigned long>{trset});
  gw.relay(frame(READ_DATA, 25, 0));
  CHECK(gw.loopOnce() == std::vector<unsigned long>{tr});
  gw.relay(frame(READ_DATA, 25, 0));
  CHECK(gw.loopOnce().empty()); // TSet was refreshed by the thermostat, not resent
}

static void own_request_keeps_100ms_after_previous_conversation()
{
  SilenceGateway gw(true);
  gw.relay(frame(WRITE_DATA, 16, 0x1400));
  gw.boiler_quiet = true;
  gw.relay(frame(READ_DATA, 25, 0));
  gw.boiler_quiet = false;
  gw.relay(frame(READ_DATA, 25, 0));
  const unsigned long conversation_end = fake_millis; // the stub answers instantly
  gw.loopOnce();
  CHECK(bus.to_boiler.size() == 1);
  CHECK(bus.to_boiler_ms.size() == 1 && bus.to_boiler_ms[0] - conversation_end >= 100);
}

static void relayed_frame_waits_after_own_request()
{
  SilenceGateway gw(true);
  gw.relay(frame(WRITE_DATA, 16, 0x1400));
  gw.boiler_quiet = true;
  gw.relay(frame(READ_DATA, 25, 0));
  gw.boiler_quiet = false;
  gw.relay(frame(READ_DATA, 25, 0));
  gw.loopOnce(); // own resend
  const unsigned long own_end = fake_millis;
  // A thermostat frame that arrived during the own request is relayed right away, but not before 100 ms
  bus.clear();
  OpenthermComponent::processRequest(frame(READ_DATA, 25, 0), OpenThermResponseStatus::SUCCESS);
  CHECK(bus.to_boiler_ms.size() == 1 && bus.to_boiler_ms[0] - own_end >= 100);
}

int main()
{
  normal_traffic_is_never_rejected();
  single_corrupt_tsp_write_is_held_and_discarded();
  repeated_write_is_forwarded_on_confirmation();
  pending_write_expires();
  tset_and_command_are_not_held();
  manufacturer_specific_write_is_held();
  write_confirmations_one_disables_holding();
  spare_bits_are_rejected();
  mismatched_boiler_response_is_not_relayed();
  error_responses_are_relayed();
  tsp_read_ack_with_wrong_index_is_not_relayed();
  configured_tsp_rejects_out_of_range_thermostat_writes();
  tsp_is_polled_and_out_of_range_shows_unknown_number();
  number_writes_with_read_back_and_refuses_out_of_range();
  ch_off_clears_ch_enable_in_status();
  ch_off_does_not_launder_corrupted_status();
  ch_heat_forwards_status_unchanged();
  ch_off_without_opt_in_forwards_status_unchanged();
  status_relayed_before_climate_setup_is_unchanged();
  climate_off_survives_reboot();
  climate_off_is_not_persisted_without_opt_in();
  limit_lowers_tset_above_limit_only();
  limit_number_overrides_default();
  limited_max_tset_is_confirmed_first_then_lowered();
  corrupted_tset_is_rejected_before_limiting();
  manual_replaces_tset_and_forces_ch_enable();
  manual_is_capped_by_limit();
  manual_off_leaves_thermostat_in_control();
  manual_wins_over_block_ch_when_off();
  silent_boiler_counts_missed_not_rejected();
  silence_and_unreadable_answers_are_counted_apart();
  resend_after_silence_sends_last_setpoints_once_answering_again();
  resend_skips_values_the_thermostat_already_refreshed();
  resend_is_off_by_default();
  resend_uses_the_frame_actually_sent();
  resend_gives_up_after_repeated_failures();
  recovering_write_is_not_resent();
  own_request_keeps_100ms_after_previous_conversation();
  relayed_frame_waits_after_own_request();

  std::printf(failures ? "%d check(s) failed\n" : "all host tests passed\n", failures);
  return failures ? 1 : 0;
}
