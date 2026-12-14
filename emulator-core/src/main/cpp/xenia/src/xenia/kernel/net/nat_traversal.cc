/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/net/nat_traversal.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <sstream>
#include <thread>

#include "xenia/base/logging.h"
#include "xenia/kernel/net/p2p_codec.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using punch_socket_t = SOCKET;
constexpr punch_socket_t kInvalidPunchSocket = INVALID_SOCKET;
#define punch_close_socket closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using punch_socket_t = int;
constexpr punch_socket_t kInvalidPunchSocket = -1;
#define punch_close_socket close
#endif

namespace xe {
namespace kernel {
namespace net {

namespace {

constexpr uint8_t kPunchPacket[4] = {'X', 'D', 'P', 'N'};

}  // namespace

NatTraversalService& NatTraversalService::Instance() {
  static NatTraversalService instance;
  return instance;
}

NatTraversalService::~NatTraversalService() { Shutdown(); }

void NatTraversalService::SetPortOffset(int32_t offset) {
  std::lock_guard<std::mutex> lock(mutex_);
  port_offset_ = systemlink::p2p::ClampPortOffset(offset);
}

uint16_t NatTraversalService::PortOffset() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return port_offset_;
}

uint16_t NatTraversalService::TranslateGuestPort(uint16_t guest_port) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return systemlink::p2p::ApplyPortOffset(guest_port, port_offset_);
}

uint16_t NatTraversalService::TranslateHostPort(uint16_t host_port) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return systemlink::p2p::ReversePortOffset(host_port, port_offset_);
}

stun::ProbeResult NatTraversalService::ProbeNat(
    const std::string& primary_server, int timeout_ms) {
  const stun::ProbeResult res = stun::Probe(
      primary_server.empty() ? std::string(stun::kDefaultPrimaryServer)
                             : primary_server,
      stun::kDefaultSecondaryServer, stun::kDefaultFallbackServer, timeout_ms);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    last_stun_ = res;
    has_stun_ = true;
  }
  XELOGI("NAT: STUN probe nat_type={} rtt={}ms v4={} v6={}",
         stun::NatTypeName(res.nat_type), res.rtt_ms,
         res.primary_v4.valid ? res.primary_v4.ip : "-",
         res.primary_v6.valid ? res.primary_v6.ip : "-");
  return res;
}

stun::ProbeResult NatTraversalService::LastStunResult() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return last_stun_;
}

bool NatTraversalService::EnsureUpnpMapping(
    uint16_t internal_port, const std::string& local_v4,
    const std::string& local_v6, const std::string& protocol,
    uint16_t* mapped_external_port_out) {
  if (internal_port == 0) {
    return false;
  }
  uint16_t offset = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    offset = port_offset_;
  }
  if (!local_v6.empty()) {
    upnp_.SetLocalIpv6(local_v6);
  }
  if (upnp_.status() == IgdStatus::NotSearched ||
      upnp_.status() == IgdStatus::NoIgd) {
    if (!upnp_.Discover(local_v4, 2000)) {
      return false;
    }
  }
  const uint32_t pref = static_cast<uint32_t>(internal_port) + offset;
  const uint16_t preferred_ext =
      (pref > 0 && pref <= 65535u) ? static_cast<uint16_t>(pref) : internal_port;
  const bool ok = upnp_.AddPortMapping(internal_port, preferred_ext, protocol,
                                       "Xendroid System Link",
                                       mapped_external_port_out);
  if (ok) {
    std::lock_guard<std::mutex> lock(mutex_);
    has_upnp_mapping_ = true;
  }
  return ok;
}

bool NatTraversalService::RemoveUpnpMapping(uint16_t external_port,
                                            const std::string& protocol) {
  return upnp_.RemovePortMapping(external_port, protocol);
}

bool NatTraversalService::UpnpMapped() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return has_upnp_mapping_ && !upnp_.mappings().empty();
}

IgdStatus NatTraversalService::UpnpIgdStatus() const {
  return upnp_.status();
}

std::string NatTraversalService::UpnpWanAddress() const {
  return upnp_.wan_address();
}

int NatTraversalService::XboxLiveNatType() const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (has_upnp_mapping_ && upnp_.is_connected() && !upnp_.mappings().empty()) {
    return static_cast<int>(XboxNatLevel::Open);
  }
  if (has_stun_) {
    return stun::NatTypeToXboxLive(last_stun_.nat_type);
  }
  return static_cast<int>(XboxNatLevel::Moderate);
}

bool NatTraversalService::SendHolePunchBurst(const std::string& peer_ip,
                                               uint16_t peer_port,
                                               intptr_t sock_fd, int bursts,
                                               int interval_ms) {
  if (peer_ip.empty() || peer_port == 0) {
    return false;
  }
  bursts = std::clamp(bursts, 1, 16);
  interval_ms = std::clamp(interval_ms, 0, 1000);

  sockaddr_storage dst = {};
  socklen_t dst_len = 0;
  int af = AF_INET;

  in_addr v4 = {};
  in6_addr v6 = {};
  if (inet_pton(AF_INET, peer_ip.c_str(), &v4) == 1) {
    auto* sin = reinterpret_cast<sockaddr_in*>(&dst);
    sin->sin_family = AF_INET;
    sin->sin_addr = v4;
    sin->sin_port = htons(peer_port);
    dst_len = sizeof(sockaddr_in);
    af = AF_INET;
  } else if (inet_pton(AF_INET6, peer_ip.c_str(), &v6) == 1) {
    auto* sin6 = reinterpret_cast<sockaddr_in6*>(&dst);
    sin6->sin6_family = AF_INET6;
    sin6->sin6_addr = v6;
    sin6->sin6_port = htons(peer_port);
    dst_len = sizeof(sockaddr_in6);
    af = AF_INET6;
  } else {
    return false;
  }

  bool own_sock = false;
  punch_socket_t s = static_cast<punch_socket_t>(sock_fd);
  if (sock_fd < 0 || s == kInvalidPunchSocket) {
    s = socket(af, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kInvalidPunchSocket) {
      return false;
    }
    own_sock = true;
  }

  bool any_sent = false;
  for (int i = 0; i < bursts; ++i) {
    const auto sent =
        sendto(s, reinterpret_cast<const char*>(kPunchPacket),
               sizeof(kPunchPacket), 0,
               reinterpret_cast<const sockaddr*>(&dst), dst_len);
    if (sent >= 0 && static_cast<size_t>(sent) == sizeof(kPunchPacket)) {
      any_sent = true;
    }
    if (i + 1 < bursts && interval_ms > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms));
    }
  }

  if (own_sock) {
    punch_close_socket(s);
  }
  return any_sent;
}

bool NatTraversalService::SendHolePunchBurst(uint32_t peer_ipv4_host_order,
                                               uint16_t peer_port,
                                               intptr_t sock_fd, int bursts,
                                               int interval_ms) {
  if (peer_ipv4_host_order == 0 || peer_port == 0) {
    return false;
  }
  in_addr addr = {};
  addr.s_addr = htonl(peer_ipv4_host_order);
  char buf[INET_ADDRSTRLEN] = {};
  if (!inet_ntop(AF_INET, &addr, buf, sizeof(buf))) {
    return false;
  }
  return SendHolePunchBurst(std::string(buf), peer_port, sock_fd, bursts,
                            interval_ms);
}

std::string NatTraversalService::GetStatusJson() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::ostringstream ss;
  ss << "{";
  ss << "\"port_offset\":" << port_offset_ << ",";
  ss << "\"xbox_nat\":"
     << ((has_upnp_mapping_ && upnp_.is_connected() && !upnp_.mappings().empty())
             ? static_cast<int>(XboxNatLevel::Open)
             : (has_stun_ ? stun::NatTypeToXboxLive(last_stun_.nat_type)
                          : static_cast<int>(XboxNatLevel::Moderate)))
     << ",";
  ss << "\"upnp_status\":\"" << IgdStatusName(upnp_.status()) << "\",";
  ss << "\"upnp_double_nat\":" << (upnp_.is_double_nat() ? "true" : "false")
     << ",";
  ss << "\"upnp_mappings\":" << upnp_.mappings().size() << ",";
  ss << "\"stun\":" << last_stun_.ToJson();
  ss << "}";
  return ss.str();
}

void NatTraversalService::Shutdown() {
  upnp_.Shutdown();
  std::lock_guard<std::mutex> lock(mutex_);
  has_upnp_mapping_ = false;
}

}  // namespace net
}  // namespace kernel
}  // namespace xe
