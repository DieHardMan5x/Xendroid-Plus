/**
 * Pure C++20 session routing, port translation, and UPnP planning helpers for
 * Xbox Live (Netplay) and System Link on Android.
 *
 * Kept free of heavy Xenia/NDK/JNI dependencies so host unit tests can compile
 * and exercise it directly with -Werror.
 */
#ifndef XENIA_KERNEL_NET_NETPLAY_SESSION_ROUTING_H_
#define XENIA_KERNEL_NET_NETPLAY_SESSION_ROUTING_H_

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace xe {
namespace kernel {
namespace net {

struct SearchResultsLayout {
  uint32_t max_results = 0;
  uint32_t results_guest_addr = 0;
};

inline SearchResultsLayout ComputeSearchResultsLayout(
    uint32_t header_guest_addr, uint32_t results_buffer_size,
    uint32_t header_size, uint32_t result_entry_size) {
  SearchResultsLayout layout;
  if (header_guest_addr == 0 || result_entry_size == 0 ||
      results_buffer_size < header_size ||
      (results_buffer_size - header_size) < result_entry_size) {
    return layout;
  }
  layout.max_results = (results_buffer_size - header_size) / result_entry_size;
  layout.results_guest_addr = header_guest_addr + header_size;
  return layout;
}

struct UpnpMappingSpec {
  uint16_t internal_port = 0;
  uint16_t external_port = 0;
};

inline std::vector<UpnpMappingSpec> ComputeUpnpMappingPlan(
    uint16_t guest_port, uint16_t bound_host_port, uint16_t port_offset,
    bool xbox_live_mode) {
  std::vector<UpnpMappingSpec> plan;
  if (bound_host_port == 0) {
    return plan;
  }
  // Map exact host-bound port without applying port_offset a second time.
  plan.push_back({bound_host_port, bound_host_port});

  // For Xbox Live cross-play (e.g. PC Xenia Canary sending to UDP 1000 while
  // Android binds unprivileged port 11000 + offset), also expose the canonical
  // guest port (+ offset) forwarding to bound_host_port.
  if (xbox_live_mode && guest_port != 0 && guest_port != bound_host_port) {
    const uint32_t ext_candidate =
        static_cast<uint32_t>(guest_port) + static_cast<uint32_t>(port_offset);
    if (ext_candidate > 0 && ext_candidate <= 65535u) {
      const uint16_t ext_port = static_cast<uint16_t>(ext_candidate);
      if (ext_port != bound_host_port) {
        plan.push_back({bound_host_port, ext_port});
      }
    }
  }
  return plan;
}

struct XboxLiveSendPlan {
  uint16_t primary_port = 0;
  uint16_t secondary_port = 0;
  bool is_dual_send = false;
};

inline XboxLiveSendPlan ComputeXboxLiveSendPlan(uint16_t guest_dest_port,
                                                uint16_t mapped_connect_port,
                                                uint16_t learned_peer_port,
                                                uint32_t prior_dual_sends,
                                                uint32_t max_dual_sends = 8) {
  XboxLiveSendPlan plan;
  if (guest_dest_port == 0) {
    return plan;
  }
  if (learned_peer_port != 0) {
    plan.primary_port = learned_peer_port;
    plan.secondary_port = 0;
    plan.is_dual_send = false;
    return plan;
  }
  if (mapped_connect_port != 0 && mapped_connect_port != guest_dest_port) {
    plan.primary_port = mapped_connect_port;
    if (prior_dual_sends < max_dual_sends) {
      plan.secondary_port = guest_dest_port;
      plan.is_dual_send = true;
    }
    return plan;
  }
  plan.primary_port = guest_dest_port;
  return plan;
}

inline uint16_t TranslateXboxLiveInboundPort(uint16_t actual_src_port,
                                             uint16_t reverse_mapped_port) {
  if (reverse_mapped_port != 0) {
    return reverse_mapped_port;
  }
  // Fallback when an unshifted/different-offset Android peer sends from the
  // default +10000 unprivileged range for Xbox privileged ports (1..1023).
  if (actual_src_port > 10000 && actual_src_port < 11024) {
    return static_cast<uint16_t>(actual_src_port - 10000);
  }
  return actual_src_port;
}

inline bool IsUsablePublicIp(std::string_view ip) {
  if (ip.empty() || ip == "0.0.0.0" || ip == "::") {
    return false;
  }
  if (ip.rfind("127.", 0) == 0 || ip.rfind("169.254.", 0) == 0) {
    return false;
  }
  return true;
}

inline std::string ResolveBestSessionHostIp(std::string_view server_whoami_ip,
                                            std::string_view stun_public_v4,
                                            std::string_view upnp_wan_ip,
                                            std::string_view local_adapter_ip) {
  if (IsUsablePublicIp(server_whoami_ip)) {
    return std::string(server_whoami_ip);
  }
  if (IsUsablePublicIp(stun_public_v4)) {
    return std::string(stun_public_v4);
  }
  if (IsUsablePublicIp(upnp_wan_ip)) {
    return std::string(upnp_wan_ip);
  }
  if (!local_adapter_ip.empty() && local_adapter_ip != "0.0.0.0" &&
      local_adapter_ip != "::" && local_adapter_ip.rfind("127.", 0) != 0) {
    return std::string(local_adapter_ip);
  }
  return "0.0.0.0";
}

// Two consoles behind one router. No peer passes yet: the server keeps only
// public addresses, so both of an Xbox Live XNADDR are the public one.
inline bool ShouldPreferLanHairpinIp(uint32_t self_public_ip_host,
                                     uint32_t peer_public_ip_host,
                                     uint32_t self_lan_ip_host,
                                     uint32_t peer_lan_ip_host) {
  if (self_public_ip_host == 0 || peer_public_ip_host == 0 ||
      self_public_ip_host != peer_public_ip_host) {
    return false;
  }
  if (peer_lan_ip_host == 0 || peer_lan_ip_host == peer_public_ip_host) {
    return false;
  }
  // Avoid routing to loopback (127.0.0.0/8) via hairpin logic.
  if ((peer_lan_ip_host & 0xFF000000u) == 0x7F000000u) {
    return false;
  }
  if (self_lan_ip_host != 0 && peer_lan_ip_host == self_lan_ip_host) {
    return false;
  }
  return true;
}

}  // namespace net
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_NET_NETPLAY_SESSION_ROUTING_H_
