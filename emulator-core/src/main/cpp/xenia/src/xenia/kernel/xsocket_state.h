/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XSOCKET_STATE_H_
#define XENIA_KERNEL_XSOCKET_STATE_H_

#include <cstddef>
#include <cstdint>

#include "xenia/base/byte_stream.h"

namespace xe {
namespace kernel {

// A socket in a save state, without the packets queued on it, which follow.
struct XSocketState {
  uint32_t address_family = 0;
  uint32_t type = 0;
  uint32_t protocol = 0;
  bool vdp = false;
  bool secure = false;
  bool bound = false;
  uint16_t bound_port = 0;
  uint16_t host_bound_port = 0;
  bool port_shifted = false;
  bool broadcast = false;
  bool listening = false;
  uint32_t connect_error = 0;
  bool shutdown_receive = false;
  bool shutdown_send = false;
  bool non_blocking = false;
  uint32_t recv_timeout_ms = 0;
  uint32_t send_timeout_ms = 0;
  uint32_t last_error = 0;
  bool is_open = false;
  uint32_t event_select_handle = 0;
  uint32_t event_select_flags = 0;
  uint32_t packet_count = 0;
};

inline void WriteXSocketState(ByteStream* stream, const XSocketState& state) {
  stream->Write<uint32_t>(state.address_family);
  stream->Write<uint32_t>(state.type);
  stream->Write<uint32_t>(state.protocol);
  stream->Write<bool>(state.vdp);
  stream->Write<bool>(state.secure);
  stream->Write<bool>(state.bound);
  stream->Write<uint16_t>(state.bound_port);
  stream->Write<uint16_t>(state.host_bound_port);
  stream->Write<bool>(state.port_shifted);
  stream->Write<bool>(state.broadcast);
  stream->Write<bool>(state.listening);
  stream->Write<uint32_t>(state.connect_error);
  stream->Write<bool>(state.shutdown_receive);
  stream->Write<bool>(state.shutdown_send);
  stream->Write<bool>(state.non_blocking);
  stream->Write<uint32_t>(state.recv_timeout_ms);
  stream->Write<uint32_t>(state.send_timeout_ms);
  stream->Write<uint32_t>(state.last_error);
  stream->Write<bool>(state.is_open);
  stream->Write<uint32_t>(state.event_select_handle);
  stream->Write<uint32_t>(state.event_select_flags);
  stream->Write<uint32_t>(state.packet_count);
}

namespace detail {

// XObject::Type::Timer, the last of the types that are saved with their value.
constexpr uint32_t kLastSavedObjectType = 13;

struct XSocketStateReading {
  XSocketState state;
  size_t packets_offset = 0;
  // Everything read can be what it is taken for.
  bool possible = false;
  // And what follows the packets starts like another object of the save state.
  bool precedes_object = false;
};

// Reads the socket |source| is at, without moving it, as saved since 0.5.2 or,
// if |before_052|, as saved by 0.5.0 and 0.5.1.
inline XSocketStateReading TryReadXSocketState(ByteStream* source,
                                               bool before_052) {
  ByteStream stream(source->data(), source->data_length(), source->offset());
  bool flags_possible = true;
  const auto read_flag = [&stream, &flags_possible]() {
    const uint8_t value = stream.Read<uint8_t>();
    flags_possible &= value <= 1;
    return value == 1;
  };

  XSocketStateReading reading;
  XSocketState& s = reading.state;
  s.address_family = stream.Read<uint32_t>();
  s.type = stream.Read<uint32_t>();
  s.protocol = stream.Read<uint32_t>();
  if (!before_052) {
    s.vdp = read_flag();
  }
  s.secure = read_flag();
  s.bound = read_flag();
  s.bound_port = stream.Read<uint16_t>();
  if (!before_052) {
    s.host_bound_port = stream.Read<uint16_t>();
  }
  s.port_shifted = read_flag();
  if (!before_052) {
    s.broadcast = read_flag();
    s.listening = read_flag();
    s.connect_error = stream.Read<uint32_t>();
    s.shutdown_receive = read_flag();
    s.shutdown_send = read_flag();
  }
  s.non_blocking = read_flag();
  s.recv_timeout_ms = stream.Read<uint32_t>();
  s.send_timeout_ms = stream.Read<uint32_t>();
  s.last_error = stream.Read<uint32_t>();
  s.is_open = read_flag();
  s.event_select_handle = stream.Read<uint32_t>();
  s.event_select_flags = stream.Read<uint32_t>();
  s.packet_count = stream.Read<uint32_t>();
  reading.packets_offset = stream.offset();

  for (uint32_t i = 0; i < s.packet_count && stream.ok(); ++i) {
    stream.Advance(sizeof(uint32_t) + sizeof(uint16_t));
    stream.Advance(stream.Read<uint16_t>());
  }
  reading.possible = flags_possible && stream.ok();
  const uint32_t next = stream.Read<uint32_t>();
  reading.precedes_object =
      stream.ok() && next && next <= kLastSavedObjectType;
  return reading;
}

// Fills in what 0.5.0 and 0.5.1 kept another way, or did not save.
inline void ConvertXSocketStateBefore052(bool system_link,
                                         XSocketState* state) {
  constexpr uint32_t kDatagramType = 2;
  constexpr uint32_t kUdpProtocol = 17;
  constexpr uint32_t kVdpProtocol = 254;
  constexpr uint16_t kPrivilegedPorts = 1024;
  constexpr uint16_t kPortShift = 10000;

  if (state->protocol == kVdpProtocol) {
    state->vdp = true;
    state->protocol = kUdpProtocol;
  }
  // The port was the host's: for one below 1024, this much above the title's.
  // Out of there port_shifted is of a later bind, which failed.
  state->host_bound_port = state->bound_port;
  if (state->port_shifted && state->bound_port > kPortShift &&
      state->bound_port < kPortShift + kPrivilegedPorts) {
    state->bound_port -= kPortShift;
  }
  // Every UDP socket could broadcast with system link, without asking for it.
  state->broadcast = system_link && state->type == kDatagramType;
}

}  // namespace detail

// Reads the socket |stream| is at and leaves it at the packets, or fails the
// stream if there is no socket that can be read. 0.5.2 added fields without
// raising the version of the save state, so nothing in it tells which of the
// two layouts it has but the data. |system_link| is whether it is on.
inline bool ReadXSocketState(ByteStream* stream, bool system_link,
                             XSocketState* state) {
  const auto current = detail::TryReadXSocketState(stream, false);
  const auto before_052 = detail::TryReadXSocketState(stream, true);
  const bool is_before_052 =
      before_052.possible &&
      (!current.possible ||
       (before_052.precedes_object && !current.precedes_object));
  const auto& reading = is_before_052 ? before_052 : current;
  if (stream->has_error() || !reading.possible) {
    stream->set_error();
    return false;
  }
  stream->set_offset(reading.packets_offset);
  *state = reading.state;
  if (is_before_052) {
    detail::ConvertXSocketStateBefore052(system_link, state);
  }
  return true;
}

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XSOCKET_STATE_H_
