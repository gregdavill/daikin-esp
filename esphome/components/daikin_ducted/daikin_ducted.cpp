/*
 * SPDX-FileCopyrightText: 2024-2026 Greg Davill and contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "daikin_ducted.h"
#include "homebus_rmt.h"
#include "p1p2_pkt.h"

#include <cstring>

namespace esphome
{
  namespace daikin_ducted
  {

    static const char *const TAG = "daikin_ducted.climate";

    static void finalize_and_send(HomebusRMT &bus, uint8_t *packet, size_t length)
    {
      packet[length - 1] = calculate_crc(packet, length - 1);
      bus.write_bytes(packet, length);
    }

    // ==========================================================================
    // Protocol Conversion Helpers
    // ==========================================================================

    static uint8_t climate_mode_to_p1p2(climate::ClimateMode mode)
    {
      switch (mode)
      {
      case climate::CLIMATE_MODE_FAN_ONLY:
        return OperatingMode::FAN_ONLY;
      case climate::CLIMATE_MODE_HEAT:
        return OperatingMode::HEAT;
      case climate::CLIMATE_MODE_COOL:
        return OperatingMode::COOL;
      case climate::CLIMATE_MODE_HEAT_COOL:
        return OperatingMode::AUTO;
      case climate::CLIMATE_MODE_DRY:
        return OperatingMode::DRY;
      default:
        return OperatingMode::AUTO;
      }
    }

    static climate::ClimateMode p1p2_to_climate_mode(uint8_t mode)
    {
      switch (mode)
      {
      case OperatingMode::FAN_ONLY:
        return climate::CLIMATE_MODE_FAN_ONLY;
      case OperatingMode::HEAT:
        return climate::CLIMATE_MODE_HEAT;
      case OperatingMode::COOL:
        return climate::CLIMATE_MODE_COOL;
      case OperatingMode::AUTO:
        return climate::CLIMATE_MODE_HEAT_COOL;
      case OperatingMode::DRY:
        return climate::CLIMATE_MODE_DRY;
      default:
        return climate::CLIMATE_MODE_OFF;
      }
    }

    static climate::ClimateAction activity_to_climate_action(Activity activity)
    {
      switch (activity)
      {
      case Activity::IDLE:
        return climate::CLIMATE_ACTION_IDLE;
      case Activity::FAN:
        return climate::CLIMATE_ACTION_FAN;
      case Activity::COOLING:
        return climate::CLIMATE_ACTION_COOLING;
      case Activity::HEATING:
        return climate::CLIMATE_ACTION_HEATING;
      case Activity::DRYING:
        return climate::CLIMATE_ACTION_DRYING;
      case Activity::OFF:
      default:
        return climate::CLIMATE_ACTION_OFF;
      }
    }

    static uint8_t climate_fan_to_p1p2(climate::ClimateFanMode fan_mode)
    {
      switch (fan_mode)
      {
      case climate::CLIMATE_FAN_LOW:
        return FanSpeed::LOW;
      case climate::CLIMATE_FAN_MEDIUM:
        return FanSpeed::MEDIUM;
      case climate::CLIMATE_FAN_HIGH:
        return FanSpeed::HIGH;
      default:
        return FanSpeed::MEDIUM;
      }
    }

    static climate::ClimateFanMode p1p2_to_climate_fan(uint8_t speed)
    {
      switch (speed & FanSpeed::MASK)
      {
      case FanSpeed::LOW:
        return climate::CLIMATE_FAN_LOW;
      case FanSpeed::MEDIUM:
        return climate::CLIMATE_FAN_MEDIUM;
      case FanSpeed::HIGH:
        return climate::CLIMATE_FAN_HIGH;
      default:
        return climate::CLIMATE_FAN_MEDIUM;
      }
    }

    static int p1p2_fan_to_speed_level(uint8_t speed)
    {
      switch (speed & FanSpeed::MASK)
      {
      case FanSpeed::LOW:
        return 1;
      case FanSpeed::MEDIUM:
        return 2;
      case FanSpeed::HIGH:
        return 3;
      default:
        return 2;
      }
    }

    // ==========================================================================
    // Packet Handlers
    // ==========================================================================

    void DaikinClimate::handle_temperature_packet(const uint8_t *buffer, size_t length)
    {
      UnitTemperatures unit;
      float temperature;

      if (decode_unit_temperatures(buffer, length, &unit))
      {
        // Response packet: outdoor intake and coolant temperatures
        ESP_LOGV(TAG, "Outdoor intake: %.2fC, coolant: %.2fC", unit.outdoor_intake, unit.coolant);
        if (this->outdoor_intake_temperature_sensor_ != nullptr)
        {
          this->outdoor_intake_temperature_sensor_->publish_state(unit.outdoor_intake);
        }
        if (this->coolant_temperature_sensor_ != nullptr)
        {
          this->coolant_temperature_sensor_->publish_state(unit.coolant);
        }
      }
      else if (decode_indoor_temperature(buffer, length, &temperature))
      {
        // Request packet: indoor temperature
        ESP_LOGV(TAG, "Indoor: %.2fC", temperature);
        this->current_temperature = temperature;

        if (fabs(this->last_temp_state - this->current_temperature) > TEMP_PUBLISH_THRESHOLD)
        {
          this->publish_state();
          this->sync_auxiliary_climate();
          this->last_temp_state = this->current_temperature;
        }

        if (this->indoor_temperature_sensor_ != nullptr)
        {
          this->indoor_temperature_sensor_->publish_state(temperature);
        }
      }
      else
      {
        ESP_LOGW(TAG, "Temperature packet not understood (dir=0x%02X len=%u)", buffer[0], static_cast<unsigned>(length));
      }
    }

    // The indoor unit's 0x10 response carries the running state
    void DaikinClimate::handle_status_packet(const uint8_t *buffer, size_t length)
    {
      OperatingStatus status;
      if (!decode_operating_status(buffer, length, &status))
      {
        ESP_LOGW(TAG, "Status packet too short (len=%u)", static_cast<unsigned>(length));
        return;
      }

      if (this->compressor_binary_sensor_ != nullptr)
      {
        this->compressor_binary_sensor_->publish_state(status.power && compressor_running(status.running_state));
      }

      climate::ClimateAction new_action = activity_to_climate_action(activity(status));
      if (new_action != this->action)
      {
        this->action = new_action;
        this->publish_state();
        this->sync_auxiliary_climate();
      }
    }

    void DaikinClimate::handle_control_packet(const uint8_t *payload)
    {
      ESP_LOGV(TAG, "Control message (0x38)");

      bool state_changed = false;

      // Build response packet, starting with current values from request
      ControlResponse response = {
          .header = {Direction::RESPONSE, Address::AUX_CONTROLLER, PacketType::OPERATION_CONTROL},
          .power_status = static_cast<uint8_t>(payload[ControlRequest::POWER_STATUS] & PowerState::ON),
          .operating_mode = plain_mode(payload[ControlRequest::OPERATING_MODE]),
          .cooling_setpoint = payload[ControlRequest::COOLING_SETPOINT],
          .unknown_6 = 0x00,
          .cooling_fan_speed = plain_fan(payload[ControlRequest::COOLING_FAN_SPEED]),
          .unknown_8 = 0x00,
          .heating_setpoint = payload[ControlRequest::HEATING_SETPOINT],
          .unknown_10 = 0x00,
          .heating_fan_speed = plain_fan(payload[ControlRequest::HEATING_FAN_SPEED]),
          .unknown_12 = payload[ControlRequest::UNKNOWN_11],
          .unknown_13 = 0x00,
          .unknown_14 = 0x00,
          .unknown_15 = 0x00,
          .status_flags = payload[ControlRequest::STATUS_FLAGS],
          .unknown_17 = 0x00,
          .unknown_18 = 0x00,
          .unknown_19 = 0x00,
          .crc = 0xFF};

      // Handle mode changes
      if (this->mode_updated)
      {
        if (this->mode == climate::CLIMATE_MODE_OFF)
        {
          response.power_status = PowerState::OFF;
        }
        else
        {
          response.power_status = PowerState::ON;
          response.operating_mode = climate_mode_to_p1p2(this->mode);
          response.unknown_6 = AUX_CHANGED_FLAG;
        }
        this->mode_updated = false;
        state_changed = true;
      }
      else
      {
        // Read mode from device
        climate::ClimateMode new_mode;
        if (!power_is_on(payload[ControlRequest::POWER_STATUS]))
        {
          new_mode = climate::CLIMATE_MODE_OFF;
        }
        else
        {
          new_mode = p1p2_to_climate_mode(plain_mode(payload[ControlRequest::OPERATING_MODE]));
        }

        if (new_mode != this->mode)
        {
          this->mode = new_mode;
          state_changed = true;
        }

        // Sync fan entity state
        if (this->fan_ != nullptr)
        {
          bool fan_on = (new_mode == climate::CLIMATE_MODE_FAN_ONLY);
          if (this->fan_->state != fan_on)
          {
            this->fan_->state = fan_on;
            this->fan_->publish_state();
          }
        }
      }

      // The action comes from the status packet, see handle_status_packet()

      // Handle fan speed changes
      if (this->fan_updated)
      {
        uint8_t fan_speed = climate_fan_to_p1p2(this->fan_mode.value_or(climate::CLIMATE_FAN_MEDIUM));
        uint8_t speed_with_flag = fan_speed | AUX_CHANGED_FLAG;

        response.cooling_fan_speed = (payload[ControlRequest::COOLING_FAN_SPEED] & ~FanSpeed::MASK) | speed_with_flag;
        response.heating_fan_speed = (payload[ControlRequest::HEATING_FAN_SPEED] & ~FanSpeed::MASK) | speed_with_flag;

        this->fan_updated = false;
        state_changed = true;
      }
      else
      {
        // Read fan speed from the register matching the current mode
        uint8_t fan_reg = (this->mode == climate::CLIMATE_MODE_HEAT)
            ? payload[ControlRequest::HEATING_FAN_SPEED]
            : payload[ControlRequest::COOLING_FAN_SPEED];
        auto new_fan_mode = p1p2_to_climate_fan(fan_reg);
        int new_fan_speed = p1p2_fan_to_speed_level(fan_reg);

        if (new_fan_mode != this->fan_mode)
        {
          this->fan_mode = new_fan_mode;
          state_changed = true;
        }

        // Sync fan entity speed
        if (this->fan_ != nullptr && this->fan_->speed != new_fan_speed)
        {
          this->fan_->speed = new_fan_speed;
          this->fan_->publish_state();
        }
      }

      // Handle target temperature changes
      if (this->target_temperature_updated)
      {
        uint8_t setpoint = static_cast<uint8_t>(this->target_temperature);
        if (this->mode == climate::CLIMATE_MODE_COOL)
        {
          response.cooling_setpoint = setpoint;
        }
        else if (this->mode == climate::CLIMATE_MODE_HEAT)
        {
          response.heating_setpoint = setpoint;
        }
        else if (this->mode == climate::CLIMATE_MODE_HEAT_COOL)
        {
          response.cooling_setpoint = setpoint;
          response.heating_setpoint = setpoint;
        }

        this->target_temperature_updated = false;
        state_changed = true;
      }
      else
      {
        // Read target temperature from device based on mode
        uint8_t new_target = this->target_temperature;

        if (this->mode == climate::CLIMATE_MODE_COOL)
        {
          new_target = payload[ControlRequest::COOLING_SETPOINT];
        }
        else if (this->mode == climate::CLIMATE_MODE_HEAT)
        {
          new_target = payload[ControlRequest::HEATING_SETPOINT];
        }
        else if (this->mode == climate::CLIMATE_MODE_HEAT_COOL)
        {
          new_target = payload[ControlRequest::COOLING_SETPOINT];
        }

        if (new_target != static_cast<uint8_t>(this->target_temperature))
        {
          this->target_temperature = new_target;
          state_changed = true;
        }
      }

      // Set status flag when power is on
      if (response.power_status == PowerState::ON)
      {
        response.status_flags |= StatusFlags::POWER_ON;
      }

      // Send response
      finalize_and_send(this->homebus_, reinterpret_cast<uint8_t *>(&response), sizeof(response));

      // Publish state changes
      if (state_changed)
      {
        this->publish_state();
        this->sync_auxiliary_climate();
      }
    }

    void DaikinClimate::sync_auxiliary_climate()
    {
      if (this->aux_climate_ == nullptr)
        return;

      // Map FAN_ONLY and DRY to OFF for HomeKit compatibility
      if (this->mode == climate::CLIMATE_MODE_FAN_ONLY ||
          this->mode == climate::CLIMATE_MODE_DRY)
      {
        this->aux_climate_->mode = climate::CLIMATE_MODE_OFF;
        this->aux_climate_->action = climate::CLIMATE_ACTION_OFF;
      }
      else
      {
        this->aux_climate_->mode = this->mode;
        this->aux_climate_->action = this->action;
      }

      this->aux_climate_->target_temperature = this->target_temperature;
      this->aux_climate_->current_temperature = this->current_temperature;
      this->aux_climate_->fan_mode = this->fan_mode;
      this->aux_climate_->publish_state();
    }

    void DaikinClimate::send_simple_response(uint8_t packet_type)
    {
      uint8_t response[] = {Direction::RESPONSE, Address::AUX_CONTROLLER, packet_type, 0xFF};
      finalize_and_send(this->homebus_, response, sizeof(response));
    }

    void DaikinClimate::send_simple_response(uint8_t packet_type, const uint8_t *data, size_t data_len)
    {
      uint8_t response[16] = {Direction::RESPONSE, Address::AUX_CONTROLLER, packet_type};
      if (3 + data_len + 1 > sizeof(response)) {
        ESP_LOGE(TAG, "Response too large: %u bytes", 3 + data_len + 1);
        return;
      }
      memcpy(&response[3], data, data_len);
      response[3 + data_len] = 0xFF; // CRC placeholder
      finalize_and_send(this->homebus_, response, 3 + data_len + 1);
    }

    // ==========================================================================
    // Main Callback
    // ==========================================================================

    void DaikinClimate::callback(void *arg, const uint8_t buffer[], const uint32_t buffer_length)
    {
      DaikinClimate *self = static_cast<DaikinClimate *>(arg);

      if (buffer_length < HEADER_LENGTH + CRC_LENGTH)
        return;

      // Validate CRC
      uint8_t received_crc = buffer[buffer_length - 1];
      uint8_t calculated_crc = calculate_crc(buffer, buffer_length - 1);

      if (received_crc != calculated_crc)
      {
        ESP_LOGE(TAG, "CRC error: received 0x%02X, calculated 0x%02X (len=%lu)",
                 received_crc, calculated_crc, buffer_length);
        ESP_LOG_BUFFER_HEXDUMP(TAG, buffer, 32, ESP_LOG_INFO);
        return;
      }

      uint8_t direction = buffer[0];
      uint8_t address = buffer[1];
      uint8_t packet_type = buffer[2];

      self->log_packet(buffer, buffer_length);

      // Handle temperature packets (from main controller, address 0x00)
      if (address == Address::MAIN_CONTROLLER && packet_type == PacketType::TEMPERATURES)
      {
        self->handle_temperature_packet(buffer, buffer_length);
        return;
      }

      // Handle the indoor unit's status response
      if (direction == Direction::RESPONSE && address == Address::MAIN_CONTROLLER &&
          packet_type == PacketType::OPERATING_STATUS)
      {
        self->handle_status_packet(buffer, buffer_length);
        return;
      }

      // Handle packets addressed to us (auxiliary controller, address 0xF0)
      if (direction == Direction::REQUEST && address == Address::AUX_CONTROLLER)
      {
        const uint8_t *payload = &buffer[HEADER_LENGTH];

        // No reply to a request too short to read: the main controller repeats it
        if (buffer_length < min_request_length(packet_type))
        {
          ESP_LOGW(TAG, "Packet 0x%02X too short (len=%u)", packet_type, static_cast<unsigned>(buffer_length));
          return;
        }

        switch (packet_type)
        {
        case PacketType::POLL_AUX:
          ESP_LOGD(TAG, "Poll auxiliary controller");
          self->send_simple_response(PacketType::POLL_AUX);
          break;

        case PacketType::OPERATION_CONTROL:
          self->handle_control_packet(payload);
          break;

        case PacketType::COUNTER_ALARM:
        {
          ESP_LOGV(TAG, "Counter/alarm request");

          bool filter_needs_clean = (payload[CounterAlarm::FILTER_STATUS] == CounterAlarm::FILTER_NEEDS_CLEAN);
          if (self->filter_clean_binary_sensor_ != nullptr)
          {
            self->filter_clean_binary_sensor_->publish_state(filter_needs_clean);
          }

          const uint8_t data[] = {0x00, 0x00, 0x00, 0x00, 0x00};
          self->send_simple_response(PacketType::COUNTER_ALARM, data, sizeof(data));
          break;
        }

        // Packet is static but needs acknowledgement
        case PacketType::UNKNOWN_31:
        {
          ESP_LOGD(TAG, "Unknown packet 0x31");
          self->send_simple_response(PacketType::UNKNOWN_31);
          break;
        }

        case PacketType::UNKNOWN_32:
        {
          ESP_LOGD(TAG, "Unknown packet 0x32");
          const uint8_t data[] = {0x01};
          self->send_simple_response(PacketType::UNKNOWN_32, data, sizeof(data));
          break;
        }

        case PacketType::UNKNOWN_3A:
        {
          ESP_LOGV(TAG, "Unknown packet 0x3A");
          const uint8_t data[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
          self->send_simple_response(PacketType::UNKNOWN_3A, data, sizeof(data));
          break;
        }

        case PacketType::OUTDOOR_UNIT_NAME:
        {
          int name_len = buffer_length - 4; // 3 header bytes + 1 CRC byte
          ESP_LOGI(TAG, "Outdoor unit name: %.*s", name_len, reinterpret_cast<const char *>(payload));
          self->send_simple_response(PacketType::OUTDOOR_UNIT_NAME);
          break;
        }

        case PacketType::INDOOR_UNIT_NAME:
        {
          int name_len = buffer_length - 4; // 3 header bytes + 1 CRC byte
          ESP_LOGI(TAG, "Indoor unit name: %.*s", name_len, reinterpret_cast<const char *>(payload));
          self->send_simple_response(PacketType::INDOOR_UNIT_NAME);
          break;
        }

        default:
          // log_packet() has already reported it; nothing to send
          break;
        }
      }
    }

    // Log a packet when its bytes differ from the last one with the same
    // header. Packet types that have not been seen before are warnings.
    void DaikinClimate::log_packet(const uint8_t *buffer, size_t length)
    {
      ChangeTracker::Result result = this->tracker_.update(buffer, length);
      if (result == ChangeTracker::SAME)
        return;

      char str[PACKET_STRING_LENGTH];
      format_packet(str, sizeof(str), buffer, length);

      if (!is_known_packet(buffer))
      {
        ESP_LOGW(TAG, "Unknown packet type: %s", str);
      }
      else
      {
        ESP_LOGD(TAG, "%s: %s", result == ChangeTracker::NEW ? "First" : "Changed", str);
      }
    }

    // ==========================================================================
    // DaikinClimate Implementation
    // ==========================================================================

    DaikinClimate::DaikinClimate() : climate::Climate()
    {
      this->target_temperature = DEFAULT_TARGET_TEMPERATURE;
    }

    void DaikinClimate::setup()
    {
      ESP_LOGI(TAG, "DaikinClimate::setup() starting");
      this->homebus_.register_callback(DaikinClimate::callback, this);
      this->homebus_.setup();
      ESP_LOGI(TAG, "DaikinClimate::setup() complete");
    }

    void DaikinClimate::loop()
    {
      this->homebus_.loop();
    }

    void DaikinClimate::dump_config()
    {
      ESP_LOGCONFIG(TAG, "Daikin Ducted Climate:");
      this->homebus_.dump_config();
    }

    void DaikinClimate::control(const climate::ClimateCall &call)
    {
      if (call.get_fan_mode().has_value())
      {
        this->fan_mode = *call.get_fan_mode();
        this->fan_updated = true;
      }

      if (call.get_mode().has_value())
      {
        this->mode = *call.get_mode();
        this->mode_updated = true;
      }

      if (call.get_target_temperature().has_value())
      {
        this->target_temperature = *call.get_target_temperature();
        this->target_temperature_updated = true;
      }
    }

    climate::ClimateTraits DaikinClimate::traits()
    {
      auto traits = climate::ClimateTraits();
      traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE);
      traits.set_supported_modes({
          climate::CLIMATE_MODE_OFF,
          climate::CLIMATE_MODE_COOL,
          climate::CLIMATE_MODE_HEAT,
          climate::CLIMATE_MODE_HEAT_COOL,
          climate::CLIMATE_MODE_DRY,
          climate::CLIMATE_MODE_FAN_ONLY,
      });
      traits.set_supported_fan_modes({
          climate::CLIMATE_FAN_LOW,
          climate::CLIMATE_FAN_MEDIUM,
          climate::CLIMATE_FAN_HIGH,
      });
      traits.add_feature_flags(climate::CLIMATE_SUPPORTS_ACTION);
      traits.set_visual_min_temperature(MIN_TEMPERATURE);
      traits.set_visual_max_temperature(MAX_TEMPERATURE);
      traits.set_visual_target_temperature_step(TEMPERATURE_STEP);
      return traits;
    }

    // ==========================================================================
    // DaikinClimateHomeKit Implementation
    // ==========================================================================

    void DaikinClimateHomeKit::dump_config()
    {
      ESP_LOGCONFIG(TAG, "Daikin Climate HomeKit:");
    }

    void DaikinClimateHomeKit::control(const climate::ClimateCall &call)
    {
      if (this->parent_ == nullptr)
        return;

      auto parent_call = this->parent_->make_call();

      if (call.get_mode().has_value())
        parent_call.set_mode(*call.get_mode());

      if (call.get_target_temperature().has_value())
        parent_call.set_target_temperature(*call.get_target_temperature());

      if (call.get_fan_mode().has_value())
        parent_call.set_fan_mode(*call.get_fan_mode());

      parent_call.perform();
    }

    climate::ClimateTraits DaikinClimateHomeKit::traits()
    {
      auto traits = climate::ClimateTraits();
      traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE);
      // HomeKit-compatible modes only (no FAN_ONLY or DRY)
      traits.set_supported_modes({
          climate::CLIMATE_MODE_OFF,
          climate::CLIMATE_MODE_COOL,
          climate::CLIMATE_MODE_HEAT,
          climate::CLIMATE_MODE_HEAT_COOL,
      });
      traits.set_supported_fan_modes({
          climate::CLIMATE_FAN_LOW,
          climate::CLIMATE_FAN_MEDIUM,
          climate::CLIMATE_FAN_HIGH,
      });
      traits.add_feature_flags(climate::CLIMATE_SUPPORTS_ACTION);
      traits.set_visual_min_temperature(MIN_TEMPERATURE);
      traits.set_visual_max_temperature(MAX_TEMPERATURE);
      traits.set_visual_target_temperature_step(TEMPERATURE_STEP);
      return traits;
    }

    // ==========================================================================
    // DaikinFan Implementation
    // ==========================================================================

    void DaikinFan::dump_config()
    {
      ESP_LOGCONFIG(TAG, "Daikin Fan:");
    }

    fan::FanTraits DaikinFan::get_traits()
    {
      auto traits = fan::FanTraits();
      traits.set_speed(true);
      traits.set_supported_speed_count(3);
      return traits;
    }

    void DaikinFan::control(const fan::FanCall &call)
    {
      if (this->parent_ == nullptr)
        return;

      auto parent_call = this->parent_->make_call();

      if (call.get_state().has_value())
      {
        bool fan_on = *call.get_state();
        parent_call.set_mode(fan_on ? climate::CLIMATE_MODE_FAN_ONLY : climate::CLIMATE_MODE_OFF);
      }

      if (call.get_speed().has_value())
      {
        int speed = *call.get_speed();
        switch (speed)
        {
        case 1:
          parent_call.set_fan_mode(climate::CLIMATE_FAN_LOW);
          break;
        case 2:
          parent_call.set_fan_mode(climate::CLIMATE_FAN_MEDIUM);
          break;
        case 3:
          parent_call.set_fan_mode(climate::CLIMATE_FAN_HIGH);
          break;
        }
      }

      parent_call.perform();
    }

  } // namespace daikin_ducted
} // namespace esphome
