#pragma once

namespace esphome
{
  namespace switch_
  {
    class Switch
    {
    public:
      virtual ~Switch() = default;
      bool state{false};
      void turn_on() { state = true; }
      void turn_off() { state = false; }
    };
  } // namespace switch_
} // namespace esphome
