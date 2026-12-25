#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
using test_sock_t = SOCKET;
constexpr test_sock_t kInvalidTestSock = INVALID_SOCKET;
inline void CloseTestSock(test_sock_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using test_sock_t = int;
constexpr test_sock_t kInvalidTestSock = -1;
inline void CloseTestSock(test_sock_t s) { close(s); }
#endif

#include "xenia/kernel/net/netplay_session_routing.h"

namespace {

test_sock_t BindLoopbackUdp(uint16_t* out_port) {
  test_sock_t sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  assert(sock != kInvalidTestSock);

#ifdef _WIN32
  DWORD timeout_ms = 5000;
  setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO,
             reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
  // Disable ICMP Port Unreachable -> WSAECONNRESET on subsequent recvfrom.
  BOOL new_behavior = FALSE;
  DWORD bytes_returned = 0;
  WSAIoctl(sock, SIO_UDP_CONNRESET, &new_behavior, sizeof(new_behavior),
           nullptr, 0, &bytes_returned, nullptr, nullptr);
#else
  struct timeval tv {};
  tv.tv_sec = 5;
  tv.tv_usec = 0;
  setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(0);
  const int rc =
      bind(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
  assert(rc == 0);

  sockaddr_in bound{};
  socklen_t len = sizeof(bound);
  const int gn =
      getsockname(sock, reinterpret_cast<sockaddr*>(&bound), &len);
  assert(gn == 0);
  *out_port = ntohs(bound.sin_port);
  assert(*out_port != 0);
  return sock;
}

void SendLoopbackUdp(test_sock_t sock, uint16_t dest_port, const uint8_t* data,
                     size_t len) {
  sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  dst.sin_port = htons(dest_port);
  const int sent = sendto(sock, reinterpret_cast<const char*>(data),
                          static_cast<int>(len), 0,
                          reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
  assert(sent == static_cast<int>(len));
}

int RecvLoopbackUdp(test_sock_t sock, uint8_t* buf, size_t cap,
                    uint16_t* out_src_port) {
  for (int attempt = 0; attempt < 4; ++attempt) {
    sockaddr_in src{};
    socklen_t slen = sizeof(src);
    const int got =
        recvfrom(sock, reinterpret_cast<char*>(buf), static_cast<int>(cap), 0,
                 reinterpret_cast<sockaddr*>(&src), &slen);
    if (got >= 0) {
      if (out_src_port) {
        *out_src_port = ntohs(src.sin_port);
      }
      return got;
    }
#ifdef _WIN32
    if (WSAGetLastError() == WSAECONNRESET) {
      continue;
    }
#endif
    break;
  }
  return -1;
}

void TestSearchResultsLayout() {
  using xe::kernel::net::ComputeSearchResultsLayout;
  // XSESSION_SEARCHRESULT_HEADER and XSESSION_SEARCHRESULT, as xnet.h asserts.
  constexpr uint32_t kHeader = 0x8;
  constexpr uint32_t kResult = 0x5C;

  // Null address or undersized buffer -> empty layout.
  assert(ComputeSearchResultsLayout(0, 1024, kHeader, kResult).max_results ==
         0);
  assert(ComputeSearchResultsLayout(0x82001000u, kHeader, kHeader, kResult)
             .max_results == 0);
  assert(ComputeSearchResultsLayout(0x82001000u, kHeader + kResult - 1, kHeader,
                                    kResult)
             .max_results == 0);
  assert(ComputeSearchResultsLayout(0x82001000u, 1024, kHeader, 0)
             .max_results == 0);

  // Overflow guard: header_size + result_entry_size wrapping 32-bit uint.
  assert(ComputeSearchResultsLayout(0x82001000u, 100, 8, 0xFFFFFFFCu)
             .max_results == 0);

  const auto layout = ComputeSearchResultsLayout(
      0x82001000u, kHeader + 3 * kResult, kHeader, kResult);
  assert(layout.max_results == 3);
  assert(layout.results_guest_addr == 0x82001008u);
}

void TestUpnpMappingPlan() {
  using xe::kernel::net::ComputeUpnpMappingPlan;

  // Xbox Live privileged port 1000 shifted to 11000 (offset 0) -> 2 mappings.
  const auto live_no_offset = ComputeUpnpMappingPlan(1000, 11000, 0, true);
  assert(live_no_offset.size() == 2);
  assert(live_no_offset[0].internal_port == 11000);
  assert(live_no_offset[0].external_port == 11000);
  assert(live_no_offset[1].internal_port == 11000);
  assert(live_no_offset[1].external_port == 1000);

  // With port offset 500: bound_host_port=11500, no double offset on primary,
  // cross-play exposes external 1500 -> internal 11500.
  const auto live_offset = ComputeUpnpMappingPlan(1000, 11500, 500, true);
  assert(live_offset.size() == 2);
  assert(live_offset[0].internal_port == 11500);
  assert(live_offset[0].external_port == 11500);
  assert(live_offset[1].internal_port == 11500);
  assert(live_offset[1].external_port == 1500);

  // Non-Xbox Live mode or unshifted port -> single exact 1:1 mapping.
  const auto non_live = ComputeUpnpMappingPlan(1000, 11000, 0, false);
  assert(non_live.size() == 1);
  assert(non_live[0].internal_port == 11000);
  assert(non_live[0].external_port == 11000);

  const auto high_port = ComputeUpnpMappingPlan(3074, 3074, 0, true);
  assert(high_port.size() == 1);
  assert(high_port[0].external_port == 3074);
}

void TestXboxLiveSendPlanAndInboundPort() {
  using xe::kernel::net::ComputeXboxLiveSendPlan;
  using xe::kernel::net::TranslateXboxLiveInboundPort;

  // First 8 dual sends try both mapped 11000 and unshifted 1000.
  for (uint32_t i = 0; i < 8; ++i) {
    const auto p = ComputeXboxLiveSendPlan(1000, 11000, 0, i);
    assert(p.is_dual_send);
    assert(p.primary_port == 11000);
    assert(p.secondary_port == 1000);
  }
  // 9th send caps dual-send mirror and stays on primary_port.
  const auto capped = ComputeXboxLiveSendPlan(1000, 11000, 0, 8);
  assert(!capped.is_dual_send);
  assert(capped.primary_port == 11000);
  assert(capped.secondary_port == 0);

  // Learned peer port immediately locks unicast even if prior_dual_sends == 0.
  const auto locked_pc = ComputeXboxLiveSendPlan(1000, 11000, 1000, 0);
  assert(!locked_pc.is_dual_send);
  assert(locked_pc.primary_port == 1000);
  assert(locked_pc.secondary_port == 0);

  const auto locked_android = ComputeXboxLiveSendPlan(1000, 11000, 11000, 2);
  assert(!locked_android.is_dual_send);
  assert(locked_android.primary_port == 11000);

  // Port 3074 without offset never dual-sends.
  const auto standard = ComputeXboxLiveSendPlan(3074, 3074, 0, 0);
  assert(!standard.is_dual_send);
  assert(standard.primary_port == 3074);

  // Inbound port reverse translation.
  assert(TranslateXboxLiveInboundPort(36000, 3074) == 3074);
  assert(TranslateXboxLiveInboundPort(11000, 0) == 1000);
  assert(TranslateXboxLiveInboundPort(10000, 0) == 10000);  // Never 0.
  assert(TranslateXboxLiveInboundPort(1000, 0) == 1000);
  assert(TranslateXboxLiveInboundPort(3074, 0) == 3074);
}

void TestHostIpAndHairpin() {
  using xe::kernel::net::ResolveBestSessionHostIp;
  using xe::kernel::net::ShouldPreferLanHairpinIp;

  assert(ResolveBestSessionHostIp("203.0.113.10", "198.51.100.2", "", "") ==
         "203.0.113.10");
  assert(ResolveBestSessionHostIp("0.0.0.0", "198.51.100.2", "198.51.100.3",
                                  "192.168.1.50") == "198.51.100.2");
  assert(ResolveBestSessionHostIp("127.0.0.1", "0.0.0.0", "198.51.100.3",
                                  "192.168.1.50") == "198.51.100.3");
  assert(ResolveBestSessionHostIp("", "169.254.1.2", "", "192.168.1.50") ==
         "192.168.1.50");
  assert(ResolveBestSessionHostIp("", "", "", "") == "0.0.0.0");

  // Same Wi-Fi NAT hairpin avoidance.
  const uint32_t pub = 0xCB00710Au;
  const uint32_t self_lan = 0xC0A8010Au;
  const uint32_t peer_lan = 0xC0A80114u;
  assert(ShouldPreferLanHairpinIp(pub, pub, self_lan, peer_lan));
  assert(!ShouldPreferLanHairpinIp(pub, pub + 1, self_lan, peer_lan));
  assert(!ShouldPreferLanHairpinIp(pub, pub, self_lan, self_lan));
  assert(!ShouldPreferLanHairpinIp(pub, pub, self_lan, 0x7F000001u));
  assert(!ShouldPreferLanHairpinIp(pub, pub, self_lan, pub));
}

void TestLoopbackUdpDualSendAndLearningE2E() {
  using xe::kernel::net::ComputeXboxLiveSendPlan;
  using xe::kernel::net::TranslateXboxLiveInboundPort;

  // Scenario 1: Android <-> Android bidirectional exchange over OS UDP sockets.
  uint16_t port_host = 0;
  uint16_t port_client = 0;
  test_sock_t sock_host = BindLoopbackUdp(&port_host);
  test_sock_t sock_client = BindLoopbackUdp(&port_client);

  const uint8_t keepalive[4] = {'X', 'D', 'P', 'N'};
  SendLoopbackUdp(sock_client, port_host, keepalive, sizeof(keepalive));

  uint8_t buf[64] = {};
  uint16_t seen_src_on_host = 0;
  const int r1 = RecvLoopbackUdp(sock_host, buf, sizeof(buf), &seen_src_on_host);
  assert(r1 == 4);
  assert(std::memcmp(buf, keepalive, 4) == 0);
  assert(seen_src_on_host == port_client);

  // Host replies after learning peer port -> locks directly onto port_client.
  const auto host_reply_plan = ComputeXboxLiveSendPlan(
      1000, /*mapped=*/port_client, /*learned=*/seen_src_on_host, 0);
  assert(!host_reply_plan.is_dual_send);
  assert(host_reply_plan.primary_port == port_client);

  const uint8_t join_pkt[] = {'J', 'O', 'I', 'N', '_', 'O', 'K'};
  SendLoopbackUdp(sock_host, host_reply_plan.primary_port, join_pkt,
                  sizeof(join_pkt));

  uint16_t seen_src_on_client = 0;
  const int r2 =
      RecvLoopbackUdp(sock_client, buf, sizeof(buf), &seen_src_on_client);
  assert(r2 == static_cast<int>(sizeof(join_pkt)));
  assert(std::memcmp(buf, join_pkt, sizeof(join_pkt)) == 0);
  assert(seen_src_on_client == port_host);
  assert(TranslateXboxLiveInboundPort(11000, 0) == 1000);

  CloseTestSock(sock_host);
  CloseTestSock(sock_client);

  // Scenario 2: PC (unshifted) <-> Android (shifted dual-send fallback).
  // Android sends dual packets to unresponding shifted port + live PC port.
  uint16_t pc_port = 0;
  uint16_t dead_port = 0;
  uint16_t android_port = 0;
  test_sock_t sock_pc = BindLoopbackUdp(&pc_port);
  test_sock_t sock_dead = BindLoopbackUdp(&dead_port);
  CloseTestSock(sock_dead);  // Ensure shifted primary has no listener.
  test_sock_t sock_android = BindLoopbackUdp(&android_port);

  const auto android_plan = ComputeXboxLiveSendPlan(
      /*guest=*/pc_port, /*mapped=*/dead_port, /*learned=*/0,
      /*prior_dual_sends=*/0);
  assert(android_plan.is_dual_send);
  assert(android_plan.primary_port == dead_port);
  assert(android_plan.secondary_port == pc_port);

  const uint8_t probe_msg[] = {'H', 'E', 'L', 'L', 'O'};
  SendLoopbackUdp(sock_android, android_plan.primary_port, probe_msg,
                  sizeof(probe_msg));
  SendLoopbackUdp(sock_android, android_plan.secondary_port, probe_msg,
                  sizeof(probe_msg));

  uint16_t pc_seen_src = 0;
  const int r3 = RecvLoopbackUdp(sock_pc, buf, sizeof(buf), &pc_seen_src);
  assert(r3 == static_cast<int>(sizeof(probe_msg)));
  assert(pc_seen_src == android_port);

  // PC replies with XDPN; Android learns pc_port and locks unicast.
  SendLoopbackUdp(sock_pc, pc_seen_src, keepalive, sizeof(keepalive));
  uint16_t learned_pc_port = 0;
  const int r4 =
      RecvLoopbackUdp(sock_android, buf, sizeof(buf), &learned_pc_port);
  assert(r4 == 4);
  assert(learned_pc_port == pc_port);

  const auto locked_plan = ComputeXboxLiveSendPlan(
      /*guest=*/pc_port, /*mapped=*/dead_port, /*learned=*/learned_pc_port, 1);
  assert(!locked_plan.is_dual_send);
  assert(locked_plan.primary_port == pc_port);

  CloseTestSock(sock_pc);
  CloseTestSock(sock_android);
}

std::string ReadSourceText(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  assert(in.is_open());
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void TestProductionSourceContracts(const std::filesystem::path& cpp_root) {
  const auto kernel = cpp_root / "xenia" / "src" / "xenia" / "kernel";

  // 1. SEARCH_RESULTS 64-bit host pointer struct must stay gone.
  const std::string xnet_h = ReadSourceText(kernel / "xnet.h");
  assert(xnet_h.find("struct SEARCH_RESULTS") == std::string::npos);

  const std::string xgi_app =
      ReadSourceText(kernel / "xam" / "apps" / "xgi_app.cc");
  assert(xgi_app.find("SEARCH_RESULTS*") == std::string::npos);
  assert(xgi_app.find("XSESSION_SEARCHRESULT_HEADER*") != std::string::npos);

  // 2. XSession: immediate SessionPropertiesSet(created_session_id, owner_xuid)
  //    dispatch. v060_live_sessions_test runs the search itself.
  const std::string xsession = ReadSourceText(kernel / "xsession.cc");
  assert(xsession.find("xbox_live_api->SessionPropertiesSet(created_session_id, owner_xuid)") !=
         std::string::npos);
  assert(xsession.find("XSESSION_SEARCHRESULT_HEADER*") != std::string::npos);

  // 3. XLiveAPI: no uncommented assert_always(), SessionPropertiesSet has
  //    GAME_TYPE/GAME_MODE contexts, ResolvePublicIpString present, prejoin {:016x}.
  const std::string xlive = ReadSourceText(kernel / "XLiveAPI.cpp");
  size_t pos = 0;
  while ((pos = xlive.find("assert_always()", pos)) != std::string::npos) {
    const size_t line_start = xlive.rfind('\n', pos);
    const std::string prefix =
        xlive.substr(line_start == std::string::npos ? 0 : line_start + 1,
                     pos - (line_start == std::string::npos ? 0 : line_start + 1));
    assert(prefix.find("//") != std::string::npos);
    pos += 15;
  }
  assert(xlive.find("XLiveAPI::ResolvePublicIpString()") != std::string::npos);
  assert(xlive.find("XCONTEXT_GAME_TYPE, XCONTEXT_GAME_MODE") != std::string::npos);
  assert(xlive.find("sessions/{:016x}/prejoin") != std::string::npos);

  // 4. NatTraversalService::EnsureUpnpMapping uses preferred_external_port
  //    directly without adding port_offset_ a second time.
  const std::string nat_cc = ReadSourceText(kernel / "net" / "nat_traversal.cc");
  const size_t ensure_pos = nat_cc.find("NatTraversalService::EnsureUpnpMapping(");
  const size_t remove_pos = nat_cc.find("NatTraversalService::RemoveUpnpMapping(");
  assert(ensure_pos != std::string::npos && remove_pos != std::string::npos);
  const std::string ensure_body = nat_cc.substr(ensure_pos, remove_pos - ensure_pos);
  assert(ensure_body.find("port_offset_") == std::string::npos);
  assert(ensure_body.find("preferred_external_port") != std::string::npos);

  // 5. XSocket: no double HostPort+TranslateGuestPort in Bind/ResolveXboxLiveUdpSendPlan,
  //    TCP X_SOCK_STREAM never shifts via TranslateGuestPort, multi-port UPnP cleanup.
  const std::string xsocket_cc = ReadSourceText(kernel / "xsocket.cc");
  const size_t bind_pos = xsocket_cc.find("int XSocket::Bind(");
  const size_t bind_end = xsocket_cc.find("void XSocket::BindImplicitly(");
  assert(bind_pos != std::string::npos && bind_end != std::string::npos);
  const std::string bind_body = xsocket_cc.substr(bind_pos, bind_end - bind_pos);
  assert(bind_body.find("HostPort(") == std::string::npos);
  assert(bind_body.find("ComputeUpnpMappingPlan(") != std::string::npos);

  const size_t send_plan_pos =
      xsocket_cc.find("XSocket::ResolveXboxLiveUdpSendPlan(");
  const size_t routed_pos = xsocket_cc.find("bool XSocket::TrySendRoutedUdp(");
  assert(send_plan_pos != std::string::npos && routed_pos != std::string::npos);
  const std::string send_plan_body =
      xsocket_cc.substr(send_plan_pos, routed_pos - send_plan_pos);
  assert(send_plan_body.find("HostPort(") == std::string::npos);

  const size_t conn_pos = xsocket_cc.find("int XSocket::Connect(");
  assert(conn_pos != std::string::npos && bind_pos != std::string::npos);
  const std::string conn_body = xsocket_cc.substr(conn_pos, bind_pos - conn_pos);
  assert(conn_body.find("type_ == X_SOCK_DGRAM") != std::string::npos);
  assert(conn_body.find("GetMappedConnectPort(") != std::string::npos);

  // 6. xam_net.cc: hairpinning, CachePeerXnAddr, event_handle guard, clean NetDll_bind.
  const std::string xam_net = ReadSourceText(kernel / "xam" / "xam_net.cc");
  assert(xam_net.find("ShouldPreferLanHairpinIp(") != std::string::npos);
  assert(xam_net.find("CachePeerXnAddr(") != std::string::npos);
  assert(xam_net.find("qos->count > 0 && event_handle") != std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
  WSADATA wsa{};
  assert(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
#endif
  TestSearchResultsLayout();
  TestUpnpMappingPlan();
  TestXboxLiveSendPlanAndInboundPort();
  TestHostIpAndHairpin();
  TestLoopbackUdpDualSendAndLearningE2E();
  if (argc > 1) {
    TestProductionSourceContracts(argv[1]);
  }
#ifdef _WIN32
  WSACleanup();
#endif
  return 0;
}
