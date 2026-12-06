#pragma once

// OpenTherm physical layer framing, independent of the hardware that moves the bits.
// Used by the RMT driver (opentherm_rmt.cpp) and unit-tested on a host (tests/manchester_unit).
//
// A frame is 34 bits at 1 kbit/s: start bit '1', 32 data bits (MSB first), stop bit '1'.
// Each bit is two 500 us halves (Manchester): '1' = active then idle, '0' = idle then active,
// the same encoding as Ihor Melnyk's OpenTherm Library.

#include <cstddef>
#include <cstdint>

namespace opentherm_phy
{
  constexpr uint32_t HALF_BIT_US = 500;
  constexpr size_t FRAME_BITS = 34;
  constexpr size_t FRAME_HALF_BITS = FRAME_BITS * 2;

  // A run of one line level lasts one or two half-bits. Bounds allow the timing tolerance of
  // real devices; anything outside them is noise.
  constexpr uint32_t RUN_MIN_US = 250;
  constexpr uint32_t RUN_SPLIT_US = 750; // below: one half-bit, from here: two
  constexpr uint32_t RUN_MAX_US = 1250;

  // Longest valid run plus margin: a quiet line for longer than this ends a frame.
  constexpr uint32_t FRAME_END_IDLE_US = 1600;

  // A frame has 35 to 68 level runs, i.e. at least 18 RMT symbols (two runs each). A capture
  // with fewer symbols can't be a frame: it is noise (a spike or a floating input).
  constexpr size_t MIN_FRAME_SYMBOLS = 16;

  enum class DecodeResult
  {
    OK,
    NO_DATA,
    BAD_TIMING,     // a run too short or too long for one or two half-bits
    BAD_LENGTH,     // not 68 half-bits
    BAD_MANCHESTER, // a bit without a mid-bit transition
    BAD_STOP,       // stop bit is not '1'
  };

  inline const char *decode_result_to_string(DecodeResult r)
  {
    switch (r)
    {
    case DecodeResult::OK:
      return "OK";
    case DecodeResult::NO_DATA:
      return "no data";
    case DecodeResult::BAD_TIMING:
      return "bad timing";
    case DecodeResult::BAD_LENGTH:
      return "bad length";
    case DecodeResult::BAD_MANCHESTER:
      return "bad manchester";
    case DecodeResult::BAD_STOP:
      return "bad stop bit";
    }
    return "unknown";
  }

  // Half-bits of a frame: out[i] true = line active during half-bit i.
  inline void encode_frame(uint32_t frame, bool out[FRAME_HALF_BITS])
  {
    for (size_t k = 0; k < FRAME_BITS; k++)
    {
      bool bit = (k == 0 || k == FRAME_BITS - 1) ? true : ((frame >> (32 - k)) & 1u) != 0;
      out[2 * k] = bit;
      out[2 * k + 1] = !bit;
    }
  }

  // Decode the level runs of one received frame.
  //
  // levels/durations_us: consecutive line levels as captured (raw pin level, any polarity) and
  // how long each lasted. A duration of 0 marks the end, as the ESP32 RMT reports it. The capture
  // starts at the first edge, which is the idle-to-active edge of the start bit, so the first
  // run's level is the active level. The trailing idle after the stop bit may be missing (end
  // marker) or merged into one long run; both are handled.
  inline DecodeResult decode_runs(const bool *levels, const uint32_t *durations_us, size_t count, uint32_t &frame)
  {
    frame = 0;
    if (count == 0 || durations_us[0] == 0)
      return DecodeResult::NO_DATA;

    const bool active = levels[0];
    bool half[FRAME_HALF_BITS + 2];
    size_t n = 0;

    // Merge consecutive runs of the same level first (a capture may split one run)
    size_t i = 0;
    while (i < count && durations_us[i] != 0)
    {
      const bool level = levels[i];
      uint32_t duration = 0;
      while (i < count && durations_us[i] != 0 && levels[i] == level)
        duration += durations_us[i++];
      const bool last = (i >= count || durations_us[i] == 0);
      const bool is_active = (level == active);

      size_t halves;
      if (last && !is_active && duration >= RUN_MIN_US)
        halves = 1; // stop bit's idle half, merged with the idle line that ended the capture
      else if (duration < RUN_MIN_US || duration > RUN_MAX_US)
        return DecodeResult::BAD_TIMING;
      else
        halves = duration < RUN_SPLIT_US ? 1 : 2;

      for (size_t h = 0; h < halves; h++)
      {
        if (n >= FRAME_HALF_BITS)
          return DecodeResult::BAD_LENGTH;
        half[n++] = is_active;
      }
    }

    // Trailing idle not captured: the stop bit's second half is implicit
    if (n == FRAME_HALF_BITS - 1 && half[n - 1])
      half[n++] = false;

    if (n != FRAME_HALF_BITS)
      return DecodeResult::BAD_LENGTH;

    for (size_t k = 0; k < FRAME_BITS; k++)
    {
      if (half[2 * k] == half[2 * k + 1])
        return DecodeResult::BAD_MANCHESTER;
    }
    if (!half[2 * (FRAME_BITS - 1)])
      return DecodeResult::BAD_STOP;

    for (size_t k = 1; k <= 32; k++)
      frame = (frame << 1) | (half[2 * k] ? 1u : 0u);
    return DecodeResult::OK;
  }

} // namespace opentherm_phy
