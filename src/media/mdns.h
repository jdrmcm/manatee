// Announces AirPlay on the local network over multicast DNS (RFC 6762) and
// DNS-SD (RFC 6763), without Avahi.
//
// SteamOS runs avahi-daemon with publishing turned off, and an app from
// Steam cannot change /etc. So the headset build gives UxPlay a libdns_sd
// of its own (dnssd_shim.c), which hands each service to MdnsAnnouncer
// over a unix socket, and MdnsAnnouncer answers for it on 224.0.0.251:5353
// beside avahi-daemon (both sockets set SO_REUSEADDR and each gets every
// packet). A UxPlay linked to the system's Avahi never connects, so on a
// PC nothing here opens a socket on the network.
//
// Here: the DNS message format, the responder (probing, announcing,
// answers, goodbyes, renaming on a conflict) with no sockets or clock, and
// the announcer that runs it on real sockets. IPv4 only.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace mt::media {

namespace mdns {

enum : uint16_t { kA = 1, kPtr = 12, kTxt = 16, kAaaa = 28, kSrv = 33, kNsec = 47, kAny = 255 };
constexpr uint16_t kIn = 1;
constexpr uint16_t kPort = 5353;
constexpr uint32_t kGroup = 0xE00000FB;  // 224.0.0.251, host order

// Names are labels joined by dots, without the last dot. A dot or a
// backslash inside a label is written with a backslash before it.
std::string escapeLabel(std::string_view label);
// DNS names compare without regard to ASCII case.
bool sameName(std::string_view a, std::string_view b);

struct Question {
  std::string name;
  uint16_t type = 0, cls = kIn;
  bool unicast = false;  // the QU bit: the asker wants a unicast answer
};

struct Record {
  std::string name;
  uint16_t type = 0, cls = kIn;
  bool flush = false;  // the cache-flush bit, set on records only we hold
  uint32_t ttl = 0;
  // Names inside (PTR, SRV, NSEC) are always uncompressed here.
  std::vector<uint8_t> rdata;
  bool sameData(const Record& o) const;  // name, type, class and rdata
};

struct Message {
  uint16_t id = 0, flags = 0;
  std::vector<Question> questions;
  std::vector<Record> answers, authority, additional;
  bool response() const { return flags & 0x8000; }
};

std::vector<uint8_t> encode(const Message& m);
bool parse(const uint8_t* p, size_t n, Message& out);

Record ptrRecord(const std::string& name, const std::string& target, uint32_t ttl);
Record srvRecord(const std::string& name, uint16_t port, const std::string& target, uint32_t ttl);
Record txtRecord(const std::string& name, std::vector<uint8_t> rdata, uint32_t ttl);
Record aRecord(const std::string& name, uint32_t addr, uint32_t ttl);  // addr in host order
// Says `name` has records of these types and no others (types below 256).
Record nsecRecord(const std::string& name, const std::vector<uint16_t>& types, uint32_t ttl);
// The name in a PTR or SRV record; "" for others.
std::string rdataName(const Record& r);
// An SRV record's port, an A record's address (host order); 0 for others.
uint16_t srvPort(const Record& r);
uint32_t aAddress(const Record& r);
// The keys and values of a TXT record's rdata, as "key=value".
std::vector<std::string> txtItems(const Record& r);

struct Iface {
  int index = 0;
  std::string name;
  uint32_t addr = 0;  // IPv4, host order
  // Packets from outside addr/mask are not from this link and are dropped
  // (RFC 6762, 11). 0 takes any address.
  uint32_t mask = 0;
  bool operator==(const Iface&) const = default;
};
// The interfaces to announce on: up, running, multicast, IPv4, not the
// loopback and not a container bridge.
std::vector<Iface> interfaces();
// "manatee-" and four hex digits from the machine ID.
std::string defaultHostLabel();

// The responder itself: no sockets, no clock, no threads. Times are in
// milliseconds on any steady clock.
class Responder {
 public:
  struct Packet {
    int ifindex = 0;   // the interface to send on
    uint32_t to = 0;   // 0: the mDNS group; else this address (host order)
    uint16_t port = kPort;
    std::vector<uint8_t> data;
  };

  explicit Responder(std::string hostLabel, uint32_t seed = std::random_device{}());

  // A service to announce: `instance` ("Manatee"), `type` ("_airplay._tcp"),
  // `txt` as DNS rdata. Returns its id. It is probed first, then announced.
  int add(const std::string& instance, const std::string& type, uint16_t port, std::vector<uint8_t> txt,
          int64_t nowMs);
  // Withdraws it: goodbyes (TTL 0) go out if it was announced, twice,
  // 250 ms apart, as Wi-Fi drops a multicast packet now and then.
  void remove(int id, int64_t nowMs);
  void setInterfaces(std::vector<Iface> ifaces, int64_t nowMs);
  // A packet from the network: `ifindex` it came in on, from `from:fromPort`.
  void receive(const uint8_t* p, size_t n, int ifindex, uint32_t from, uint16_t fromPort, int64_t nowMs);
  // The packets due by now.
  std::vector<Packet> due(int64_t nowMs);
  // When due() has something next; INT64_MAX when nothing waits.
  int64_t nextAt() const;
  // No services and nothing left to send.
  bool idle() const;

  struct Service {
    int id = 0;
    std::string instance, type;  // the instance may differ from add()'s after a conflict
    uint16_t port = 0;
    bool live = false;           // probed and announced
  };
  std::vector<Service> services() const;
  std::string hostName() const { return host_ + ".local"; }
  bool hostLive() const { return hostState_ == State::Live; }
  const std::vector<Iface>& ifaces() const { return ifaces_; }

  static constexpr uint32_t kHostTtl = 120, kOtherTtl = 4500;

 private:
  enum class State { None, Probing, Live };
  struct Svc {
    int id = 0;
    std::string base, instance, type;
    uint16_t port = 0;
    std::vector<uint8_t> txt;
    State state = State::Probing;
    int renames = 0;
    int announceLeft = 0;
    int64_t announceAt = 0;
    std::string full() const;
  };
  struct Pending {
    int64_t at = 0;
    Packet to;  // where; data filled when sent
    Message msg;
  };

  std::string hostFull() const { return host_ + ".local"; }
  std::vector<Record> hostRecords(const Iface& i) const;
  std::vector<Record> svcRecords(const Svc& s, bool withEnum) const;
  std::vector<Record> svcAdditional(const Svc& s, const Iface& i) const;
  const Iface* iface(int index) const;
  bool typeShared(const Svc& s) const;  // another live service has the same type
  void startProbing(int64_t nowMs, int64_t delayMs);
  void conflict(Svc* s, int64_t nowMs);  // s null: the host name
  void checkResponse(const Record& r, int64_t nowMs);
  void handleProbe(const Message& m, const Iface& i, int64_t nowMs);
  void answer(const Message& m, const Iface& i, uint32_t from, uint16_t fromPort, int64_t nowMs);
  void goLive(int64_t nowMs);
  void goodbye(std::vector<Record> recs, int ifindex, int64_t nowMs);
  int64_t jitter(int lo, int hi);
  Packet packet(int ifindex, const Message& m) const;

  std::string hostBase_, host_;
  State hostState_ = State::None;
  int hostRenames_ = 0;
  int hostAnnounceLeft_ = 0;
  int64_t hostAnnounceAt_ = 0;
  std::vector<Svc> svcs_;
  int nextId_ = 1;
  std::vector<Iface> ifaces_;
  // One probe round for everything waiting: three probes 250 ms apart.
  int probeStep_ = -1;  // -1: no round
  int64_t probeAt_ = 0;
  int conflicts_ = 0;
  int64_t conflictsSince_ = 0;
  std::vector<Pending> pending_;
  // When each record went out by multicast, per interface: a record is
  // not sent to the group again within a second.
  std::map<std::string, int64_t> lastSent_;
  std::minstd_rand rng_;
};

}  // namespace mdns

// Runs a Responder on 224.0.0.251:5353 for the services that UxPlay
// registers through libdns_sd (dnssd_shim.c). One thread; the calls are
// safe from any thread.
class MdnsAnnouncer {
 public:
  struct Options {
    std::string hostLabel;  // empty: mdns::defaultHostLabel()
    // For tests: packets go here instead of the network, and the
    // interfaces come from here instead of the system's.
    std::function<void(const mdns::Responder::Packet&)> send;
    std::function<std::vector<mdns::Iface>()> interfaces;
  };
  MdnsAnnouncer();
  explicit MdnsAnnouncer(Options o);
  ~MdnsAnnouncer();
  MdnsAnnouncer(const MdnsAnnouncer&) = delete;
  MdnsAnnouncer& operator=(const MdnsAnnouncer&) = delete;

  // Listens for libdns_sd and starts the thread. The socket opens on the
  // network only while a service is registered.
  bool open(std::string* error);
  // The value for MANATEE_DNSSD_SOCKET.
  const std::string& socketName() const { return socketName_; }
  // Withdraws every service and closes their connections (UxPlay ended).
  void withdrawAll();
  // A packet as if from the network (tests).
  void receive(std::vector<uint8_t> data, int ifindex, uint32_t from, uint16_t fromPort);

  std::vector<mdns::Responder::Service> services() const;
  std::string hostName() const;

 private:
  struct Client {
    int fd = -1;
    std::vector<uint8_t> buf;
    int id = 0;  // the service, once registered
    int64_t since = 0;  // when it connected
  };
  // At most this many connections; one that has not registered within
  // kRegisterMs is closed.
  static constexpr size_t kMaxClients = 8;
  static constexpr int64_t kRegisterMs = 5000;
  struct Incoming {
    std::vector<uint8_t> data;
    int ifindex = 0;
    uint32_t from = 0;
    uint16_t fromPort = 0;
  };
  void run();
  void wake();
  bool readClient(Client& c, int64_t nowMs);
  void openUdp();
  void closeUdp();
  void joinGroups();
  void sendPacket(const mdns::Responder::Packet& p);
  void readUdp(int64_t nowMs);

  Options opts_;
  mdns::Responder responder_;
  std::string socketName_;
  int listen_ = -1, wake_ = -1, udp_ = -1;
  int64_t udpRetryAt_ = 0;
  std::vector<int> joined_;
  std::vector<Client> clients_;
  std::thread thread_;
  std::atomic<bool> quit_{false};
  mutable std::mutex mu_;  // guards responder_ reads from other threads, and the fields below
  std::condition_variable cv_;
  bool withdraw_ = false;
  std::vector<Incoming> incoming_;
};

}  // namespace mt::media
