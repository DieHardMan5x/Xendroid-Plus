// v0.6.0: the round trip to each P2P peer, in the status JSON the app shows the
// ping from. Both ends are the production manager over libjuice; the path
// between them is the test's, with a delay of its own.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "third_party/rapidjson/include/rapidjson/document.h"
#include "xenia/base/logging.h"
#include "xenia/kernel/net/nat_traversal.h"
#include "xenia/kernel/net/p2p_codec.h"

// A device has one manager. Two of them here are two devices.
#define private public
#include "xenia/kernel/net/p2p_manager.h"
#undef private

#include "xenia/kernel/net/p2p_manager.cc"

using namespace std::chrono_literals;
using xe::kernel::net::P2pManager;
namespace p2p = xe::kernel::systemlink::p2p;

namespace xe::logging {
bool ShouldLog(LogLevel, uint32_t) { return false; }
namespace internal {
std::pair<char*, size_t> GetThreadBuffer() {
  static thread_local char buffer[1024];
  return {buffer, sizeof(buffer)};
}
void AppendLogLine(LogLevel, const char, size_t) {}
}  // namespace internal
}  // namespace xe::logging

namespace xe::kernel::net {
// Not asked for: no case enables UPnP.
NatTraversalService& NatTraversalService::Instance() { std::abort(); }
void NatTraversalService::EnsureUpnpMappingAsync(
    uint16_t, const std::string&, const std::string&, const std::string&,
    std::function<void(bool, uint16_t)>, uint16_t) {}
}  // namespace xe::kernel::net

namespace {

int failures = 0;
#define CHECK(condition)                                                   \
  do {                                                                     \
    if (!(condition)) {                                                    \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition);    \
      ++failures;                                                          \
    }                                                                      \
  } while (0)

using Clock = std::chrono::steady_clock;

bool WaitFor(const std::function<bool()>& condition,
             std::chrono::milliseconds limit = 10s) {
  const auto end = Clock::now() + limit;
  while (!condition()) {
    if (Clock::now() > end) {
      return false;
    }
    std::this_thread::sleep_for(5ms);
  }
  return true;
}

sockaddr_in Loopback(uint16_t port) {
  sockaddr_in address = {};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(port);
  return address;
}

// A UDP socket of the test on 127.0.0.1.
class Socket {
 public:
  Socket() : socket_(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)) {
    const sockaddr_in any = Loopback(0);
    bind(socket_, reinterpret_cast<const sockaddr*>(&any), sizeof(any));
  }
  ~Socket() { p2p_close_socket(socket_); }

  uint16_t port() const {
    sockaddr_in name = {};
    socklen_t size = sizeof(name);
    getsockname(socket_, reinterpret_cast<sockaddr*>(&name), &size);
    return ntohs(name.sin_port);
  }
  void Send(uint16_t port, const std::vector<uint8_t>& data) {
    const sockaddr_in to = Loopback(port);
    sendto(socket_, reinterpret_cast<const char*>(data.data()),
           int(data.size()), 0, reinterpret_cast<const sockaddr*>(&to),
           sizeof(to));
  }
  // What has arrived, waiting up to |limit| for it.
  std::optional<std::vector<uint8_t>> Receive(std::chrono::milliseconds limit) {
    pollfd waiting = {};
    waiting.fd = socket_;
    waiting.events = POLLIN;
#ifdef _WIN32
    const int ready = WSAPoll(&waiting, 1, int(limit.count()));
#else
    const int ready = poll(&waiting, 1, int(limit.count()));
#endif
    if (ready <= 0) {
      return {};
    }
    std::vector<uint8_t> data(2048);
    const auto size =
        recvfrom(socket_, reinterpret_cast<char*>(data.data()),
                 int(data.size()), 0, nullptr, nullptr);
    if (size < 0) {
      return {};
    }
    data.resize(size_t(size));
    return data;
  }

 private:
  p2p_socket_t socket_;
};

// Stands between two peers, each of which sees the other at a port of this one.
// A datagram takes |delay| to go through.
class Path {
 public:
  explicit Path(std::chrono::milliseconds delay)
      : delay_(delay),
        to_client_([this] { Carry(host_side_, client_side_, client_port); }),
        to_host_([this] { Carry(client_side_, host_side_, host_port); }) {}
  ~Path() {
    stop_ = true;
    to_client_.join();
    to_host_.join();
  }

  // Where the client finds the host, and the host the client.
  uint16_t host_seen_at() const { return client_side_.port(); }
  uint16_t client_seen_at() const { return host_side_.port(); }

  // Where they really are. Nothing goes to one whose port isn't known yet.
  std::atomic<uint16_t> host_port = 0, client_port = 0;
  // A version from before the pings has an end here: it drops the kinds of
  // datagram it doesn't know.
  std::atomic<bool> drops_pings = false;
  std::atomic<int> pings = 0;

 private:
  // What arrives at |from| leaves from |to|.
  void Carry(Socket& from, Socket& to, const std::atomic<uint16_t>& port) {
    std::deque<std::pair<Clock::time_point, std::vector<uint8_t>>> on_the_way;
    while (!stop_) {
      while (!on_the_way.empty() && on_the_way.front().first <= Clock::now()) {
        if (port) {
          to.Send(port, on_the_way.front().second);
        }
        on_the_way.pop_front();
      }
      auto data = from.Receive(1ms);
      if (!data) {
        continue;
      }
      if (p2p::HasWireMagic(data->data(), data->size()) &&
          (*data)[4] > p2p::kKindHello) {
        ++pings;
        if (drops_pings) {
          continue;
        }
      }
      on_the_way.emplace_back(Clock::now() + delay_, std::move(*data));
    }
  }

  const std::chrono::milliseconds delay_;
  std::atomic<bool> stop_ = false;
  Socket host_side_, client_side_;
  std::thread to_client_, to_host_;
};

// The port the peer that made |invite| listens on.
uint16_t PortOf(const std::string& invite) {
  p2p::IceDescription description;
  if (p2p::DecodeInvite(invite, &description)) {
    for (const auto& candidate : description.candidates) {
      if (candidate.type == p2p::CandidateType::Host && !candidate.is_ipv6) {
        return candidate.port;
      }
    }
  }
  return 0;
}

// |invite| with 127.0.0.1:|port| as the only way to reach that peer.
std::string ReachableAt(const std::string& invite, uint16_t port) {
  p2p::IceDescription description;
  if (!p2p::DecodeInvite(invite, &description)) {
    return {};
  }
  p2p::IceCandidate candidate;
  candidate.foundation = "1";
  candidate.component = 1;
  candidate.type = p2p::CandidateType::Host;
  candidate.ip = "127.0.0.1";
  candidate.port = port;
  candidate.priority =
      p2p::ComputeCandidatePriority(p2p::CandidateType::Host, false, 1, 0);
  description.candidates = {candidate};
  return p2p::EncodeInvite(description);
}

// No one answers there: the ports of the peers are all a case needs.
constexpr char kNoStun[] = "127.0.0.1:9";
// No one is reached there. It puts the port into the invites.
constexpr char kSomeAddress[] = "192.0.2.1";

// Has |client| join |host| through |path|. Its address, 0 if it failed.
uint32_t Join(P2pManager& host, P2pManager& client, Path& path) {
  uint32_t address = 0;
  const std::string offer =
      host.CreateHostOffer(kNoStun, kSomeAddress, 0, 100, &address);
  path.host_port = PortOf(offer);
  const std::string answer =
      client.AcceptHostOffer(ReachableAt(offer, path.host_seen_at()), kNoStun,
                             kSomeAddress, 0, 100);
  path.client_port = PortOf(answer);
  if (!path.host_port || !path.client_port ||
      !host.ApplyPeerAnswer(ReachableAt(answer, path.client_seen_at()))) {
    return 0;
  }
  const bool joined = WaitFor([&] {
    const auto peers = host.GetPeers();
    return client.HasConnectedPeer() &&
           std::any_of(peers.begin(), peers.end(), [&](const auto& peer) {
             return peer.virtual_ip == address &&
                    peer.state == xe::kernel::net::P2pPeerState::Connected;
           });
  });
  return joined ? address : 0;
}

// What the status says of the peer at |address|, as the app reads it.
struct PeerStatus {
  std::string state;
  std::optional<int> rtt_ms;
};
std::optional<PeerStatus> StatusOf(const P2pManager& manager,
                                   uint32_t address) {
  rapidjson::Document status;
  status.Parse(manager.GetStatusJson().c_str());
  if (status.HasParseError() || !status["active"].GetBool()) {
    return {};
  }
  for (const auto& peer : status["peers"].GetArray()) {
    if (peer["virtual_ip"].GetString() != xe::kernel::net::FormatVirtualIp(address)) {
      continue;
    }
    PeerStatus result{peer["state"].GetString(), {}};
    if (peer.HasMember("rtt_ms")) {
      CHECK(peer["rtt_ms"].IsInt());
      result.rtt_ms = peer["rtt_ms"].GetInt();
    }
    return result;
  }
  return {};
}

// The round trip |manager| comes to know, asked for as often as in the menu.
int RoundTrip(const P2pManager& manager, uint32_t address) {
  std::optional<PeerStatus> status;
  WaitFor(
      [&] {
        status = StatusOf(manager, address);
        return status && status->rtt_ms;
      },
      5s);
  CHECK(status && status->state == "connected");
  return status && status->rtt_ms ? *status->rtt_ms : -1;
}

void TestEachPeerHasItsRoundTrip() {
  P2pManager host, quick, slow;
  Path short_path(0ms), long_path(40ms);
  const uint32_t quick_address = Join(host, quick, short_path);
  const uint32_t slow_address = Join(host, slow, long_path);
  CHECK(quick_address && slow_address);

  // There and back, with room for a busy machine.
  const int to_quick = RoundTrip(host, quick_address);
  const int to_slow = RoundTrip(host, slow_address);
  CHECK(to_quick >= 0 && to_quick < 60);
  CHECK(to_slow >= 80 && to_slow < 200);
  CHECK(to_slow > to_quick);
  const int from_quick = RoundTrip(quick, p2p::kHostVirtualIp);
  const int from_slow = RoundTrip(slow, p2p::kHostVirtualIp);
  CHECK(from_quick >= 0 && from_quick < 60);
  CHECK(from_slow >= 80 && from_slow < 200);

  // Who has left has none.
  CHECK(host.RemovePeer(slow_address));
  CHECK(!StatusOf(host, slow_address));
}

void TestPingsGoOutOnlyForTheStatus() {
  P2pManager host, client;
  Path path(0ms);
  const uint32_t address = Join(host, client, path);
  CHECK(address);
  std::this_thread::sleep_for(1200ms);
  CHECK(path.pings == 0);

  // One a second and its answer, however often the status is read.
  const auto start = Clock::now();
  while (Clock::now() - start < 1500ms) {
    host.GetStatusJson();
    std::this_thread::sleep_for(5ms);
  }
  CHECK(path.pings >= 3 && path.pings <= 4);
}

// What a title gets, and from a peer that has no answer to a ping.
void TestPeerOfAVersionBefore() {
  P2pManager host, client;
  Path path(0ms);
  path.drops_pings = true;
  const uint32_t address = Join(host, client, path);
  CHECK(address);
  Socket game;
  host.RegisterSocket(game.port());

  const auto start = Clock::now();
  while (Clock::now() - start < 1300ms) {
    const auto status = StatusOf(host, address);
    CHECK(status && status->state == "connected" && !status->rtt_ms);
    std::this_thread::sleep_for(50ms);
  }
  CHECK(path.pings >= 2);

  // The pings themselves never get to a title: only this does.
  path.drops_pings = false;
  CHECK(RoundTrip(host, address) >= 0);
  CHECK(RoundTrip(client, p2p::kHostVirtualIp) >= 0);
  const uint8_t data[] = {'g', 'a', 'm', 'e'};
  CHECK(client.SendPacket(p2p::kHostVirtualIp, 1234, game.port(), data,
                          sizeof(data), false));
  const auto received = game.Receive(5s);
  p2p::LoopbackPacket packet;
  CHECK(received && p2p::DecodeLoopbackPacket(received->data(),
                                              received->size(), &packet));
  CHECK(packet.src_ipv4 == address && packet.src_port == 1234);
  CHECK(packet.payload_len == sizeof(data) &&
        !std::memcmp(packet.payload, data, sizeof(data)));
  CHECK(!game.Receive(50ms));
}

// The peer is another machine: it may send anything.
void TestPongsOfNoPing() {
  P2pManager host, client;
  Path path(0ms);
  const uint32_t address = Join(host, client, path);
  CHECK(address);
  const auto send = [&](const std::vector<uint8_t>& payload) {
    const auto pong = p2p::EncodeWirePacket(p2p::kKindPong, 0, 0, 0,
                                            payload.data(), payload.size());
    host.HandleReceivedWire(host.peers_.front().get(), pong.data(),
                            pong.size());
  };
  send({});
  send({1, 2, 3});
  send(std::vector<uint8_t>(8, 0xFF));
  send(std::vector<uint8_t>(8, 0x00));
  send(std::vector<uint8_t>(p2p::kMaxPayload, 0x11));
  CHECK(!host.GetPeers().front().rtt_ms);
  const int rtt = RoundTrip(host, address);
  CHECK(rtt >= 0 && rtt < 60);
}

void TestRoundTripOverTime() {
  using xe::kernel::net::P2pRoundTrip;
  constexpr uint64_t kSecond = 1'000'000;
  constexpr uint64_t kStart = 50 * kSecond;
  P2pRoundTrip round_trip;
  CHECK(!round_trip.Milliseconds(kStart));
  CHECK(round_trip.TakeTurn(kStart));
  CHECK(!round_trip.TakeTurn(kStart));
  CHECK(!round_trip.TakeTurn(kStart + kSecond - 1));
  CHECK(round_trip.TakeTurn(kStart + kSecond));

  // Rounded, and an answer that took longer than the next ping still counts.
  round_trip.OnPong(kStart, kStart + 20'499);
  CHECK(round_trip.Milliseconds(kStart + 30'000) == 20);
  round_trip.OnPong(kStart, kStart + 20'500);
  CHECK(round_trip.Milliseconds(kStart + 30'000) == 21);
  round_trip.OnPong(kStart, kStart + 1'700'000);
  CHECK(round_trip.Milliseconds(kStart + 1'700'000) == 1700);
  round_trip.OnPong(kStart + kSecond, kStart + kSecond);
  CHECK(round_trip.Milliseconds(kStart + kSecond) == 0);

  // It is gone once the peer stops answering, and back when it does again.
  const uint64_t last = kStart + 2 * kSecond;
  round_trip.OnPong(last - 7'000, last);
  CHECK(round_trip.Milliseconds(last + P2pRoundTrip::kValidFor) == 7);
  CHECK(!round_trip.Milliseconds(last + P2pRoundTrip::kValidFor + 1));
  const uint64_t back = last + 60 * kSecond;
  CHECK(round_trip.TakeTurn(back));
  round_trip.OnPong(back, back + 9'000);
  CHECK(round_trip.Milliseconds(back + 9'000) == 9);

  // Stamps we never sent leave the last answer as it is.
  for (const uint64_t stamp : {back + kSecond, uint64_t{0}, UINT64_MAX}) {
    round_trip.OnPong(stamp, back + 10'000);
    CHECK(round_trip.Milliseconds(back + 10'000) == 9);
  }
}

}  // namespace

int main() {
#ifdef _WIN32
  WSADATA data;
  WSAStartup(MAKEWORD(2, 2), &data);
#endif
  TestRoundTripOverTime();
  TestEachPeerHasItsRoundTrip();
  TestPingsGoOutOnlyForTheStatus();
  TestPeerOfAVersionBefore();
  TestPongsOfNoPing();
  if (failures) {
    std::fprintf(stderr, "falhas: %d\n", failures);
    return 1;
  }
  std::printf("v060_p2p_rtt_test: PASS\n");
  return 0;
}
