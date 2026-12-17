// Host tests for the packet helpers in p1p2_pkt.h. The packets were captured
// from the bus of an RZQ100LV1 system. Build and run: tests/run.sh
#include "../esphome/components/daikin_ducted/p1p2_pkt.h"

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace esphome::daikin_ducted;

static int failures = 0;

#define CHECK(cond) \
  do { \
    if (!(cond)) { \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      failures++; \
    } \
  } while (0)

static bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }

// Captured with the unit off, 25 C setpoint, fan medium.
static const uint8_t STATUS_REQ[] = {0x00, 0x00, 0x10, 0x00, 0x62, 0x02, 0x19, 0x00, 0x31, 0x00, 0x02, 0x00,
                                     0x00, 0x00, 0x00, 0x00, 0x80, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x28};
static const uint8_t STATUS_REPLY[] = {0x40, 0x00, 0x10, 0x00, 0x00, 0x62, 0x02, 0x19, 0x00, 0x31, 0x00, 0x3a,
                                       0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x80, 0x22};
static const uint8_t TEMP_REQ[] = {0x00, 0x00, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00,
                                   0x1b, 0x10, 0x00, 0x00, 0x00, 0x00, 0xa8};
static const uint8_t TEMP_REPLY[] = {0x40, 0x00, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1e,
                                     0x20, 0x00, 0x00, 0x00, 0x00, 0x1b, 0xcc, 0x22};
static const uint8_t UNIT_ON[] = {0x80, 0x00, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x86};
static const uint8_t CONTROL_REQ[] = {0x00, 0xf0, 0x38, 0x00, 0x00, 0x62, 0x02, 0x19, 0x00, 0x31, 0x00, 0x11,
                                      0x00, 0x31, 0x01, 0x00, 0x2a, 0x10, 0xc0, 0x38, 0x18, 0xc7, 0x30, 0x6d};
static const uint8_t FILTER_REQ[] = {0x00, 0xf0, 0x39, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x95};
static const uint8_t SCAN_REQ[] = {0x00, 0x04, 0x20, 0x34, 0xd0};
static const uint8_t NOT_SUPPORTED[] = {0x40, 0x00, 0xff, 0xe3};

// Build a 0x10 response as the indoor unit sends it, from the fields that vary.
static OperatingStatus status(bool power, uint8_t mode, uint8_t side, uint8_t state)
{
  uint8_t pkt[sizeof(STATUS_REPLY)];
  memcpy(pkt, STATUS_REPLY, sizeof(pkt));
  pkt[3] = power ? 0x01 : 0x00;
  pkt[5] = mode;
  pkt[6] = side;
  pkt[17] = state;
  pkt[sizeof(pkt) - 1] = calculate_crc(pkt, sizeof(pkt) - 1);
  OperatingStatus s = {};
  CHECK(decode_operating_status(pkt, sizeof(pkt), &s));
  return s;
}

static void test_operating_status()
{
  OperatingStatus s = {};
  CHECK(decode_operating_status(STATUS_REQ, sizeof(STATUS_REQ), &s));
  CHECK(!s.power);
  CHECK(s.target_mode == OperatingMode::COOL);
  CHECK(s.active_side == ActionState::COOLING);
  CHECK(s.target_temperature == 25);
  CHECK(s.fan_speed == 0x31);
  CHECK(s.running_state == RunningState::FAN_STOPPED);

  OperatingStatus r = {};
  CHECK(decode_operating_status(STATUS_REPLY, sizeof(STATUS_REPLY), &r));
  CHECK(!r.power);
  CHECK(r.target_mode == OperatingMode::COOL);
  CHECK(r.active_side == ActionState::COOLING);
  CHECK(r.target_temperature == 25);
  CHECK(r.fan_speed == 0x31);
  CHECK(r.running_state == RunningState::FAN_STOPPED);

  // Truncated and wrong-type packets are refused.
  CHECK(!decode_operating_status(STATUS_REQ, 16, &s));
  CHECK(!decode_operating_status(TEMP_REQ, sizeof(TEMP_REQ), &s));
}

// Running states seen in the 0x10 response, with the mode and side sent
// alongside them.
static void test_activity()
{
  CHECK(activity(status(false, 0x62, 0x02, 0x80)) == Activity::OFF);
  CHECK(activity(status(false, 0x62, 0x02, 0x82)) == Activity::OFF);
  // Switched off mid-run: the compressor bit stays set for a few seconds.
  CHECK(activity(status(false, 0x62, 0x02, 0xa2)) == Activity::OFF);
  CHECK(activity(status(true, 0x62, 0x02, 0x27)) == Activity::COOLING);
  CHECK(activity(status(true, 0x62, 0x02, 0x25)) == Activity::COOLING);
  // Cool with the compressor stopped, and the step before it starts.
  CHECK(activity(status(true, 0x62, 0x02, 0x05)) == Activity::IDLE);
  CHECK(activity(status(true, 0x62, 0x02, 0x07)) == Activity::IDLE);
  CHECK(activity(status(true, 0x60, 0x00, 0x05)) == Activity::FAN);
  CHECK(activity(status(true, 0x60, 0x00, 0x07)) == Activity::FAN);
  // Dry starting: fan stopped, then the compressor, then both.
  CHECK(activity(status(true, 0x67, 0x02, 0x81)) == Activity::IDLE);
  CHECK(activity(status(true, 0x67, 0x02, 0x83)) == Activity::IDLE);
  CHECK(activity(status(true, 0x67, 0x02, 0xa3)) == Activity::DRYING);
  CHECK(activity(status(true, 0x67, 0x02, 0x27)) == Activity::DRYING);
  // Heat was not captured; the side value is the one the component already used.
  CHECK(activity(status(true, 0x61, 0x01, 0x27)) == Activity::HEATING);

  CHECK(compressor_running(0x27));
  CHECK(compressor_running(0xa3));
  CHECK(!compressor_running(0x05));
  CHECK(!compressor_running(0x80));
}

static void test_crc()
{
  CHECK(crc_ok(STATUS_REQ, sizeof(STATUS_REQ)));
  CHECK(crc_ok(STATUS_REPLY, sizeof(STATUS_REPLY)));
  CHECK(crc_ok(TEMP_REQ, sizeof(TEMP_REQ)));
  CHECK(crc_ok(TEMP_REPLY, sizeof(TEMP_REPLY)));
  CHECK(crc_ok(UNIT_ON, sizeof(UNIT_ON)));
  CHECK(crc_ok(CONTROL_REQ, sizeof(CONTROL_REQ)));
  CHECK(crc_ok(FILTER_REQ, sizeof(FILTER_REQ)));
  CHECK(crc_ok(SCAN_REQ, sizeof(SCAN_REQ)));
  CHECK(crc_ok(NOT_SUPPORTED, sizeof(NOT_SUPPORTED)));

  uint8_t bad[sizeof(SCAN_REQ)];
  memcpy(bad, SCAN_REQ, sizeof(bad));
  bad[3] ^= 0x01;
  CHECK(!crc_ok(bad, sizeof(bad)));
  CHECK(!crc_ok(SCAN_REQ, 3));
}

static void test_temperatures()
{
  float t = 0;
  CHECK(decode_indoor_temperature(TEMP_REQ, sizeof(TEMP_REQ), &t));
  CHECK(near(t, 27.0625f));
  CHECK(!decode_indoor_temperature(TEMP_REPLY, sizeof(TEMP_REPLY), &t));
  CHECK(!decode_indoor_temperature(TEMP_REQ, 10, &t));

  UnitTemperatures u = {};
  CHECK(decode_unit_temperatures(TEMP_REPLY, sizeof(TEMP_REPLY), &u));
  CHECK(near(u.outdoor_intake, 30.125f));
  CHECK(near(u.coolant, 27.797f));
  CHECK(!decode_unit_temperatures(TEMP_REQ, sizeof(TEMP_REQ), &u));
  CHECK(!decode_unit_temperatures(TEMP_REPLY, 16, &u));
}

static void test_lengths()
{
  CHECK(payload_length(sizeof(CONTROL_REQ)) == 20);
  CHECK(payload_length(sizeof(FILTER_REQ)) == 13);
  CHECK(payload_length(sizeof(NOT_SUPPORTED)) == 0);
  CHECK(payload_length(2) == 0);
  CHECK(sizeof(CONTROL_REQ) >= min_request_length(PacketType::OPERATION_CONTROL));
  CHECK(sizeof(FILTER_REQ) >= min_request_length(PacketType::COUNTER_ALARM));
  CHECK(min_request_length(PacketType::OPERATION_CONTROL) == 20);
  CHECK(min_request_length(PacketType::COUNTER_ALARM) == 11);
  CHECK(min_request_length(PacketType::POLL_AUX) == 4);
}

// 0x38 request byte 0 while the unit is switched at the wall controller.
static void test_power()
{
  CHECK(!power_is_on(0x00));
  CHECK(power_is_on(0x01));
  CHECK(!power_is_on(0x02)); // turning off
  CHECK(power_is_on(0x03));  // turning on
}

// 0x38 request mode and fan bytes while they are changed at the wall
// controller.
static void test_change_flags()
{
  CHECK(plain_mode(0x62) == OperatingMode::COOL);
  CHECK(plain_mode(0xf0) == OperatingMode::FAN_ONLY);
  CHECK(plain_mode(0xf2) == OperatingMode::COOL);
  CHECK(plain_mode(0xf7) == OperatingMode::DRY);
  CHECK(plain_mode(0x61) == OperatingMode::HEAT);
  CHECK(plain_mode(0x63) == OperatingMode::AUTO);

  CHECK(plain_fan(0x31) == 0x31);
  CHECK(plain_fan(0x91) == 0x11);
  CHECK(plain_fan(0xb1) == 0x31);
  CHECK(plain_fan(0xd1) == 0x51);
}

static void test_known_packets()
{
  CHECK(is_known_packet(STATUS_REQ));
  CHECK(is_known_packet(TEMP_REPLY));
  CHECK(is_known_packet(UNIT_ON));
  CHECK(is_known_packet(CONTROL_REQ));
  CHECK(is_known_packet(SCAN_REQ));
  CHECK(is_known_packet(NOT_SUPPORTED));
  const uint8_t unknown[] = {0x00, 0xf0, 0x3f, 0x00};
  CHECK(!is_known_packet(unknown));
}

static void test_change_tracker()
{
  ChangeTracker tracker;
  CHECK(tracker.update(STATUS_REQ, sizeof(STATUS_REQ)) == ChangeTracker::NEW);
  CHECK(tracker.update(STATUS_REQ, sizeof(STATUS_REQ)) == ChangeTracker::SAME);
  // The reply has the same type but is tracked on its own.
  CHECK(tracker.update(STATUS_REPLY, sizeof(STATUS_REPLY)) == ChangeTracker::NEW);
  CHECK(tracker.update(STATUS_REQ, sizeof(STATUS_REQ)) == ChangeTracker::SAME);

  uint8_t changed[sizeof(STATUS_REQ)];
  memcpy(changed, STATUS_REQ, sizeof(changed));
  changed[3] = 0x01;
  CHECK(tracker.update(changed, sizeof(changed)) == ChangeTracker::CHANGED);
  CHECK(tracker.update(changed, sizeof(changed)) == ChangeTracker::SAME);
  CHECK(tracker.update(STATUS_REQ, sizeof(STATUS_REQ)) == ChangeTracker::CHANGED);

  // More headers than slots: the extra ones always report NEW, none crash.
  ChangeTracker full;
  for (int i = 0; i < 2 * static_cast<int>(ChangeTracker::SLOTS); i++)
  {
    const uint8_t pkt[] = {0x00, static_cast<uint8_t>(i), 0x20, 0x34, 0x00};
    CHECK(full.update(pkt, sizeof(pkt)) == ChangeTracker::NEW);
  }
  const uint8_t first[] = {0x00, 0x00, 0x20, 0x34, 0x00};
  CHECK(full.update(first, sizeof(first)) == ChangeTracker::SAME);
}

static void test_format_packet()
{
  char out[32];
  format_packet(out, sizeof(out), SCAN_REQ, sizeof(SCAN_REQ));
  CHECK(strcmp(out, "len=05 pkt=[00 04 20 34 d0]") == 0);

  // Output that does not fit is cut short, still terminated.
  char small[16];
  format_packet(small, sizeof(small), STATUS_REQ, sizeof(STATUS_REQ));
  CHECK(strlen(small) < sizeof(small));
}

int main()
{
  test_crc();
  test_temperatures();
  test_lengths();
  test_power();
  test_change_flags();
  test_known_packets();
  test_change_tracker();
  test_format_packet();
  test_operating_status();
  test_activity();

  if (failures)
  {
    printf("%d failed\n", failures);
    return 1;
  }
  printf("ok\n");
  return 0;
}
