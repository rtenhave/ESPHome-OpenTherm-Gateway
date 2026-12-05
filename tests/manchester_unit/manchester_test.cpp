// Host unit test for components/opentherm/opentherm_manchester.h
// Build: g++ -std=c++17 -Wall -Wextra -I components/opentherm tests/manchester_unit/manchester_test.cpp -o t && ./t
#include "opentherm_manchester.h"
#include <cstdio>
#include <random>
#include <vector>

using namespace opentherm_phy;

static int failures = 0;
#define CHECK(cond)                                                \
  do                                                               \
  {                                                                \
    if (!(cond))                                                   \
    {                                                              \
      std::printf("FAIL line %d: %s\n", __LINE__, #cond);          \
      failures++;                                                  \
    }                                                              \
  } while (0)

enum class Tail
{
  END_MARKER, // trailing idle not captured (RMT end marker)
  LONG_IDLE,  // trailing idle captured as one long run
  SHORT_IDLE, // trailing idle captured as one half-bit
};

struct Capture
{
  std::vector<bool> levels;
  std::vector<uint32_t> durations;
};

// What the RMT receiver records for a frame: raw pin levels (active_level = level when the
// line is active), one entry per run, ended by a 0 duration.
static Capture capture(uint32_t frame, bool active_level, Tail tail, std::mt19937 *rng = nullptr, int jitter_us = 0)
{
  bool half[FRAME_HALF_BITS];
  encode_frame(frame, half);
  Capture c;
  size_t i = 0;
  while (i < FRAME_HALF_BITS)
  {
    bool a = half[i];
    uint32_t d = 0;
    while (i < FRAME_HALF_BITS && half[i] == a)
    {
      d += HALF_BIT_US;
      i++;
    }
    if (rng && jitter_us)
      d += std::uniform_int_distribution<int>(-jitter_us, jitter_us)(*rng);
    bool last = (i == FRAME_HALF_BITS);
    if (last)
    {
      // final run is the stop bit's idle half
      if (tail == Tail::END_MARKER)
        break;
      if (tail == Tail::LONG_IDLE)
        d = FRAME_END_IDLE_US;
    }
    c.levels.push_back(a ? active_level : !active_level);
    c.durations.push_back(d);
  }
  c.levels.push_back(false);
  c.durations.push_back(0); // end marker
  return c;
}

static DecodeResult decode(const Capture &c, uint32_t &frame)
{
  bool levels[256];
  for (size_t i = 0; i < c.levels.size(); i++)
    levels[i] = c.levels[i];
  return decode_runs(levels, c.durations.data(), c.durations.size(), frame);
}

int main()
{
  uint32_t out = 0;

  // 1. Encoding matches the bit-banged library: '1' = active, idle
  bool half[FRAME_HALF_BITS];
  encode_frame(0x80000000u, half);
  CHECK(half[0] && !half[1]);   // start
  CHECK(half[2] && !half[3]);   // bit 31 = 1
  CHECK(!half[4] && half[5]);   // bit 30 = 0
  CHECK(half[66] && !half[67]); // stop

  // 2. Round trip, real frames from a Weheat Flint log, every tail variant and both polarities
  const uint32_t frames[] = {0x80000200u, 0x4000020Cu, 0x10011B00u, 0xD0010000u, 0x10181423u,
                             0xC01BFF06u, 0x00000000u, 0xFFFFFFFFu, 0xAAAAAAAAu, 0x55555555u};
  for (uint32_t f : frames)
    for (Tail t : {Tail::END_MARKER, Tail::LONG_IDLE, Tail::SHORT_IDLE})
      for (bool active_level : {true, false})
      {
        CHECK(decode(capture(f, active_level, t), out) == DecodeResult::OK);
        CHECK(out == f);
      }

  // 3. Random frames with timing jitter of +-200 us per run
  std::mt19937 rng(42);
  int bad = 0;
  for (int n = 0; n < 20000; n++)
  {
    uint32_t f = rng();
    Tail t = static_cast<Tail>(n % 3);
    if (decode(capture(f, true, t, &rng, 200), out) != DecodeResult::OK || out != f)
      bad++;
  }
  CHECK(bad == 0);

  // 4. Corruptions are rejected, never decoded into another frame
  Capture c = capture(0x10011B00u, true, Tail::END_MARKER);
  {
    Capture g = c; // glitch: a run far too short
    g.durations[5] = 100;
    CHECK(decode(g, out) == DecodeResult::BAD_TIMING);
  }
  {
    Capture g = c; // a run too long (three half-bits)
    g.durations[3] = 1500;
    CHECK(decode(g, out) != DecodeResult::OK);
  }
  {
    Capture g = c; // frame cut off half way
    g.durations[g.durations.size() / 2] = 0;
    CHECK(decode(g, out) == DecodeResult::BAD_LENGTH);
  }
  {
    Capture g; // nothing received
    g.levels = {false};
    g.durations = {0};
    CHECK(decode(g, out) == DecodeResult::NO_DATA);
  }
  {
    // Stop bit '0': idle then active, followed by the idle line
    bool h[FRAME_HALF_BITS];
    encode_frame(0x10011B00u, h);
    h[66] = false;
    h[67] = true;
    Capture g;
    size_t i = 0;
    while (i < FRAME_HALF_BITS)
    {
      bool a = h[i];
      uint32_t d = 0;
      while (i < FRAME_HALF_BITS && h[i] == a)
      {
        d += HALF_BIT_US;
        i++;
      }
      g.levels.push_back(a);
      g.durations.push_back(d);
    }
    g.levels.push_back(false);
    g.durations.push_back(FRAME_END_IDLE_US);
    g.levels.push_back(false);
    g.durations.push_back(0);
    CHECK(decode(g, out) != DecodeResult::OK);
  }

  // 5. Every single-run timing corruption across a frame is caught
  int accepted_wrong = 0;
  for (size_t i = 0; i + 1 < c.durations.size(); i++)
    for (uint32_t d : {100u, 200u, 1400u, 2000u})
    {
      Capture g = c;
      g.durations[i] = d;
      if (decode(g, out) == DecodeResult::OK && out != 0x10011B00u)
        accepted_wrong++;
    }
  CHECK(accepted_wrong == 0);

  std::printf(failures ? "%d FAILURE(S)\n" : "all manchester tests passed\n", failures);
  return failures ? 1 : 0;
}
