// v0.6.0: datagram sockets a title connects. Their peer can answer from two
// ports, the title's own and the one a device without the low ports binds, or
// be reached through P2P or the relay, and the host's connect() knows a single
// address. XSocket and HostTransport are the production ones, over real sockets
// on the loopback network, and so are the peers.

#include "v060_kernel_export_host.h"

// These bring in the whole kernel. What xsocket.cc uses of them is below.
#define XENIA_KERNEL_XLIVEAPI_H_
#define XENIA_KERNEL_NET_NAT_TRAVERSAL_H_
#define XENIA_KERNEL_XAM_XAM_MODULE_H_
#define XENIA_KERNEL_XBOXKRNL_XBOXKRNL_THREADING_H_

#include <signal.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "v060_test_guest_memory.h"
#include "xenia/base/clock.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/net/p2p_codec.h"
#include "xenia/kernel/xnet.h"
#include "xenia/kernel/xsocket.h"
#include "xenia/kernel/xthread.h"

DEFINE_bool(upnp, false, "", "");
DEFINE_int32(network_mode, 0, "", "");

using namespace std::chrono_literals;

constexpr uint32_t kLoopback = 0x7F000001;

// Of the device whose call runs, which every call of Device sets: a peer has
// another port offset than the title.
std::atomic<uint16_t> port_offset = 0;
std::atomic<std::vector<uint32_t>*> consoles_heard = nullptr;

struct Network {
  xe::kernel::NETWORK_MODE mode = xe::kernel::XBOXLIVE;
  std::map<uint16_t, uint16_t> mapped_ports;

  bool system_link = false;
  std::vector<uint32_t> consoles;

  // P2P, whose datagrams come from a socket of the emulator.
  uint16_t p2p_injector_port = 0;
  struct P2pDatagram {
    uint32_t to;
    uint16_t from_port;
    uint16_t to_port;
    std::string data;
  };
  std::vector<P2pDatagram> p2p_sent;

  uint16_t relay_port = 0;

  // Where the packets that open a NAT went.
  std::vector<std::pair<uint32_t, uint16_t>> punched;
};
Network network;

std::mutex events_mutex;
std::map<uint32_t, int> events_set;

namespace xe::kernel {

class XLiveAPI {
 public:
  static NETWORK_MODE GetCurrentNetworkMode() { return network.mode; }
  uint16_t GetMappedConnectPort(uint16_t port) const {
    const auto it = network.mapped_ports.find(port);
    return it == network.mapped_ports.end() ? 0 : it->second;
  }
  uint16_t GetReverseMappedConnectPort(uint16_t port) const {
    for (const auto& [title_port, mapped] : network.mapped_ports) {
      if (mapped == port) {
        return title_port;
      }
    }
    return 0;
  }
  uint16_t GetMappedBindPort(uint16_t) const { return 0; }
  uint16_t GetReverseMappedBindPort(uint16_t) const { return 0; }
};

namespace net {
class NatTraversalService {
 public:
  static NatTraversalService& Instance() {
    static NatTraversalService instance;
    return instance;
  }
  uint16_t PortOffset() const { return port_offset; }
  uint16_t TranslateGuestPort(uint16_t port) const {
    return systemlink::p2p::ApplyPortOffset(port, port_offset);
  }
  bool SendHolePunchBurst(uint32_t address, uint16_t port, intptr_t, int, int) {
    network.punched.emplace_back(address, port);
    return true;
  }
  bool RemoveUpnpMapping(uint16_t, const std::string&) { return true; }
  void RemoveUpnpMappingAsync(uint16_t, const std::string&) {}
  void EnsureUpnpMappingAsync(uint16_t, const std::string&, const std::string&,
                              const std::string&,
                              std::function<void(bool, uint16_t)>, uint16_t) {}
};
}  // namespace net

namespace xboxkrnl {
uint32_t xeNtSetEvent(uint32_t handle, xe::be<uint32_t>*) {
  std::lock_guard<std::mutex> lock(events_mutex);
  ++events_set[handle];
  return 0;
}
uint32_t xeNtClearEvent(uint32_t handle) {
  std::lock_guard<std::mutex> lock(events_mutex);
  events_set[handle] = 0;
  return 0;
}
}  // namespace xboxkrnl

class SocketTable {
 public:
  template <typename T>
  std::vector<object_ref<T>> GetObjectsByType(XObject::Type) {
    std::vector<object_ref<T>> found;
    for (XSocket* socket : sockets) {
      found.push_back(retain_object<T>(socket));
    }
    return found;
  }
  template <typename T>
  object_ref<T> LookupObject(X_HANDLE) {
    return nullptr;
  }
  std::vector<XSocket*> sockets;
};

class KernelState {
 public:
  Memory* memory() const { return TestMemory(); }
  SocketTable* object_table() { return &object_table_; }
  XLiveAPI* GetXboxLiveAPI() { return &xbox_live_api_; }
  GuestScheduler* guest_scheduler() { return nullptr; }

 private:
  SocketTable object_table_;
  XLiveAPI xbox_live_api_;
};

}  // namespace xe::kernel

#include "xenia/base/byte_stream.cc"
#include "xenia/kernel/host_transport.cc"
#include "xenia/kernel/host_transport_posix.cc"
#include "xenia/kernel/xsocket.cc"

namespace xe {

uint64_t Clock::QueryHostUptimeMillis() { return 0; }

namespace kernel {

KernelState* kernel_state() {
  static KernelState state;
  return &state;
}

XObject::XObject(Type type) : XObject(nullptr, type) {}
XObject::XObject(KernelState* kernel_state, Type type, bool)
    : kernel_state_(kernel_state), pointer_ref_count_(1), type_(type) {}
XObject::~XObject() = default;
KernelState* XObject::kernel_state() const { return kernel_state_; }
void XObject::Retain() { ++pointer_ref_count_; }
void XObject::Release() { --pointer_ref_count_; }
bool XObject::SaveObject(ByteStream*) { return true; }
bool XObject::RestoreObject(ByteStream*) { return true; }
X_STATUS XObject::Wait(uint32_t, uint32_t, uint32_t, uint64_t*, bool) {
  return X_STATUS_UNSUCCESSFUL;
}

XThread* XThread::GetCurrentFiberThread() { return nullptr; }
bool GuestScheduler::enabled() { return false; }
void GuestScheduler::BlockCurrentThread(uint64_t, uint32_t, bool, bool) {}

std::optional<in_addr> GetBoundInterfaceAddress() { return std::nullopt; }
void* GetOptValueWithProperEndianness(void* value, uint32_t, uint32_t length) {
  void* const swapped = std::calloc(1, length);
  const uint32_t host = xe::load_and_swap<uint32_t>(value);
  std::memcpy(swapped, &host, sizeof(host));
  return swapped;
}

namespace systemlink {

bool Enabled() { return network.system_link; }
bool UpnpEnabled() { return false; }
bool P2pActive() { return Enabled() && network.p2p_injector_port; }
bool RelayActive() { return Enabled() && network.relay_port; }
uint32_t BroadcastAddress() { return 0xFFFFFFFF; }
bool IsBroadcast(uint32_t address) { return address == BroadcastAddress(); }
bool IsLocalAddress(uint32_t) { return false; }
std::vector<uint32_t> BroadcastPeers() { return {}; }
// As the real one does with an address outside the local network.
void Heard(uint32_t address) {
  if (Enabled()) {
    consoles_heard.load()->push_back(address);
  }
}
void Trace(bool, uint32_t, uint16_t, uint16_t, const uint8_t*, size_t) {}
bool IsConsole(uint32_t address) {
  return Enabled() &&
         (p2p::IsP2pSubnet(address) || relay::IsRelaySubnet(address) ||
          std::ranges::count(network.consoles, address) ||
          std::ranges::count(*consoles_heard.load(), address));
}
uint16_t HostPort(uint16_t port) {
  return p2p::ApplyPortOffset(port, port_offset);
}
uint16_t GuestPort(uint16_t port) {
  return p2p::ReversePortOffset(port, port_offset);
}
uint32_t RewriteBindAddress(uint32_t address) { return address; }

bool P2pShouldWrap(uint32_t address) {
  return P2pActive() && (IsBroadcast(address) || p2p::IsP2pSubnet(address));
}
bool P2pSendTo(uint32_t address, uint16_t from_port, uint16_t to_port,
               const uint8_t* data, size_t size) {
  network.p2p_sent.push_back(
      {address, from_port, to_port,
       std::string(reinterpret_cast<const char*>(data), size)});
  return true;
}
void P2pRegisterSocket(uint16_t) {}
void P2pUnregisterSocket(uint16_t) {}
bool UnwrapP2pLoopbackPacket(uint32_t address, uint16_t port,
                             const uint8_t* data, size_t size,
                             uint32_t* out_address, uint16_t* out_port,
                             const uint8_t** out_data, size_t* out_size) {
  p2p::LoopbackPacket packet;
  if (address != kLoopback || port != network.p2p_injector_port ||
      !p2p::DecodeLoopbackPacket(data, size, &packet)) {
    return false;
  }
  *out_address = packet.src_ipv4;
  *out_port = packet.src_port;
  *out_data = packet.payload;
  *out_size = packet.payload_len;
  return true;
}

bool RelayShouldWrap(uint32_t address) {
  return RelayActive() &&
         (IsBroadcast(address) || relay::IsRelaySubnet(address));
}
uint32_t RelayServerAddress() { return kLoopback; }
uint16_t RelayServerPort() { return network.relay_port; }
std::string RelayRoom() { return "ROOM"; }
void RelayRegisterSocket(uint64_t, uint16_t) {}
void RelayUnregisterSocket(uint64_t) {}

}  // namespace systemlink
}  // namespace kernel
}  // namespace xe

using namespace xe;
using namespace xe::kernel;

int failures = 0;
const char* current_case = "";
#define CHECK(condition)                                                    \
  do {                                                                      \
    if (!(condition)) {                                                     \
      ++failures;                                                           \
      std::fprintf(stderr, "FAIL %s, line %d: %s (last error %u)\n",        \
                   current_case, __LINE__, #condition,                      \
                   XSocket::XWSAGetLastError());                            \
    }                                                                       \
  } while (0)

// Titles use ports like these. The host has them with 100 more on the devices
// with that offset, as it has 10000 more for the ones below 1024.
constexpr uint16_t kPort = 23500;
constexpr uint16_t kOffset = 100;

XSOCKADDR_IN At(uint32_t address, uint16_t port) {
  XSOCKADDR_IN name = {};
  name.address_family = XSocket::X_AF_INET;
  name.address_port = port;
  name.address_ip.s_addr = htonl(address);
  return name;
}
bool Is(const XSOCKADDR_IN& name, uint32_t address, uint16_t port) {
  return name.address_family == XSocket::X_AF_INET &&
         ntohl(name.address_ip.s_addr) == address && name.address_port == port;
}

// A datagram socket of a title, on a device with a port offset.
class Device {
 public:
  explicit Device(uint16_t port_offset, bool blocking = false)
      : port_offset_(port_offset), socket_(kernel_state()) {
    CHECK(!socket_.Initialize(XSocket::X_AF_INET, XSocket::X_SOCK_DGRAM,
                              XSocket::X_IPPROTO_UDP));
    if (!blocking) {
      xe::be<uint32_t> on = 1;
      CHECK(!socket_.IOControl(X_FIONBIO, reinterpret_cast<uint32_t*>(&on)));
    }
  }

  // Its calls see the port offset and the sockets of its device.
  XSocket* operator->() {
    port_offset = port_offset_;
    consoles_heard = &heard_;
    kernel_state()->object_table()->sockets = {&socket_};
    return &socket_;
  }

  Device& Bind(uint16_t port, uint32_t address = 0) {
    const XSOCKADDR_IN name = At(address, port);
    CHECK((*this)->Bind(&name, sizeof(name)) == 0);
    return *this;
  }
  int Connect(uint32_t address, uint16_t port) {
    const XSOCKADDR_IN name = At(address, port);
    return (*this)->Connect(&name, sizeof(name));
  }
  int Disconnect() {
    const XSOCKADDR_IN none = {};  // AF_UNSPEC
    return (*this)->Connect(&none, sizeof(none));
  }

  int Send(std::string data) {
    return (*this)->Send(reinterpret_cast<uint8_t*>(data.data()),
                         uint32_t(data.size()), 0);
  }
  int SendTo(std::string data, uint32_t address, uint16_t port) {
    XSOCKADDR_IN name = At(address, port);
    return (*this)->SendTo(reinterpret_cast<uint8_t*>(data.data()),
                           uint32_t(data.size()), 0, &name, sizeof(name));
  }

  // What arrives within |patience|, or "" with the last error.
  std::string Recv(std::chrono::milliseconds patience = 2s) {
    return Receive(patience, [this](uint8_t* buffer, uint32_t size) {
      return (*this)->Recv(buffer, size, 0);
    });
  }
  std::string RecvFrom(XSOCKADDR_IN* from,
                       std::chrono::milliseconds patience = 2s) {
    return Receive(patience, [&](uint8_t* buffer, uint32_t size) {
      socklen_t from_size = sizeof(*from);
      return (*this)->RecvFrom(buffer, size, 0, from, &from_size);
    });
  }

  uint16_t LocalPort() {
    XSOCKADDR_IN name = {};
    socklen_t size = sizeof(name);
    return (*this)->GetSockName(&name, &size) == 0 ? name.address_port.get()
                                                   : uint16_t(0);
  }
  bool Peer(XSOCKADDR_IN* name) {
    *name = {};
    socklen_t size = sizeof(*name);
    return (*this)->GetPeerName(name, &size) == 0;
  }
  // The host has something for it, which may be for no one.
  bool Readable(std::chrono::microseconds patience) {
    return socket_.transport()->Select(false, long(patience.count())) == 1;
  }

  // The size of what arrives within 2 seconds, or the error.
  int RecvSize() {
    std::vector<uint8_t> buffer(buffer_size);
    return Retry(2s,
                 [&] { return (*this)->Recv(buffer.data(), buffer_size, 0); });
  }

  uint32_t buffer_size = 256;

 private:
  template <typename Fn>
  int Retry(std::chrono::milliseconds patience, Fn&& receive) {
    const auto deadline = std::chrono::steady_clock::now() + patience;
    for (;;) {
      const int size = receive();
      if (size >= 0 || XSocket::XWSAGetLastError() != X_WSAEWOULDBLOCK ||
          std::chrono::steady_clock::now() >= deadline) {
        return size;
      }
      std::this_thread::sleep_for(1ms);
    }
  }
  template <typename Fn>
  std::string Receive(std::chrono::milliseconds patience, Fn&& receive) {
    std::string data(buffer_size, '\0');
    const int size = Retry(patience, [&] {
      return receive(reinterpret_cast<uint8_t*>(data.data()), buffer_size);
    });
    data.resize(std::max(size, 0));
    return data;
  }

  uint16_t port_offset_;
  std::vector<uint32_t> heard_;
  XSocket socket_;
};

bool FailsWith(int result, uint32_t error) {
  return result == X_SOCKET_ERROR && XSocket::XWSAGetLastError() == error;
}

void Case(const char* name, const std::function<void()>& run) {
  current_case = name;
  network = {};
  ResetTestMemory();
  {
    std::lock_guard<std::mutex> lock(events_mutex);
    events_set.clear();
  }
  run();
}

// A PC, or any device that has the title's port as it is. With system link on
// too, hearing from it doesn't make it a console with a console's ports.
void TestPeerAtTheTitlesPort(bool system_link) {
  Device pc(0), shifted(kOffset), title(kOffset);
  pc.Bind(kPort);
  shifted.Bind(kPort);
  network.system_link = system_link;
  CHECK(title.Connect(kLoopback, kPort) == 0);
  const uint16_t port = title.LocalPort();
  CHECK(port != 0);

  // Nothing says which of the two ports it has yet.
  CHECK(title.Send("hello") == 5);
  XSOCKADDR_IN from;
  CHECK(pc.RecvFrom(&from) == "hello");
  CHECK(Is(from, kLoopback, port));
  CHECK(shifted.Recv() == "hello");

  CHECK(pc.SendTo("welcome", kLoopback, port) == 7);
  CHECK(title.Recv() == "welcome");
  CHECK(pc.SendTo("again", kLoopback, port) == 5);
  CHECK(title.RecvFrom(&from) == "again");
  CHECK(Is(from, kLoopback, kPort));

  // Its answers did.
  CHECK(title.Send("found") == 5);
  CHECK(title->SendTo(reinterpret_cast<uint8_t*>(const_cast<char*>("you")), 3,
                      0, nullptr, 0) == 3);
  CHECK(pc.Recv() == "found");
  CHECK(pc.Recv() == "you");
  CHECK(shifted.Recv(50ms) == "");
}

// A phone, which has it shifted.
void TestPeerAtTheShiftedPort(bool system_link) {
  Device pc(0), phone(kOffset), title(kOffset);
  pc.Bind(kPort);
  phone.Bind(kPort);
  network.system_link = system_link;
  CHECK(title.Connect(kLoopback, kPort) == 0);
  CHECK(title.Send("hello") == 5);
  XSOCKADDR_IN from;
  CHECK(phone.RecvFrom(&from) == "hello");
  CHECK(pc.Recv() == "hello");

  CHECK(phone.SendTo("welcome", kLoopback, from.address_port) == 7);
  CHECK(title.RecvFrom(&from) == "welcome");
  // The title sees the address it connected to.
  CHECK(Is(from, kLoopback, kPort));

  CHECK(title.Send("found") == 5);
  CHECK(phone.Recv() == "found");
  CHECK(pc.Recv(50ms) == "");
}

// A port the server maps to another.
void TestPeerAtTheMappedPort() {
  network.mapped_ports = {{kPort, kPort + 30}};
  Device pc(0), title(0);
  pc.Bind(kPort + 30);
  CHECK(title.Connect(kLoopback, kPort) == 0);
  CHECK(title.Send("hello") == 5);
  CHECK(pc.Recv() == "hello");
  CHECK(pc.SendTo("welcome", kLoopback, title.LocalPort()) == 7);
  XSOCKADDR_IN from;
  CHECK(title.RecvFrom(&from) == "welcome");
  CHECK(Is(from, kLoopback, kPort));
  CHECK(title.Peer(&from) && Is(from, kLoopback, kPort));
}

// The title only hears its peer, as after the host's connect().
void TestOthersAreNotHeard(uint16_t title_offset) {
  Device peer(0), neighbour(0), other(0), title(title_offset);
  peer.Bind(kPort, kLoopback);
  neighbour.Bind(kPort + 7);
  other.Bind(kPort, kLoopback + 1);
  title.Bind(kPort + 50);
  CHECK(title.Connect(kLoopback, kPort) == 0);
  const uint16_t port = kPort + 50 + title_offset;

  title.buffer_size = 16;
  CHECK(neighbour.SendTo("another port", kLoopback, port) == 12);
  CHECK(other.SendTo("another address", kLoopback, port) == 15);
  CHECK(other.SendTo("longer than the title's buffer", kLoopback, port) == 30);
  CHECK(title.Recv(50ms) == "");
  CHECK(XSocket::XWSAGetLastError() == X_WSAEWOULDBLOCK);

  CHECK(neighbour.SendTo("another port", kLoopback, port) == 12);
  CHECK(peer.SendTo("the peer", kLoopback, port) == 8);
  XSOCKADDR_IN from;
  CHECK(title.RecvFrom(&from) == "the peer");
  CHECK(Is(from, kLoopback, kPort));

  // An empty datagram is one too, and a long one fails as always.
  CHECK(peer.SendTo("", kLoopback, port) == 0);
  CHECK(peer.SendTo("longer than the title's buffer", kLoopback, port) == 30);
  CHECK(title.RecvSize() == 0);
  CHECK(FailsWith(title.RecvSize(), X_WSAEMSGSIZE));

  // Still free to send to anyone.
  CHECK(title.SendTo("hi", kLoopback, kPort + 7) == 2);
  CHECK(neighbour.Recv() == "hi");
}

// The packets that open a NAT are for the emulator.
void TestHolePunches(uint16_t title_offset) {
  Device peer(title_offset), title(title_offset);
  peer.Bind(kPort);
  title.Bind(kPort + 50);
  CHECK(title.Connect(kLoopback, kPort) == 0);
  const uint16_t port = kPort + 50 + title_offset;
  // sendto() to where the title is on the host.
  network.mapped_ports = {{port, port}};
  CHECK(peer.SendTo("XDPN", kLoopback, port) == 4);
  CHECK(peer.SendTo("data", kLoopback, port) == 4);
  network.mapped_ports = {};
  CHECK(title.Recv() == "data");
}

// One tells where the peer is before it answers.
void TestHolePunchTellsThePort() {
  Device pc(0), phone(kOffset), title(kOffset);
  pc.Bind(kPort);
  phone.Bind(kPort);
  CHECK(title.Connect(kLoopback, kPort) == 0);
  network.mapped_ports = {{title.LocalPort(), title.LocalPort()}};
  CHECK(phone.SendTo("XDPN", kLoopback, title.LocalPort()) == 4);
  network.mapped_ports = {};
  CHECK(title.Readable(1s));
  CHECK(title.Recv(0ms) == "");
  CHECK(title.Send("hello") == 5);
  CHECK(phone.Recv() == "hello");
  CHECK(pc.Recv(50ms) == "");
}

// They go to both ports a peer on the internet may have, once each.
void TestHolePunchOpensBothPorts() {
  constexpr uint32_t kPeer = 0xCB00710A;  // 203.0.113.10, which is no one.
  constexpr uint16_t kLowPort = 1000;
  const std::vector<std::pair<uint32_t, uint16_t>> both = {
      {kPeer, kLowPort + 10000 + kOffset}, {kPeer, kLowPort}};
  Device title(kOffset);
  // The host sends nothing from the loopback network to outside it.
  title.Bind(kPort + 50, kLoopback);
  title.SendTo("hello", kPeer, kLowPort);
  title.SendTo("hello", kPeer, kLowPort);
  CHECK(network.punched == both);

  network.punched.clear();
  Device connected(kOffset);
  CHECK(connected.Connect(kPeer, kLowPort) == 0);
  CHECK(network.punched == both);
}

enum class Bound { kNo, kAnyPort, kPort };

// connect() to no address ends the connection and leaves the port.
void TestDisconnect(uint16_t title_offset, Bound bound) {
  Device peer(0), other(0), title(title_offset);
  peer.Bind(kPort);
  other.Bind(kPort + 7);
  if (bound != Bound::kNo) {
    title.Bind(bound == Bound::kPort ? kPort + 50 : 0);
  }
  const uint16_t bound_port = title.LocalPort();
  XSOCKADDR_IN name;
  CHECK(!title.Peer(&name) && XSocket::XWSAGetLastError() == X_WSAENOTCONN);
  CHECK(FailsWith(title.Send("no one"), X_WSAENOTCONN));
  CHECK(title.Disconnect() == 0);

  CHECK(title.Connect(kLoopback, kPort) == 0);
  const uint16_t port = title.LocalPort();
  CHECK(port != 0);
  CHECK(bound == Bound::kNo || port == bound_port);
  CHECK(title.Peer(&name) && Is(name, kLoopback, kPort));
  CHECK(title.Send("hello") == 5);
  XSOCKADDR_IN from;
  CHECK(peer.RecvFrom(&from) == "hello");
  const uint16_t host_port = from.address_port;

  CHECK(title.Disconnect() == 0);
  CHECK(title.LocalPort() == port);
  CHECK(!title.Peer(&name) && XSocket::XWSAGetLastError() == X_WSAENOTCONN);
  CHECK(FailsWith(title.Send("no one"), X_WSAENOTCONN));
  CHECK(other.SendTo("anyone", kLoopback, host_port) == 6);
  CHECK(title.RecvFrom(&from) == "anyone");
  CHECK(Is(from, kLoopback, kPort + 7));

  // The next peer.
  CHECK(title.Connect(kLoopback, kPort + 7) == 0);
  CHECK(title.LocalPort() == port);
  CHECK(title.Send("next") == 4);
  CHECK(other.RecvFrom(&from) == "next");
  CHECK(from.address_port == host_port);
  CHECK(peer.SendTo("the last one", kLoopback, host_port) == 12);
  CHECK(other.SendTo("yes", kLoopback, host_port) == 3);
  CHECK(title.Recv() == "yes");
}

// From a peer the host can connect to, a console next to this one, to one it
// can't, and back.
void TestChangeOfPeer() {
  network.system_link = true;
  network.consoles = {kLoopback + 1};
  Device console(kOffset), pc(0), title(kOffset);
  console.Bind(kPort, kLoopback + 1);
  pc.Bind(kPort, kLoopback);
  CHECK(title.Connect(kLoopback + 1, kPort) == 0);
  const uint16_t port = title.LocalPort();
  CHECK(title.Send("console") == 7);
  XSOCKADDR_IN from;
  CHECK(console.RecvFrom(&from) == "console");

  CHECK(title.Connect(kLoopback, kPort) == 0);
  CHECK(title.LocalPort() == port);
  CHECK(title.Send("pc") == 2);
  CHECK(pc.RecvFrom(&from) == "pc");
  const uint16_t host_port = from.address_port;
  CHECK(pc.SendTo("hello", kLoopback, host_port) == 5);
  CHECK(title.Recv() == "hello");
  CHECK(title.Peer(&from) && Is(from, kLoopback, kPort));

  CHECK(title.Connect(kLoopback + 1, kPort) == 0);
  CHECK(title.LocalPort() == port);
  CHECK(title.Send("back") == 4);
  CHECK(console.Recv() == "back");
  CHECK(pc.SendTo("too late", kLoopback, host_port) == 8);
  CHECK(title.Recv(50ms) == "");
  CHECK(title.Peer(&from) && Is(from, kLoopback + 1, kPort));
}

void TestErrors(uint16_t title_offset) {
  Device peer(0), title(title_offset, /*blocking=*/true);
  peer.Bind(kPort);
  CHECK(FailsWith(title->Connect(nullptr, 0), X_WSAEFAULT));
  CHECK(FailsWith(title.Connect(0, kPort), X_WSAEADDRNOTAVAIL));

  title.Bind(kPort + 50);
  const uint16_t port = kPort + 50 + title_offset;
  CHECK(title.Connect(kLoopback, kPort) == 0);
  CHECK(FailsWith(title.Connect(0, kPort), X_WSAEADDRNOTAVAIL));
  CHECK(title->Shutdown(1) == 0);
  CHECK(peer.SendTo("still here", kLoopback, port) == 10);
  CHECK(title.Recv() == "still here");
  // A receive of a socket that is shut down ends at once.
  CHECK(title->Shutdown(0) == 0);
  uint8_t buffer[16];
  CHECK(FailsWith(title->Recv(buffer, sizeof(buffer), 0), X_WSAESHUTDOWN));
}

// The event a title selects for its connect.
void TestConnectEvent(uint16_t title_offset) {
  constexpr uint32_t kEvent = 0xF8000010;
  Device title(title_offset);
  CHECK(title->WSAEventSelect(kEvent, 0, X_FD_CONNECT) == 0);
  CHECK(title.Connect(kLoopback, kPort) == 0);
  bool set = false;
  for (int i = 0; i < 1000 && !set; ++i) {
    std::this_thread::sleep_for(1ms);
    std::lock_guard<std::mutex> lock(events_mutex);
    set = events_set[kEvent] != 0;
  }
  CHECK(set);
}

// Winsock's calls, with the title's buffers and an overlapped one.
void TestOverlapped(uint16_t title_offset) {
  constexpr uint32_t kEvent = 0xF8000020;
  Device peer(0), other(0), title(title_offset, /*blocking=*/true);
  peer.Bind(kPort);
  other.Bind(kPort + 7);
  title.Bind(kPort + 50);
  const uint16_t port = kPort + 50 + title_offset;
  CHECK(title.Connect(kLoopback, kPort) == 0);

  // Two buffers, one datagram.
  auto* const buffers = reinterpret_cast<XWSABUF*>(test_guest_memory + 0x100);
  std::memcpy(test_guest_memory + 0x200, "hel", 3);
  std::memcpy(test_guest_memory + 0x300, "lo", 2);
  buffers[0].len = 3;
  buffers[0].buf_ptr = 0x200;
  buffers[1].len = 2;
  buffers[1].buf_ptr = 0x300;
  xe::be<uint32_t> count = 0;
  CHECK(title->WSASendTo(buffers, 2, &count, 0, nullptr, 0, nullptr) == 0);
  CHECK(count == 5);
  CHECK(peer.Recv() == "hello");

  // The one from someone else is not what the title gets.
  auto* const received = reinterpret_cast<char*>(test_guest_memory + 0x400);
  buffers[0].len = 64;
  buffers[0].buf_ptr = 0x400;
  XSOCKADDR_IN from = {};
  xe::be<uint32_t> from_size = uint32_t(sizeof(from));
  xe::be<uint32_t> flags = 0;
  CHECK(other.SendTo("other", kLoopback, port) == 5);
  CHECK(peer.SendTo("welcome", kLoopback, port) == 7);
  CHECK(title->WSARecvFrom(buffers, 1, &count, &flags, &from, &from_size,
                           nullptr) == 0);
  CHECK(count == 7 && std::string(received, 7) == "welcome");
  CHECK(Is(from, kLoopback, kPort));

  // Nor what completes a receive that waits, or stops one that started when
  // only that was there.
  for (const bool other_first : {true, false}) {
    XWSAOVERLAPPED overlapped = {};
    overlapped.event_handle = kEvent;
    from = {};
    if (other_first) {
      CHECK(other.SendTo("other", kLoopback, port) == 5);
      if (title_offset) {
        CHECK(title.Readable(1s));
      }
    }
    CHECK(FailsWith(title->WSARecvFrom(buffers, 1, &count, &flags, &from,
                                       &from_size, &overlapped),
                    X_WSA_IO_PENDING));
    if (!other_first) {
      CHECK(other.SendTo("other", kLoopback, port) == 5);
    }
    std::this_thread::sleep_for(50ms);
    CHECK(FailsWith(title->WSAGetOverlappedResult(&overlapped, &count, false,
                                                  &flags)
                        ? 0
                        : X_SOCKET_ERROR,
                    X_WSA_IO_INCOMPLETE));
    CHECK(peer.SendTo("overlapped", kLoopback, port) == 10);
    bool done = false;
    for (int i = 0; i < 2000 && !done; ++i) {
      std::this_thread::sleep_for(1ms);
      done = title->WSAGetOverlappedResult(&overlapped, &count, false, &flags);
    }
    CHECK(done);
    CHECK(count == 10 && std::string(received, 10) == "overlapped");
    CHECK(Is(from, kLoopback, kPort));
    std::lock_guard<std::mutex> lock(events_mutex);
    CHECK(events_set[kEvent] == 1);
  }

  // A receive that threw something away can be cancelled.
  XWSAOVERLAPPED overlapped = {};
  overlapped.event_handle = kEvent;
  CHECK(FailsWith(title->WSARecvFrom(buffers, 1, &count, &flags, &from,
                                     &from_size, &overlapped),
                  X_WSA_IO_PENDING));
  CHECK(other.SendTo("other", kLoopback, port) == 5);
  std::this_thread::sleep_for(50ms);
  const auto start = std::chrono::steady_clock::now();
  CHECK(title->WSACancelOverlappedIO() == 0);
  CHECK(std::chrono::steady_clock::now() - start < 1s);
}

// Consoles of a P2P session have addresses the host has no way to.
void TestP2p() {
  constexpr uint32_t kConsole = systemlink::p2p::kSubnetPrefix + 2;
  Device injector(0), title(0);
  injector.Bind(kPort + 9);
  network.system_link = true;
  network.mode = LAN;
  network.p2p_injector_port = kPort + 9;
  CHECK(title.Connect(kConsole, kPort) == 0);
  const uint16_t port = title.LocalPort();
  CHECK(port != 0);
  CHECK(title.Send("hello") == 5);
  CHECK(network.p2p_sent.size() == 1);
  if (!network.p2p_sent.empty()) {
    const auto& sent = network.p2p_sent[0];
    CHECK(sent.to == kConsole && sent.to_port == kPort);
    CHECK(sent.from_port == port && sent.data == "hello");
  }

  const auto inject = [&](uint32_t address, uint16_t from_port,
                          std::string_view data) {
    const std::vector<uint8_t> packet = systemlink::p2p::EncodeLoopbackPacket(
        0, address, from_port, port,
        reinterpret_cast<const uint8_t*>(data.data()), data.size());
    injector.SendTo(std::string(packet.begin(), packet.end()), kLoopback, port);
  };
  inject(kConsole + 1, kPort, "another console");
  inject(kConsole, kPort + 1, "another port");
  inject(kConsole, kPort, "welcome");
  XSOCKADDR_IN from;
  CHECK(title.RecvFrom(&from) == "welcome");
  CHECK(Is(from, kConsole, kPort));
  inject(kConsole, kPort, "again");
  CHECK(title.Recv() == "again");
  CHECK(title.Peer(&from) && Is(from, kConsole, kPort));

  // One that never called bind() or connect() has a port to be answered at.
  Device client(0);
  CHECK(client.SendTo("find", kConsole, kPort) == 4);
  CHECK(network.p2p_sent.back().from_port != 0);
  CHECK(network.p2p_sent.back().from_port == client.LocalPort());
}

// And so do the ones of a relay's room.
void TestRelay() {
  constexpr uint32_t kConsole = systemlink::relay::kSubnetPrefix + 3;
  Device server(0), title(0);
  server.Bind(kPort + 11);
  network.system_link = true;
  network.mode = LAN;
  network.relay_port = kPort + 11;
  CHECK(title.Connect(kConsole, kPort) == 0);
  CHECK(title.Send("hello") == 5);

  network.relay_port = 0;  // The server sees what is on the wire.
  XSOCKADDR_IN from;
  const std::string wire = server.RecvFrom(&from);
  // The server puts the sender's address where the receiver's was.
  systemlink::relay::DataPacket packet;
  CHECK(systemlink::relay::DecodeData(
      reinterpret_cast<const uint8_t*>(wire.data()), wire.size(), &packet));
  CHECK(packet.src_ipv4 == kConsole && packet.dst_port == kPort);
  CHECK(packet.src_port == from.address_port);
  CHECK(std::string(reinterpret_cast<const char*>(packet.payload),
                    packet.payload_len) == "hello");

  const auto relay = [&](uint32_t address, std::string_view data) {
    const std::vector<uint8_t> reply = systemlink::relay::EncodeData(
        "ROOM", address, kPort, from.address_port,
        reinterpret_cast<const uint8_t*>(data.data()), data.size());
    CHECK(server.SendTo(std::string(reply.begin(), reply.end()), kLoopback,
                        from.address_port) == int(reply.size()));
  };
  relay(kConsole + 1, "another console");
  relay(kConsole, "welcome");
  network.relay_port = kPort + 11;
  CHECK(title.Recv() == "welcome");
}

int main() {
  // A receive that never ends is a failure too.
  alarm(60);

  Case("peer at the title's port", [] { TestPeerAtTheTitlesPort(false); });
  Case("peer at the shifted port", [] { TestPeerAtTheShiftedPort(false); });
  Case("peer at the title's port, system link",
       [] { TestPeerAtTheTitlesPort(true); });
  Case("peer at the shifted port, system link",
       [] { TestPeerAtTheShiftedPort(true); });
  Case("peer at the mapped port", TestPeerAtTheMappedPort);
  Case("others, two ports", [] { TestOthersAreNotHeard(kOffset); });
  Case("others, one port", [] { TestOthersAreNotHeard(0); });
  Case("hole punches, two ports", [] { TestHolePunches(kOffset); });
  Case("hole punches, one port", [] { TestHolePunches(0); });
  Case("hole punch tells the port", TestHolePunchTellsThePort);
  Case("hole punch opens both ports", TestHolePunchOpensBothPorts);
  Case("disconnect, two ports, unbound",
       [] { TestDisconnect(kOffset, Bound::kNo); });
  Case("disconnect, two ports, any port",
       [] { TestDisconnect(kOffset, Bound::kAnyPort); });
  Case("disconnect, two ports, bound",
       [] { TestDisconnect(kOffset, Bound::kPort); });
  Case("disconnect, one port, unbound", [] { TestDisconnect(0, Bound::kNo); });
  Case("disconnect, one port, any port",
       [] { TestDisconnect(0, Bound::kAnyPort); });
  Case("disconnect, one port, bound", [] { TestDisconnect(0, Bound::kPort); });
  Case("change of peer", TestChangeOfPeer);
  Case("errors, two ports", [] { TestErrors(kOffset); });
  Case("errors, one port", [] { TestErrors(0); });
  Case("connect event, two ports", [] { TestConnectEvent(kOffset); });
  Case("connect event, one port", [] { TestConnectEvent(0); });
  Case("overlapped, two ports", [] { TestOverlapped(kOffset); });
  Case("overlapped, one port", [] { TestOverlapped(0); });
  Case("p2p", TestP2p);
  Case("relay", TestRelay);

  if (failures) {
    std::fprintf(stderr, "v060_connected_datagram_test: %d failures\n",
                 failures);
    return 1;
  }
  std::puts("v060_connected_datagram_test: PASS");
  return 0;
}
