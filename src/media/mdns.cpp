#include "media/mdns.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstring>
#include <fstream>

#include "core/log.h"
#include "media/dnssd_shim.h"

namespace mt::media {

namespace mdns {

std::string escapeLabel(std::string_view label) {
  std::string out;
  for (char c : label) {
    if (c == '.' || c == '\\') out += '\\';
    out += c;
  }
  return out;
}

static char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }

bool sameName(std::string_view a, std::string_view b) {
  if (!a.empty() && a.back() == '.') a.remove_suffix(1);
  if (!b.empty() && b.back() == '.') b.remove_suffix(1);
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (lower(a[i]) != lower(b[i])) return false;
  return true;
}

static bool encodeNameRaw(std::string_view name, std::vector<uint8_t>& out);

// Appends `name`; on failure (a label over 63 bytes, a name over 255)
// leaves `out` as it was.
static bool encodeName(std::string_view name, std::vector<uint8_t>& out) {
  size_t start = out.size();
  if (!encodeNameRaw(name, out)) {
    out.resize(start);
    return false;
  }
  return true;
}

static bool encodeNameRaw(std::string_view name, std::vector<uint8_t>& out) {
  std::string label;
  size_t total = 1;
  auto put = [&] {
    if (label.empty() || label.size() > 63) return false;
    total += 1 + label.size();
    out.push_back(uint8_t(label.size()));
    out.insert(out.end(), label.begin(), label.end());
    label.clear();
    return true;
  };
  for (size_t i = 0; i < name.size(); ++i) {
    char c = name[i];
    if (c == '\\' && i + 1 < name.size()) {
      label += name[++i];
    } else if (c == '.') {
      if (!put()) return false;
    } else {
      label += c;
    }
  }
  if (!label.empty() && !put()) return false;
  out.push_back(0);
  return total <= 255;
}

// Reads a name at `off` (following compression pointers) and moves `off`
// past it.
static bool readName(const uint8_t* p, size_t n, size_t& off, std::string& out) {
  out.clear();
  size_t at = off, total = 1;
  bool jumped = false;
  for (int hops = 0;;) {
    if (at >= n) return false;
    uint8_t len = p[at];
    if ((len & 0xC0) == 0xC0) {
      if (at + 1 >= n || ++hops > 64) return false;
      if (!jumped) off = at + 2;
      jumped = true;
      at = (size_t(len & 0x3F) << 8) | p[at + 1];
      continue;
    }
    if (len & 0xC0) return false;
    if (len == 0) {
      if (!jumped) off = at + 1;
      return true;
    }
    if (at + 1 + len > n) return false;
    total += 1 + len;
    if (total > 255) return false;
    if (!out.empty()) out += '.';
    out += escapeLabel({reinterpret_cast<const char*>(p + at + 1), len});
    at += 1 + len;
  }
}

static void put16(std::vector<uint8_t>& o, uint16_t v) {
  o.push_back(uint8_t(v >> 8));
  o.push_back(uint8_t(v));
}

static void put32(std::vector<uint8_t>& o, uint32_t v) {
  put16(o, uint16_t(v >> 16));
  put16(o, uint16_t(v));
}

static uint16_t get16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }
static uint32_t get32(const uint8_t* p) { return (uint32_t(get16(p)) << 16) | get16(p + 2); }

bool Record::sameData(const Record& o) const {
  return type == o.type && (cls & 0x7fff) == (o.cls & 0x7fff) && rdata == o.rdata && sameName(name, o.name);
}

std::vector<uint8_t> encode(const Message& m) {
  // A question or record whose name cannot be written is left out, and the
  // counts say what is there; the rest of the packet still goes.
  std::vector<uint8_t> o;
  put16(o, m.id);
  put16(o, m.flags);
  o.resize(12, 0);
  uint16_t counts[4] = {0, 0, 0, 0};
  for (const Question& q : m.questions) {
    if (!encodeName(q.name, o)) continue;
    put16(o, q.type);
    put16(o, uint16_t(q.cls | (q.unicast ? 0x8000 : 0)));
    ++counts[0];
  }
  int s = 1;
  for (const auto* section : {&m.answers, &m.authority, &m.additional}) {
    for (const Record& r : *section) {
      bool needsName = r.type == kPtr || r.type == kSrv || r.type == kNsec;
      if ((needsName && r.rdata.empty()) || r.rdata.size() > 0xffff || !encodeName(r.name, o)) continue;
      put16(o, r.type);
      put16(o, uint16_t(r.cls | (r.flush ? 0x8000 : 0)));
      put32(o, r.ttl);
      put16(o, uint16_t(r.rdata.size()));
      o.insert(o.end(), r.rdata.begin(), r.rdata.end());
      ++counts[s];
    }
    ++s;
  }
  for (int i = 0; i < 4; ++i) {
    o[4 + 2 * i] = uint8_t(counts[i] >> 8);
    o[5 + 2 * i] = uint8_t(counts[i]);
  }
  return o;
}

bool parse(const uint8_t* p, size_t n, Message& out) {
  out = Message{};
  if (n < 12) return false;
  out.id = get16(p);
  out.flags = get16(p + 2);
  uint16_t counts[4] = {get16(p + 4), get16(p + 6), get16(p + 8), get16(p + 10)};
  size_t off = 12;
  for (int i = 0; i < counts[0]; ++i) {
    Question q;
    if (!readName(p, n, off, q.name) || off + 4 > n) return false;
    q.type = get16(p + off);
    q.unicast = p[off + 2] & 0x80;
    q.cls = get16(p + off + 2) & 0x7fff;
    off += 4;
    out.questions.push_back(std::move(q));
  }
  std::vector<Record>* sections[3] = {&out.answers, &out.authority, &out.additional};
  for (int s = 0; s < 3; ++s)
    for (int i = 0; i < counts[s + 1]; ++i) {
      Record r;
      if (!readName(p, n, off, r.name) || off + 10 > n) return false;
      r.type = get16(p + off);
      r.flush = p[off + 2] & 0x80;
      r.cls = get16(p + off + 2) & 0x7fff;
      r.ttl = get32(p + off + 4);
      size_t len = get16(p + off + 8);
      off += 10;
      if (off + len > n) return false;
      size_t at = off, end = off + len;
      std::string name;
      // Names inside are written out again without compression.
      // The name must end inside the record (a pointer may go back into
      // the packet before it).
      if (r.type == kPtr) {
        if (!readName(p, end, at, name) || at != end || !encodeName(name, r.rdata)) return false;
      } else if (r.type == kSrv) {
        if (len < 7) return false;
        r.rdata.assign(p + off, p + off + 6);
        at += 6;
        if (!readName(p, end, at, name) || at != end || !encodeName(name, r.rdata)) return false;
      } else if (r.type == kNsec) {
        if (!readName(p, end, at, name) || !encodeName(name, r.rdata)) return false;
        r.rdata.insert(r.rdata.end(), p + at, p + end);
      } else {
        r.rdata.assign(p + off, p + end);
      }
      off = end;
      sections[s]->push_back(std::move(r));
    }
  return true;
}

// A PTR, SRV or NSEC whose name inside cannot be written gets no rdata,
// and encode() leaves it out.
Record ptrRecord(const std::string& name, const std::string& target, uint32_t ttl) {
  Record r{name, kPtr, kIn, false, ttl, {}};
  encodeName(target, r.rdata);
  return r;
}

Record srvRecord(const std::string& name, uint16_t port, const std::string& target, uint32_t ttl) {
  Record r{name, kSrv, kIn, true, ttl, {0, 0, 0, 0}};
  put16(r.rdata, port);
  if (!encodeName(target, r.rdata)) r.rdata.clear();
  return r;
}

Record txtRecord(const std::string& name, std::vector<uint8_t> rdata, uint32_t ttl) {
  if (rdata.empty()) rdata.push_back(0);  // a TXT record holds at least one string
  return Record{name, kTxt, kIn, true, ttl, std::move(rdata)};
}

Record aRecord(const std::string& name, uint32_t addr, uint32_t ttl) {
  Record r{name, kA, kIn, true, ttl, {}};
  put32(r.rdata, addr);
  return r;
}

Record nsecRecord(const std::string& name, const std::vector<uint16_t>& types, uint32_t ttl) {
  Record r{name, kNsec, kIn, true, ttl, {}};
  if (!encodeName(name, r.rdata)) return r;
  uint16_t top = 0;
  for (uint16_t t : types) top = std::max(top, t);
  std::vector<uint8_t> bits(top / 8 + 1, 0);
  for (uint16_t t : types)
    if (t < 256) bits[t / 8] |= uint8_t(0x80 >> (t % 8));
  r.rdata.push_back(0);  // window 0
  r.rdata.push_back(uint8_t(bits.size()));
  r.rdata.insert(r.rdata.end(), bits.begin(), bits.end());
  return r;
}

std::string rdataName(const Record& r) {
  size_t off = r.type == kPtr ? 0 : r.type == kSrv ? 6 : SIZE_MAX;
  std::string name;
  if (off == SIZE_MAX || !readName(r.rdata.data(), r.rdata.size(), off, name)) return {};
  return name;
}

uint16_t srvPort(const Record& r) { return r.type == kSrv && r.rdata.size() >= 6 ? get16(r.rdata.data() + 4) : 0; }

uint32_t aAddress(const Record& r) { return r.type == kA && r.rdata.size() == 4 ? get32(r.rdata.data()) : 0; }

std::vector<std::string> txtItems(const Record& r) {
  std::vector<std::string> out;
  for (size_t at = 0; at < r.rdata.size();) {
    size_t len = r.rdata[at];
    if (at + 1 + len > r.rdata.size()) break;
    if (len) out.emplace_back(reinterpret_cast<const char*>(r.rdata.data() + at + 1), len);
    at += 1 + len;
  }
  return out;
}

std::vector<Iface> interfaces() {
  std::vector<Iface> out;
  ifaddrs* list = nullptr;
  if (::getifaddrs(&list) != 0) return out;
  for (ifaddrs* a = list; a; a = a->ifa_next) {
    if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !a->ifa_name) continue;
    unsigned f = a->ifa_flags;
    if (!(f & IFF_UP) || !(f & IFF_RUNNING) || !(f & IFF_MULTICAST) || (f & IFF_LOOPBACK) || (f & IFF_POINTOPOINT))
      continue;
    std::string name = a->ifa_name;
    bool bridge = false;
    for (const char* skip : {"docker", "veth", "br-", "virbr", "podman", "cni"}) bridge |= name.rfind(skip, 0) == 0;
    if (bridge) continue;
    if (std::any_of(out.begin(), out.end(), [&](const Iface& i) { return i.name == name; })) continue;
    Iface i;
    i.index = int(::if_nametoindex(a->ifa_name));
    i.name = name;
    i.addr = ntohl(reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr.s_addr);
    if (a->ifa_netmask) i.mask = ntohl(reinterpret_cast<sockaddr_in*>(a->ifa_netmask)->sin_addr.s_addr);
    if (i.index > 0) out.push_back(i);
  }
  ::freeifaddrs(list);
  std::sort(out.begin(), out.end(), [](const Iface& a, const Iface& b) { return a.index < b.index; });
  return out;
}

std::string defaultHostLabel() {
  std::string id;
  std::ifstream("/etc/machine-id") >> id;
  uint32_t h = 2166136261u;
  if (id.empty()) id = std::to_string(std::random_device{}());
  for (char c : id) h = (h ^ uint8_t(c)) * 16777619u;
  char buf[16];
  std::snprintf(buf, sizeof buf, "%04x", unsigned((h ^ (h >> 16)) & 0xffff));
  return std::string("manatee-") + buf;
}

static std::string ipText(uint32_t a) {
  char buf[INET_ADDRSTRLEN];
  in_addr in{htonl(a)};
  ::inet_ntop(AF_INET, &in, buf, sizeof buf);
  return buf;
}

// ---------------------------------------------------------------- responder

static const char* kServicesName = "_services._dns-sd._udp.local";

Responder::Responder(std::string hostLabel, uint32_t seed)
    : hostBase_(hostLabel), host_(std::move(hostLabel)), rng_(seed ? seed : 1) {}

std::string Responder::Svc::full() const { return escapeLabel(instance) + "." + type + ".local"; }

int64_t Responder::jitter(int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng_); }

const Iface* Responder::iface(int index) const {
  for (const Iface& i : ifaces_)
    if (i.index == index) return &i;
  return nullptr;
}

std::vector<Record> Responder::hostRecords(const Iface& i) const {
  return {aRecord(hostFull(), i.addr, kHostTtl), nsecRecord(hostFull(), {kA}, kHostTtl)};
}

std::vector<Record> Responder::svcRecords(const Svc& s, bool withEnum) const {
  std::vector<Record> r{ptrRecord(s.type + ".local", s.full(), kOtherTtl)};
  if (withEnum) r.push_back(ptrRecord(kServicesName, s.type + ".local", kOtherTtl));
  r.push_back(srvRecord(s.full(), s.port, hostFull(), kHostTtl));
  r.push_back(txtRecord(s.full(), s.txt, kOtherTtl));
  return r;
}

std::vector<Record> Responder::svcAdditional(const Svc& s, const Iface& i) const {
  std::vector<Record> r{srvRecord(s.full(), s.port, hostFull(), kHostTtl), txtRecord(s.full(), s.txt, kOtherTtl)};
  for (Record& h : hostRecords(i)) r.push_back(std::move(h));
  return r;
}

bool Responder::typeShared(const Svc& s) const {
  for (const Svc& o : svcs_)
    if (o.id != s.id && o.state == State::Live && sameName(o.type, s.type)) return true;
  return false;
}

Responder::Packet Responder::packet(int ifindex, const Message& m) const {
  Packet p;
  p.ifindex = ifindex;
  p.data = encode(m);
  return p;
}

void Responder::startProbing(int64_t nowMs, int64_t delayMs) {
  probeStep_ = 0;
  probeAt_ = nowMs + delayMs;
}

int Responder::add(const std::string& instance, const std::string& type, uint16_t port, std::vector<uint8_t> txt,
                   int64_t nowMs) {
  Svc s;
  s.id = nextId_++;
  s.base = s.instance = instance;
  s.type = type;
  while (!s.type.empty() && s.type.back() == '.') s.type.pop_back();
  if (s.type.size() > 6 && sameName(s.type.substr(s.type.size() - 6), ".local")) s.type.resize(s.type.size() - 6);
  s.port = port;
  s.txt = std::move(txt);
  svcs_.push_back(std::move(s));
  if (hostState_ == State::None) hostState_ = State::Probing;
  startProbing(nowMs, jitter(0, 250));
  return svcs_.back().id;
}

void Responder::goodbye(std::vector<Record> recs, int ifindex, int64_t nowMs) {
  if (recs.empty()) return;
  for (Record& r : recs) r.ttl = 0;
  for (int64_t at : {nowMs, nowMs + 250})
    for (const Iface& i : ifaces_) {
      if (ifindex && i.index != ifindex) continue;
      Pending p;
      p.at = at;
      p.to.ifindex = i.index;
      p.msg.flags = 0x8400;
      p.msg.answers = recs;
      pending_.push_back(std::move(p));
    }
}

void Responder::remove(int id, int64_t nowMs) {
  auto it = std::find_if(svcs_.begin(), svcs_.end(), [&](const Svc& s) { return s.id == id; });
  if (it == svcs_.end()) return;
  if (it->state == State::Live) {
    goodbye(svcRecords(*it, !typeShared(*it)), 0, nowMs);
    LOGI("mdns: withdrew \"%s\" (%s)", it->instance.c_str(), it->type.c_str());
  }
  svcs_.erase(it);
  if (svcs_.empty()) {
    if (hostState_ == State::Live)
      for (const Iface& i : ifaces_) goodbye({aRecord(hostFull(), i.addr, kHostTtl)}, i.index, nowMs);
    hostState_ = State::None;
    hostAnnounceLeft_ = 0;
    probeStep_ = -1;
  } else if (hostState_ != State::Probing &&
             std::none_of(svcs_.begin(), svcs_.end(), [](const Svc& s) { return s.state == State::Probing; })) {
    probeStep_ = -1;
  }
}

void Responder::setInterfaces(std::vector<Iface> list, int64_t nowMs) {
  if (list == ifaces_) return;
  bool added = false;
  for (const Iface& i : list) added |= std::find(ifaces_.begin(), ifaces_.end(), i) == ifaces_.end();
  for (const Iface& i : list)
    if (std::find(ifaces_.begin(), ifaces_.end(), i) == ifaces_.end())
      LOGI("mdns: interface %s, %s", i.name.c_str(), ipText(i.addr).c_str());
  bool hadNone = ifaces_.empty();
  ifaces_ = std::move(list);
  // A probe round held for want of an interface starts now.
  if (hadNone && !ifaces_.empty() && probeStep_ >= 0) startProbing(nowMs, jitter(0, 250));
  if (added && hostState_ == State::Live) {
    // Everything again, so the new interface hears it.
    hostAnnounceLeft_ = 2;
    hostAnnounceAt_ = nowMs;
    for (Svc& s : svcs_)
      if (s.state == State::Live) s.announceLeft = 2, s.announceAt = nowMs;
  }
}

void Responder::goLive(int64_t nowMs) {
  bool hostNew = hostState_ == State::Probing;
  if (hostNew) {
    hostState_ = State::Live;
    hostAnnounceLeft_ = 2;
    hostAnnounceAt_ = nowMs;
  }
  for (Svc& s : svcs_) {
    if (s.state == State::Probing || (hostNew && s.state == State::Live)) {
      if (s.state == State::Probing) {
        std::string where;
        for (const Iface& i : ifaces_) where += " " + i.name + " " + ipText(i.addr);
        LOGI("mdns: announcing \"%s\" (%s, port %d) as %s on%s", s.instance.c_str(), s.type.c_str(), s.port,
             hostFull().c_str(), where.empty() ? " no interface yet" : where.c_str());
      }
      s.state = State::Live;
      s.announceLeft = 2;
      s.announceAt = nowMs;
    }
  }
}

void Responder::conflict(Svc* s, int64_t nowMs) {
  if (nowMs - conflictsSince_ > 10000) {
    conflicts_ = 0;
    conflictsSince_ = nowMs;
  }
  ++conflicts_;
  if (s) {
    if (s->state == State::Live) goodbye(svcRecords(*s, false), 0, nowMs);
    std::string old = s->instance;
    ++s->renames;
    // " (N)" on the end, the base cut on a UTF-8 boundary so the label
    // stays within 63 bytes.
    std::string suffix = " (" + std::to_string(s->renames + 1) + ")";
    size_t keep = std::min(s->base.size(), 63 - suffix.size());
    while (keep > 0 && keep < s->base.size() && (static_cast<unsigned char>(s->base[keep]) & 0xC0) == 0x80) --keep;
    s->instance = s->base.substr(0, keep) + suffix;
    s->state = State::Probing;
    s->announceLeft = 0;
    LOGI("mdns: another device has \"%s\" (%s); trying \"%s\"", old.c_str(), s->type.c_str(), s->instance.c_str());
  } else {
    if (hostState_ == State::Live)
      for (const Iface& i : ifaces_) goodbye({aRecord(hostFull(), i.addr, kHostTtl)}, i.index, nowMs);
    // The SRV records name the old host: withdraw them too. Services wait
    // for the new name before they answer again (see answer()).
    std::vector<Record> srvs;
    for (const Svc& o : svcs_)
      if (o.state == State::Live) srvs.push_back(srvRecord(o.full(), o.port, hostFull(), kHostTtl));
    goodbye(std::move(srvs), 0, nowMs);
    std::string old = hostFull();
    ++hostRenames_;
    host_ = hostBase_ + "-" + std::to_string(hostRenames_ + 1);
    hostState_ = State::Probing;
    hostAnnounceLeft_ = 0;
    for (Svc& o : svcs_) o.announceLeft = 0;
    LOGI("mdns: another device has %s; trying %s", old.c_str(), hostFull().c_str());
  }
  // Many conflicts in a short time: slow down (RFC 6762, 8.1).
  startProbing(nowMs, conflicts_ > 15 ? 5000 : jitter(0, 250));
}

void Responder::checkResponse(const Record& r, int64_t nowMs) {
  if (r.ttl == 0) return;  // a goodbye
  if (hostState_ != State::None && sameName(r.name, hostFull())) {
    bool ours = false;
    for (const Iface& i : ifaces_)
      for (const Record& h : hostRecords(i)) ours |= h.sameData(r);
    bool clash = hostState_ == State::Probing ? !ours : (r.type == kA && !ours);
    if (clash) conflict(nullptr, nowMs);
    return;
  }
  for (Svc& s : svcs_) {
    if (!sameName(r.name, s.full())) continue;
    bool ours = false;
    for (const Record& o : svcRecords(s, false)) ours |= o.sameData(r);
    bool clash = s.state == State::Probing ? !ours : ((r.type == kSrv || r.type == kTxt) && !ours);
    if (clash) conflict(&s, nowMs);
    return;
  }
}

// RFC 6762 8.2: two hosts probe for one name at once. Each compares its
// records with the other's; the lower set loses and probes again later.
static bool loses(std::vector<Record> ours, std::vector<Record> theirs) {
  auto less = [](const Record& a, const Record& b) {
    if ((a.cls & 0x7fff) != (b.cls & 0x7fff)) return (a.cls & 0x7fff) < (b.cls & 0x7fff);
    if (a.type != b.type) return a.type < b.type;
    return a.rdata < b.rdata;
  };
  std::sort(ours.begin(), ours.end(), less);
  std::sort(theirs.begin(), theirs.end(), less);
  for (size_t i = 0; i < ours.size() && i < theirs.size(); ++i) {
    if (less(ours[i], theirs[i])) return true;
    if (less(theirs[i], ours[i])) return false;
  }
  return ours.size() < theirs.size();
}

void Responder::handleProbe(const Message& m, const Iface& i, int64_t nowMs) {
  auto theirsFor = [&](const std::string& name) {
    std::vector<Record> v;
    for (const Record& r : m.authority)
      if (sameName(r.name, name)) v.push_back(r);
    return v;
  };
  auto defend = [&](std::vector<Record> recs) {
    Pending p;
    p.at = nowMs;
    p.to.ifindex = i.index;
    p.msg.flags = 0x8400;
    p.msg.answers = std::move(recs);
    pending_.push_back(std::move(p));
  };
  for (const Question& q : m.questions) {
    if (hostState_ != State::None && sameName(q.name, hostFull())) {
      std::vector<Record> theirs = theirsFor(q.name);
      if (theirs.empty()) continue;
      if (hostState_ == State::Live) {
        defend(hostRecords(i));
      } else if (loses({aRecord(hostFull(), i.addr, kHostTtl)}, theirs)) {
        LOGI("mdns: another device is probing for %s; waiting", hostFull().c_str());
        startProbing(nowMs, 1000);
      }
      continue;
    }
    for (Svc& s : svcs_) {
      if (!sameName(q.name, s.full())) continue;
      std::vector<Record> theirs = theirsFor(q.name);
      if (theirs.empty()) break;
      std::vector<Record> ours = svcRecords(s, false);
      ours.erase(ours.begin());  // the PTR is not the name's own
      if (s.state == State::Live) {
        defend(ours);
      } else if (loses(ours, theirs)) {
        LOGI("mdns: another device is probing for \"%s\"; waiting", s.instance.c_str());
        startProbing(nowMs, 1000);
      }
      break;
    }
  }
}

static std::string sentKey(const Record& r, int ifindex) {
  std::string k = std::to_string(ifindex) + "/" + std::to_string(r.type) + "/";
  for (char c : r.name) k += lower(c);
  k += '/';
  k.append(r.rdata.begin(), r.rdata.end());
  return k;
}

void Responder::answer(const Message& m, const Iface& i, uint32_t from, uint16_t fromPort, int64_t nowMs) {
  std::vector<Record> ans, add;
  auto put = [](std::vector<Record>& v, const Record& r) {
    for (const Record& x : v)
      if (x.sameData(r)) return;
    v.push_back(r);
  };
  bool allUnicast = true;
  for (const Question& q : m.questions) {
    if (q.cls != kIn && q.cls != kAny) continue;
    size_t before = ans.size();
    bool any = q.type == kAny;
    for (const Svc& s : svcs_) {
      if (s.state != State::Live || hostState_ != State::Live) continue;
      std::string typeName = s.type + ".local";
      if ((q.type == kPtr || any) && sameName(q.name, typeName)) {
        put(ans, ptrRecord(typeName, s.full(), kOtherTtl));
        for (const Record& r : svcAdditional(s, i)) put(add, r);
      }
      if ((q.type == kPtr || any) && sameName(q.name, kServicesName)) put(ans, ptrRecord(kServicesName, typeName, kOtherTtl));
      if (sameName(q.name, s.full())) {
        if (q.type == kSrv || any) put(ans, srvRecord(s.full(), s.port, hostFull(), kHostTtl));
        if (q.type == kTxt || any) put(ans, txtRecord(s.full(), s.txt, kOtherTtl));
        if (q.type == kSrv || any)
          for (const Record& r : hostRecords(i)) put(add, r);
      }
    }
    if (hostState_ == State::Live && sameName(q.name, hostFull())) {
      std::vector<Record> h = hostRecords(i);
      if (q.type == kA || any) {
        put(ans, h[0]);
        put(add, h[1]);
      } else if (q.type == kAaaa) {
        put(ans, h[1]);  // no IPv6 address: say so at once
        put(add, h[0]);
      }
    }
    if (ans.size() > before) allUnicast &= q.unicast;
  }
  // Known answers: what the asker already holds with at least half its
  // time left need not be sent (RFC 6762, 7.1).
  ans.erase(std::remove_if(ans.begin(), ans.end(),
                           [&](const Record& r) {
                             for (const Record& k : m.answers)
                               if (k.sameData(r) && k.ttl >= r.ttl / 2) return true;
                             return false;
                           }),
            ans.end());
  if (ans.empty()) return;
  add.erase(std::remove_if(add.begin(), add.end(),
                           [&](const Record& r) {
                             return std::any_of(ans.begin(), ans.end(), [&](const Record& a) { return a.sameData(r); });
                           }),
            add.end());
  Pending p;
  p.to.ifindex = i.index;
  p.msg.flags = 0x8400;
  if (fromPort != kPort) {
    // A plain DNS query sent to the group (RFC 6762, 6.7): answered to the
    // asker, with its ID and question, short TTLs and no cache-flush bits.
    p.msg.id = m.id;
    p.msg.questions = m.questions;
    for (auto* v : {&ans, &add})
      for (Record& r : *v) r.ttl = std::min<uint32_t>(r.ttl, 10), r.flush = false;
    p.at = nowMs;
    p.to.to = from;
    p.to.port = fromPort;
  } else if (allUnicast) {
    p.at = nowMs;
    p.to.to = from;
  } else {
    ans.erase(std::remove_if(ans.begin(), ans.end(),
                             [&](const Record& r) {
                               auto it = lastSent_.find(sentKey(r, i.index));
                               return it != lastSent_.end() && nowMs - it->second < 1000;
                             }),
              ans.end());
    if (ans.empty()) return;
    bool shared = std::any_of(ans.begin(), ans.end(), [](const Record& r) { return !r.flush; });
    p.at = nowMs + (shared ? jitter(20, 120) : 0);
    for (const Record& r : ans) lastSent_[sentKey(r, i.index)] = p.at;
  }
  p.msg.answers = std::move(ans);
  p.msg.additional = std::move(add);
  pending_.push_back(std::move(p));
}

void Responder::receive(const uint8_t* data, size_t n, int ifindex, uint32_t from, uint16_t fromPort,
                        int64_t nowMs) {
  const Iface* i = iface(ifindex);
  if (!i) return;
  if ((from ^ i->addr) & i->mask) return;  // not from this link
  Message m;
  if (!parse(data, n, m)) return;
  // Our own packets come back to us, and with two interfaces on one LAN on
  // the other interface too. Questions from this host (avahi-browse) get
  // answers; our own probes and answers are no conflict.
  bool fromUs = std::any_of(ifaces_.begin(), ifaces_.end(), [&](const Iface& x) { return x.addr == from; });
  if (fromUs && fromPort == kPort && (m.response() || !m.authority.empty())) return;
  if (m.response()) {
    if (fromPort != kPort) return;
    for (const auto* v : {&m.answers, &m.additional})
      for (const Record& r : *v) checkResponse(r, nowMs);
    return;
  }
  if (m.flags & 0x7800) return;  // not a standard query
  // A probe (a query with records in the authority section) asks only
  // about the prober's own names: defend ours, answer nothing else.
  if (!m.authority.empty())
    handleProbe(m, *i, nowMs);
  else
    answer(m, *i, from, fromPort, nowMs);
}

std::vector<Responder::Packet> Responder::due(int64_t nowMs) {
  std::vector<Packet> out;
  // With no interface the round waits: nothing could hear a probe.
  if (probeStep_ >= 0 && nowMs >= probeAt_ && !ifaces_.empty()) {
    if (probeStep_ < 3) {
      for (const Iface& i : ifaces_) {
        Message m;
        if (hostState_ == State::Probing) {
          // No QU bit: a unicast answer to port 5353 may reach the
          // avahi-daemon socket that shares it instead of ours.
          m.questions.push_back({hostFull(), kAny, kIn, false});
          m.authority.push_back(aRecord(hostFull(), i.addr, kHostTtl));
        }
        for (const Svc& s : svcs_) {
          if (s.state != State::Probing) continue;
          m.questions.push_back({s.full(), kAny, kIn, false});
          m.authority.push_back(srvRecord(s.full(), s.port, hostFull(), kHostTtl));
          m.authority.push_back(txtRecord(s.full(), s.txt, kOtherTtl));
        }
        if (!m.questions.empty()) out.push_back(packet(i.index, m));
      }
      ++probeStep_;
      probeAt_ = nowMs + 250;
    } else {
      probeStep_ = -1;
      goLive(nowMs);
    }
  }
  bool hostDue = hostAnnounceLeft_ > 0 && nowMs >= hostAnnounceAt_;
  std::vector<Svc*> svcsDue;
  for (Svc& s : svcs_)
    if (s.state == State::Live && s.announceLeft > 0 && nowMs >= s.announceAt) svcsDue.push_back(&s);
  if (hostDue || !svcsDue.empty()) {
    for (const Iface& i : ifaces_) {
      Message m;
      m.flags = 0x8400;
      if (hostDue) m.answers = hostRecords(i);
      for (Svc* s : svcsDue)
        for (Record& r : svcRecords(*s, true)) m.answers.push_back(std::move(r));
      if (!hostDue)
        for (Record& r : hostRecords(i)) m.additional.push_back(std::move(r));
      for (const Record& r : m.answers) lastSent_[sentKey(r, i.index)] = nowMs;
      out.push_back(packet(i.index, m));
    }
    if (hostDue) --hostAnnounceLeft_, hostAnnounceAt_ = nowMs + 1000;
    for (Svc* s : svcsDue) --s->announceLeft, s->announceAt = nowMs + 1000;
  }
  // What is due for one place goes in one packet: Wi-Fi drops bursts of
  // multicast packets.
  std::vector<Pending> ready;
  for (auto it = pending_.begin(); it != pending_.end();) {
    if (it->at > nowMs) {
      ++it;
      continue;
    }
    auto same = std::find_if(ready.begin(), ready.end(), [&](const Pending& r) {
      return r.to.ifindex == it->to.ifindex && r.to.to == it->to.to && r.to.port == it->to.port &&
             r.msg.id == it->msg.id && r.msg.questions.empty() && it->msg.questions.empty();
    });
    if (same == ready.end()) {
      ready.push_back(std::move(*it));
    } else {
      auto merge = [](std::vector<Record>& into, const std::vector<Record>& from) {
        for (const Record& r : from)
          if (std::none_of(into.begin(), into.end(), [&](const Record& x) { return x.sameData(r); }))
            into.push_back(r);
      };
      merge(same->msg.answers, it->msg.answers);
      merge(same->msg.additional, it->msg.additional);
    }
    it = pending_.erase(it);
  }
  for (const Pending& r : ready) {
    Packet p = packet(r.to.ifindex, r.msg);
    p.to = r.to.to;
    p.port = r.to.port;
    out.push_back(std::move(p));
  }
  if (lastSent_.size() > 512) lastSent_.clear();
  return out;
}

int64_t Responder::nextAt() const {
  int64_t t = INT64_MAX;
  if (probeStep_ >= 0 && !ifaces_.empty()) t = std::min(t, probeAt_);
  if (hostAnnounceLeft_ > 0) t = std::min(t, hostAnnounceAt_);
  for (const Svc& s : svcs_)
    if (s.state == State::Live && s.announceLeft > 0) t = std::min(t, s.announceAt);
  for (const Pending& p : pending_) t = std::min(t, p.at);
  return t;
}

bool Responder::idle() const { return svcs_.empty() && pending_.empty(); }

std::vector<Responder::Service> Responder::services() const {
  std::vector<Service> out;
  for (const Svc& s : svcs_) out.push_back({s.id, s.instance, s.type, s.port, s.state == State::Live});
  return out;
}

}  // namespace mdns

// ---------------------------------------------------------------- announcer

namespace {

int64_t nowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace

MdnsAnnouncer::MdnsAnnouncer() : MdnsAnnouncer(Options{}) {}

MdnsAnnouncer::MdnsAnnouncer(Options o)
    : opts_(std::move(o)), responder_(opts_.hostLabel.empty() ? mdns::defaultHostLabel() : opts_.hostLabel) {}

MdnsAnnouncer::~MdnsAnnouncer() {
  quit_ = true;
  wake();
  if (thread_.joinable()) thread_.join();
  for (int fd : {listen_, wake_, udp_})
    if (fd >= 0) ::close(fd);
}

void MdnsAnnouncer::wake() {
  uint64_t one = 1;
  if (wake_ >= 0) (void)!::write(wake_, &one, sizeof one);
}

bool MdnsAnnouncer::open(std::string* error) {
  static std::atomic<int> count{0};
  socketName_ = "manatee-dnssd-" + std::to_string(::getpid()) + "-" + std::to_string(count++);
  listen_ = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  wake_ = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  sockaddr_un a{};
  a.sun_family = AF_UNIX;
  std::memcpy(a.sun_path + 1, socketName_.data(), socketName_.size());
  socklen_t len = socklen_t(offsetof(sockaddr_un, sun_path) + 1 + socketName_.size());
  if (listen_ < 0 || wake_ < 0 || ::bind(listen_, reinterpret_cast<sockaddr*>(&a), len) != 0 ||
      ::listen(listen_, 8) != 0) {
    if (error) *error = std::string("dns-sd socket: ") + std::strerror(errno);
    return false;
  }
  thread_ = std::thread([this] { run(); });
  return true;
}

void MdnsAnnouncer::withdrawAll() {
  std::unique_lock<std::mutex> lock(mu_);
  if (!thread_.joinable()) return;
  withdraw_ = true;
  wake();
  cv_.wait_for(lock, std::chrono::seconds(1), [&] { return !withdraw_; });
}

void MdnsAnnouncer::receive(std::vector<uint8_t> data, int ifindex, uint32_t from, uint16_t fromPort) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    incoming_.push_back({std::move(data), ifindex, from, fromPort});
  }
  wake();
}

std::vector<mdns::Responder::Service> MdnsAnnouncer::services() const {
  std::lock_guard<std::mutex> lock(mu_);
  return responder_.services();
}

std::string MdnsAnnouncer::hostName() const {
  std::lock_guard<std::mutex> lock(mu_);
  return responder_.hostName();
}

// Called with mu_ held.
bool MdnsAnnouncer::readClient(Client& c, int64_t now) {
  uint8_t buf[MANATEE_DNSSD_MAX_MESSAGE];
  ssize_t n = ::recv(c.fd, buf, sizeof buf, 0);
  if (n == 0) return false;
  if (n < 0) return errno == EAGAIN || errno == EINTR;
  if (c.id) return true;  // nothing more is expected
  c.buf.insert(c.buf.end(), buf, buf + n);
  if (c.buf.size() < 4) return true;
  const uint8_t* p = c.buf.data();
  size_t len = (size_t(p[0]) << 24) | (size_t(p[1]) << 16) | (size_t(p[2]) << 8) | p[3];
  if (len > MANATEE_DNSSD_MAX_MESSAGE) return false;
  if (c.buf.size() < 4 + len) return true;
  size_t at = 4, end = 4 + len;
  auto field = [&](std::string& out) {
    if (at + 2 > end) return false;
    size_t n = (size_t(p[at]) << 8) | p[at + 1];
    if (at + 2 + n > end) return false;
    out.assign(reinterpret_cast<const char*>(p + at + 2), n);
    at += 2 + n;
    return true;
  };
  std::string name, type, txt;
  bool ok = field(name) && field(type) && at + 2 <= end;
  uint16_t port = ok ? uint16_t((p[at] << 8) | p[at + 1]) : 0;
  at += 2;
  ok = ok && field(txt) && !name.empty() && name.size() <= 63 && !type.empty();
  if (ok) {
    // The whole name must be writable in a packet ("_x._tcp" and so on).
    std::vector<uint8_t> scratch;
    ok = type[0] == '_' && mdns::encodeName(mdns::escapeLabel(name) + "." + type + ".local", scratch);
  }
  uint8_t answer = ok ? 0 : 1;
  if (ok) {
    responder_.setInterfaces(opts_.interfaces ? opts_.interfaces() : mdns::interfaces(), now);
    c.id = responder_.add(name, type, port, std::vector<uint8_t>(txt.begin(), txt.end()), now);
  } else {
    LOGW("mdns: a bad registration from libdns_sd");
  }
  (void)!::send(c.fd, &answer, 1, MSG_NOSIGNAL);
  return ok;
}

void MdnsAnnouncer::openUdp() {
  int s = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (s < 0) return;
  int one = 1, ttl = 255;
  ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(mdns::kPort);
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
    LOGW("mdns: cannot listen on port %d: %s", mdns::kPort, std::strerror(errno));
    ::close(s);
    udpRetryAt_ = nowMs() + 5000;
    return;
  }
  ::setsockopt(s, IPPROTO_IP, IP_PKTINFO, &one, sizeof one);
  ::setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
  ::setsockopt(s, IPPROTO_IP, IP_TTL, &ttl, sizeof ttl);
  ::setsockopt(s, IPPROTO_IP, IP_MULTICAST_LOOP, &one, sizeof one);
  udp_ = s;
  joined_.clear();
  joinGroups();
}

void MdnsAnnouncer::closeUdp() {
  if (udp_ >= 0) ::close(udp_);
  udp_ = -1;
  joined_.clear();
}

void MdnsAnnouncer::joinGroups() {
  std::vector<int> now;
  for (const mdns::Iface& i : responder_.ifaces()) {
    if (std::find(joined_.begin(), joined_.end(), i.index) != joined_.end()) {
      now.push_back(i.index);
      continue;
    }
    ip_mreqn mr{};
    mr.imr_multiaddr.s_addr = htonl(mdns::kGroup);
    mr.imr_ifindex = i.index;
    if (::setsockopt(udp_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof mr) == 0 || errno == EADDRINUSE)
      now.push_back(i.index);
    else
      LOGW("mdns: cannot join the group on %s: %s", i.name.c_str(), std::strerror(errno));
  }
  joined_ = now;
}

void MdnsAnnouncer::sendPacket(const mdns::Responder::Packet& p) {
  if (p.data.empty()) return;
  if (opts_.send) {
    opts_.send(p);
    return;
  }
  if (udp_ < 0) return;
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(p.port);
  a.sin_addr.s_addr = htonl(p.to ? p.to : mdns::kGroup);
  if (!p.to) {
    ip_mreqn mr{};
    mr.imr_ifindex = p.ifindex;
    ::setsockopt(udp_, IPPROTO_IP, IP_MULTICAST_IF, &mr, sizeof mr);
  }
  if (::sendto(udp_, p.data.data(), p.data.size(), 0, reinterpret_cast<sockaddr*>(&a), sizeof a) < 0)
    LOGD("mdns: send: %s", std::strerror(errno));
}

// Called with mu_ held.
void MdnsAnnouncer::readUdp(int64_t now) {
  uint8_t buf[9000];
  for (int i = 0; i < 64; ++i) {
    sockaddr_in from{};
    alignas(cmsghdr) char control[128];
    iovec iov{buf, sizeof buf};
    msghdr mh{};
    mh.msg_name = &from;
    mh.msg_namelen = sizeof from;
    mh.msg_iov = &iov;
    mh.msg_iovlen = 1;
    mh.msg_control = control;
    mh.msg_controllen = sizeof control;
    ssize_t n = ::recvmsg(udp_, &mh, 0);
    if (n <= 0) return;
    int ifindex = 0;
    for (cmsghdr* c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c))
      if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO)
        ifindex = reinterpret_cast<in_pktinfo*>(CMSG_DATA(c))->ipi_ifindex;
    responder_.receive(buf, size_t(n), ifindex, ntohl(from.sin_addr.s_addr), ntohs(from.sin_port), now);
  }
}

void MdnsAnnouncer::run() {
  int64_t nextScan = 0;
  std::vector<pollfd> fds;
  while (!quit_) {
    int64_t now = nowMs(), next;
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (withdraw_) {
        for (Client& c : clients_) {
          if (c.id) responder_.remove(c.id, now);
          ::close(c.fd);
        }
        clients_.clear();
        withdraw_ = false;
        cv_.notify_all();
      }
      for (Incoming& in : incoming_)
        responder_.receive(in.data.data(), in.data.size(), in.ifindex, in.from, in.fromPort, now);
      incoming_.clear();
      if (now >= nextScan) {
        if (!responder_.idle()) {
          responder_.setInterfaces(opts_.interfaces ? opts_.interfaces() : mdns::interfaces(), now);
          if (udp_ >= 0) joinGroups();
        }
        nextScan = now + 5000;
      }
      if (!responder_.idle() && udp_ < 0 && !opts_.send && now >= udpRetryAt_) openUdp();
      for (const auto& p : responder_.due(now)) sendPacket(p);
      if (responder_.idle() && udp_ >= 0) closeUdp();
      next = std::min(responder_.nextAt(), nextScan);
    }
    fds.clear();
    fds.push_back({listen_, POLLIN, 0});
    fds.push_back({wake_, POLLIN, 0});
    fds.push_back({udp_, POLLIN, 0});  // ignored while -1
    for (const Client& c : clients_) fds.push_back({c.fd, POLLIN, 0});
    int timeout = int(std::clamp<int64_t>(next - now, 0, 1000));
    if (::poll(fds.data(), fds.size(), timeout) < 0 && errno != EINTR) break;
    now = nowMs();
    if (fds[1].revents & POLLIN) {
      uint64_t v;
      (void)!::read(wake_, &v, sizeof v);
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (fds[0].revents & POLLIN)
      for (int c; (c = ::accept4(listen_, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK)) >= 0;) {
        // Only this user's programs (UxPlay is our child), and only a few.
        ucred cred{};
        socklen_t len = sizeof cred;
        bool ok = ::getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0 && cred.uid == ::getuid();
        if (!ok || clients_.size() >= kMaxClients) {
          LOGW("mdns: refused a libdns_sd connection (%s)", ok ? "too many" : "another user");
          ::close(c);
          continue;
        }
        clients_.push_back({c, {}, 0, now});
      }
    if (udp_ >= 0 && fds[2].fd == udp_ && (fds[2].revents & POLLIN)) readUdp(now);
    // The clients polled are the first ones in clients_ (new ones come after).
    size_t polled = fds.size() - 3;
    for (size_t i = 0, k = 0; k < polled; ++k) {
      Client& c = clients_[i];
      short ev = fds[3 + k].revents;
      bool stale = !c.id && now - c.since > kRegisterMs;
      if (stale || ((ev & (POLLIN | POLLHUP | POLLERR)) && !readClient(c, now))) {
        if (c.id) responder_.remove(c.id, now);
        ::close(c.fd);
        clients_.erase(clients_.begin() + std::ptrdiff_t(i));
      } else {
        ++i;
      }
    }
  }
  // Closing: goodbyes for whatever is still announced.
  std::lock_guard<std::mutex> lock(mu_);
  int64_t now = nowMs();
  for (Client& c : clients_) {
    if (c.id) responder_.remove(c.id, now);
    ::close(c.fd);
  }
  clients_.clear();
  // Both copies of each goodbye, the second after a shorter wait.
  std::vector<mdns::Responder::Packet> first = responder_.due(now);
  for (const auto& p : first) sendPacket(p);
  if (!first.empty() && !opts_.send) std::this_thread::sleep_for(std::chrono::milliseconds(100));
  for (const auto& p : responder_.due(now + 250)) sendPacket(p);
  withdraw_ = false;
  cv_.notify_all();
}

}  // namespace mt::media
