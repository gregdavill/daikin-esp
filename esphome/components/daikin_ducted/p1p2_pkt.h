#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace esphome
{
namespace daikin_ducted
{

// =============================================================================
// P1P2 Protocol Constants
// =============================================================================

// Packet direction (first byte)
namespace Direction
{
  constexpr uint8_t REQUEST = 0x00;
  constexpr uint8_t RESPONSE = 0x40;
  constexpr uint8_t INIT = 0x80;
}

// Device addresses (second byte)
namespace Address
{
  constexpr uint8_t MAIN_CONTROLLER = 0x00;
  constexpr uint8_t AUX_CONTROLLER = 0xF0;
}

// Packet types (third byte)
namespace PacketType
{
  constexpr uint8_t BUS_80 = 0x00;            // 80 80 00, no payload
  constexpr uint8_t OPERATING_STATUS = 0x10;
  constexpr uint8_t TEMPERATURES = 0x11;
  constexpr uint8_t UNKNOWN_12 = 0x12;
  constexpr uint8_t UNKNOWN_15 = 0x15;
  constexpr uint8_t HEAT_PUMP = 0x18;
  constexpr uint8_t UNKNOWN_1F = 0x1F;
  constexpr uint8_t SCAN = 0x20;
  constexpr uint8_t POLL_AUX = 0x30;
  constexpr uint8_t UNKNOWN_32 = 0x32;
  constexpr uint8_t OUTDOOR_UNIT_NAME = 0x35;
  constexpr uint8_t INDOOR_UNIT_NAME = 0x36;
  constexpr uint8_t OPERATION_CONTROL = 0x38;
  constexpr uint8_t COUNTER_ALARM = 0x39;
  constexpr uint8_t UNKNOWN_3A = 0x3A;
  constexpr uint8_t UNKNOWN_31 = 0x31;
  constexpr uint8_t OUTDOOR_UNIT_NAME_A1 = 0xA1;
  constexpr uint8_t INDOOR_UNIT_NAME_B1 = 0xB1;
  constexpr uint8_t NOT_SUPPORTED = 0xFF;     // reply to 0x15
}

// Operating modes
namespace OperatingMode
{
  constexpr uint8_t FAN_ONLY = 0x60;
  constexpr uint8_t HEAT = 0x61;
  constexpr uint8_t COOL = 0x62;
  constexpr uint8_t AUTO = 0x63;
  constexpr uint8_t DRY = 0x67;
  // Added to the new mode for one cycle when the main controller changes it.
  constexpr uint8_t CHANGE_MARKER = 0x90;
}

// Active side, 0x38 request byte 3 and 0x10 request byte 2. Not the
// compressor: it reads COOLING with the unit off. See docs/p1p2-protocol.md.
namespace ActionState
{
  constexpr uint8_t IDLE = 0x00;      // Fan only
  constexpr uint8_t HEATING = 0x01;
  constexpr uint8_t COOLING = 0x02;
}

// Running state bits, 0x10 request byte 13 and reply byte 14. The values
// seen are listed in docs/p1p2-protocol.md.
namespace RunningState
{
  constexpr uint8_t ON = 0x01;
  constexpr uint8_t UNKNOWN_02 = 0x02;      // often set around a compressor start
  constexpr uint8_t FAN_ON = 0x04;
  constexpr uint8_t COMPRESSOR = 0x20;
  constexpr uint8_t FAN_STOPPED = 0x80;
  constexpr uint8_t OFF = FAN_STOPPED;
}

// Fan speed values (bits 4-6, masked with 0x70)
namespace FanSpeed
{
  constexpr uint8_t LOW = 0x10;
  constexpr uint8_t MEDIUM = 0x30;
  constexpr uint8_t HIGH = 0x50;
  constexpr uint8_t MASK = 0x70;
}

// Bit 7 flag indicating a value has been changed this cycle. The auxiliary
// controller sets it in its reply, the main controller in its request.
constexpr uint8_t AUX_CHANGED_FLAG = 0x80;

// Power state. The main controller also sends 0x02 (turning off) and 0x03
// (turning on) for one cycle; bit 0 is the state.
namespace PowerState
{
  constexpr uint8_t OFF = 0x00;
  constexpr uint8_t ON = 0x01;
}

inline bool power_is_on(uint8_t power) { return (power & PowerState::ON) != 0; }

// Mode and fan bytes without the main controller's change flags.
inline uint8_t plain_mode(uint8_t mode) { return mode & static_cast<uint8_t>(~OperatingMode::CHANGE_MARKER); }
inline uint8_t plain_fan(uint8_t fan) { return fan & static_cast<uint8_t>(~AUX_CHANGED_FLAG); }

inline bool compressor_running(uint8_t running_state) { return (running_state & RunningState::COMPRESSOR) != 0; }

// =============================================================================
// Packet Structures
// =============================================================================

// Generic P1P2 packet header
struct PacketHeader
{
  uint8_t direction;
  uint8_t address;
  uint8_t type;
};

// Packet Type 0x11 - Temperature readings
// Request (direction=0x00): indoor temperature at offset 8-9
// Response (direction=0x40): outdoor intake at 8-9, coolant at 14-15
namespace TemperaturePacket
{
  constexpr size_t INDOOR_TEMP_OFFSET = 8;
  constexpr size_t OUTDOOR_INTAKE_TEMP_OFFSET = 8;
  constexpr size_t COOLANT_TEMP_OFFSET = 14;
}

// Packet Type 0x39 - Counter/Alarm (Request payload offsets)
namespace CounterAlarm
{
  constexpr size_t FILTER_STATUS = 6;
  constexpr uint8_t FILTER_NEEDS_CLEAN = 0x02;
}

// Packet Type 0x38 - Operation Control (Request payload offsets)
namespace ControlRequest
{
  constexpr size_t POWER_STATUS = 0;
  constexpr size_t OPERATING_MODE = 2;
  constexpr size_t CURRENT_ACTION = 3;
  constexpr size_t COOLING_SETPOINT = 4;
  constexpr size_t COOLING_FAN_SPEED = 6;
  constexpr size_t HEATING_SETPOINT = 8;
  constexpr size_t HEATING_FAN_SPEED = 10;
  constexpr size_t UNKNOWN_11 = 11;
  constexpr size_t STATUS_FLAGS = 15;
}

// Packet Type 0x38 - Operation Control (Response structure)
struct ControlResponse
{
  uint8_t header[3];           // 0-2: direction, address, type
  uint8_t power_status;        // 3: 0=off, 1=on
  uint8_t operating_mode;      // 4: see OperatingMode
  uint8_t cooling_setpoint;    // 5: target temp for cooling
  uint8_t unknown_6;           // 6: set to AUX_CHANGED_FLAG on mode change
  uint8_t cooling_fan_speed;   // 7: fan speed + flags
  uint8_t unknown_8;           // 8
  uint8_t heating_setpoint;    // 9: target temp for heating
  uint8_t unknown_10;          // 10
  uint8_t heating_fan_speed;   // 11: fan speed + flags
  uint8_t unknown_12;          // 12: copied from request
  uint8_t unknown_13;          // 13
  uint8_t unknown_14;          // 14
  uint8_t unknown_15;          // 15
  uint8_t status_flags;        // 16: 0x20 when power on
  uint8_t unknown_17;          // 17
  uint8_t unknown_18;          // 18
  uint8_t unknown_19;          // 19
  uint8_t crc;                 // 20: CRC byte
};

namespace StatusFlags
{
  constexpr uint8_t POWER_ON = 0x20;
}

// =============================================================================
// Helper Functions
// =============================================================================

// Convert fixed-point temperature (integer + fraction/256) to float
inline float fixed_point_to_float(uint8_t integer, uint8_t fraction)
{
  return static_cast<float>(integer) + (static_cast<float>(fraction) / 256.0f);
}

// =============================================================================
// Decoders
//
// Each takes a whole packet (header, payload, CRC) and its length, and
// returns false if the packet is another type or too short. Byte numbers in
// docs/p1p2-protocol.md are payload offsets, HEADER_LENGTH less than here.
// =============================================================================

constexpr size_t HEADER_LENGTH = 3;
constexpr size_t CRC_LENGTH = 1;
constexpr size_t MAX_PACKET_LENGTH = 24;

// Same result as the 256 entry table this replaces (reflected poly 0xD9).
inline uint8_t calculate_crc(const uint8_t *data, size_t length)
{
  uint8_t crc = 0;
  for (size_t i = 0; i < length; i++)
  {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++)
    {
      crc = (crc & 0x01) ? ((crc >> 1) ^ 0xD9) : (crc >> 1);
    }
  }
  return crc;
}

inline bool crc_ok(const uint8_t *pkt, size_t length)
{
  if (length < HEADER_LENGTH + CRC_LENGTH)
    return false;
  return calculate_crc(pkt, length - 1) == pkt[length - 1];
}

inline size_t payload_length(size_t packet_length)
{
  if (packet_length < HEADER_LENGTH + CRC_LENGTH)
    return 0;
  return packet_length - HEADER_LENGTH - CRC_LENGTH;
}

// Shortest request to the auxiliary controller that its handler can read.
inline size_t min_request_length(uint8_t packet_type)
{
  size_t payload = 0;
  switch (packet_type)
  {
  case PacketType::OPERATION_CONTROL:
    payload = 16;
    break;
  case PacketType::COUNTER_ALARM:
    payload = 7;
    break;
  default:
    break;
  }
  return HEADER_LENGTH + payload + CRC_LENGTH;
}

inline bool is_packet(const uint8_t *pkt, uint8_t direction, uint8_t address, uint8_t type)
{
  return pkt[0] == direction && pkt[1] == address && pkt[2] == type;
}

// Packet 0x10, either direction. The reply carries the same fields one byte
// later than the request.
struct OperatingStatus
{
  bool power;
  uint8_t target_mode;         // see OperatingMode
  uint8_t active_side;         // see ActionState
  uint8_t target_temperature;
  uint8_t fan_speed;           // see FanSpeed
  uint8_t running_state;       // see RunningState
};

inline bool decode_operating_status(const uint8_t *pkt, size_t length, OperatingStatus *out)
{
  size_t shift;
  if (is_packet(pkt, Direction::REQUEST, Address::MAIN_CONTROLLER, PacketType::OPERATING_STATUS))
    shift = 0;
  else if (is_packet(pkt, Direction::RESPONSE, Address::MAIN_CONTROLLER, PacketType::OPERATING_STATUS))
    shift = 1;
  else
    return false;

  if (payload_length(length) < 14 + shift)
    return false;

  const uint8_t *payload = &pkt[HEADER_LENGTH + shift];
  out->power = power_is_on(pkt[HEADER_LENGTH]);   // byte 0 in both directions
  out->target_mode = payload[1];
  out->active_side = payload[2];
  out->target_temperature = payload[3];
  out->fan_speed = payload[5];
  out->running_state = payload[13];
  return true;
}

// What the unit is doing, from the running state and not from the mode.
enum class Activity
{
  OFF,
  IDLE,      // on, compressor stopped
  FAN,       // fan only mode
  COOLING,
  HEATING,
  DRYING,
};

inline Activity activity(const OperatingStatus &status)
{
  if (!status.power)
    return Activity::OFF;
  if (status.target_mode == OperatingMode::FAN_ONLY)
    return Activity::FAN;
  if (!compressor_running(status.running_state))
    return Activity::IDLE;
  if (status.target_mode == OperatingMode::DRY)
    return Activity::DRYING;
  if (status.active_side == ActionState::HEATING)
    return Activity::HEATING;
  return Activity::COOLING;
}

// Packet 0x11 request: the main controller's own sensor.
inline bool decode_controller_temperature(const uint8_t *pkt, size_t length, float *out)
{
  if (!is_packet(pkt, Direction::REQUEST, Address::MAIN_CONTROLLER, PacketType::TEMPERATURES))
    return false;
  if (payload_length(length) < 7)
    return false;
  *out = fixed_point_to_float(pkt[TemperaturePacket::INDOOR_TEMP_OFFSET],
                              pkt[TemperaturePacket::INDOOR_TEMP_OFFSET + 1]);
  return true;
}

// Packet 0x11 reply: the indoor unit's two sensors.
struct UnitTemperatures
{
  float intake;   // published as "outdoor intake"
  float coil;     // published as "coolant"
};

inline bool decode_unit_temperatures(const uint8_t *pkt, size_t length, UnitTemperatures *out)
{
  if (!is_packet(pkt, Direction::RESPONSE, Address::MAIN_CONTROLLER, PacketType::TEMPERATURES))
    return false;
  if (payload_length(length) < 13)
    return false;
  out->intake = fixed_point_to_float(pkt[TemperaturePacket::OUTDOOR_INTAKE_TEMP_OFFSET],
                                     pkt[TemperaturePacket::OUTDOOR_INTAKE_TEMP_OFFSET + 1]);
  out->coil = fixed_point_to_float(pkt[TemperaturePacket::COOLANT_TEMP_OFFSET],
                                   pkt[TemperaturePacket::COOLANT_TEMP_OFFSET + 1]);
  return true;
}

// Packet 80 00 18: heat pump on or off.
inline bool decode_heat_pump(const uint8_t *pkt, size_t length, bool *out)
{
  if (!is_packet(pkt, Direction::INIT, Address::MAIN_CONTROLLER, PacketType::HEAT_PUMP))
    return false;
  if (payload_length(length) < 1)
    return false;
  *out = (pkt[HEADER_LENGTH] & 0x01) != 0;
  return true;
}

// True for every packet type listed in docs/p1p2-protocol.md.
inline bool is_known_packet(const uint8_t *pkt)
{
  switch (pkt[2])
  {
  case PacketType::BUS_80:
    return pkt[0] == Direction::INIT;
  case PacketType::OPERATING_STATUS:
  case PacketType::TEMPERATURES:
  case PacketType::UNKNOWN_12:
  case PacketType::UNKNOWN_15:
  case PacketType::HEAT_PUMP:
  case PacketType::UNKNOWN_1F:
  case PacketType::SCAN:
  case PacketType::POLL_AUX:
  case PacketType::UNKNOWN_31:
  case PacketType::UNKNOWN_32:
  case PacketType::OUTDOOR_UNIT_NAME:
  case PacketType::INDOOR_UNIT_NAME:
  case PacketType::OPERATION_CONTROL:
  case PacketType::COUNTER_ALARM:
  case PacketType::UNKNOWN_3A:
  case PacketType::OUTDOOR_UNIT_NAME_A1:
  case PacketType::INDOOR_UNIT_NAME_B1:
  case PacketType::NOT_SUPPORTED:
    return true;
  default:
    return false;
  }
}

// Remembers the last packet seen for each header, so that a packet is logged
// when it changes and not every time it is sent.
class ChangeTracker
{
public:
  enum Result
  {
    SAME,
    CHANGED,
    NEW,
  };

  // Headers seen on the bus: 17 scan addresses and about 32 others. One
  // more than fits is reported as NEW every time it is seen.
  static constexpr size_t SLOTS = 64;

  Result update(const uint8_t *pkt, size_t length)
  {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < length; i++)
    {
      hash = (hash ^ pkt[i]) * 16777619u;
    }

    for (size_t i = 0; i < this->used_; i++)
    {
      Slot &slot = this->slots_[i];
      if (memcmp(slot.header, pkt, HEADER_LENGTH) != 0)
        continue;
      if (slot.hash == hash)
        return SAME;
      slot.hash = hash;
      return CHANGED;
    }

    if (this->used_ < SLOTS)
    {
      Slot &slot = this->slots_[this->used_++];
      memcpy(slot.header, pkt, HEADER_LENGTH);
      slot.hash = hash;
    }
    return NEW;
  }

protected:
  struct Slot
  {
    uint8_t header[HEADER_LENGTH];
    uint32_t hash;
  };

  Slot slots_[SLOTS] = {};
  size_t used_ = 0;
};

// "len=05 pkt=[00 04 20 34 d0]", the format tools/p1p2log.py reads. Room for
// a full packet is PACKET_STRING_LENGTH.
constexpr size_t PACKET_STRING_LENGTH = 16 + MAX_PACKET_LENGTH * 3;

inline void format_packet(char *out, size_t out_size, const uint8_t *pkt, size_t length)
{
  int pos = snprintf(out, out_size, "len=%02u pkt=[", static_cast<unsigned>(length));
  for (size_t i = 0; i < length && pos > 0 && static_cast<size_t>(pos) + 4 < out_size; i++)
  {
    pos += snprintf(out + pos, out_size - pos, i ? " %02x" : "%02x", pkt[i]);
  }
  if (pos > 0 && static_cast<size_t>(pos) + 1 < out_size)
  {
    out[pos++] = ']';
    out[pos] = 0;
  }
}

// Temperature change threshold for publishing state updates
constexpr float TEMP_PUBLISH_THRESHOLD = 0.08f;

// Default target temperature
constexpr uint8_t DEFAULT_TARGET_TEMPERATURE = 25;

// Temperature limits
constexpr float MIN_TEMPERATURE = 18.0f;
constexpr float MAX_TEMPERATURE = 28.0f;
constexpr float TEMPERATURE_STEP = 1.0f;

} // namespace daikin_ducted
} // namespace esphome
