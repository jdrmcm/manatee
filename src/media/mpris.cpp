#include "media/mpris.h"

#include <dbus/dbus.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

#include "core/log.h"

namespace mt::media {

using mpris::Command;
using mpris::State;
using mpris::Status;

namespace {

constexpr const char* kPath = "/org/mpris/MediaPlayer2";
constexpr const char* kRoot = "org.mpris.MediaPlayer2";
constexpr const char* kPlayer = "org.mpris.MediaPlayer2.Player";
constexpr const char* kName = "org.mpris.MediaPlayer2.manatee";
constexpr const char* kBluez = "org.bluez";
constexpr const char* kBluezMedia = "org.bluez.Media1";
constexpr const char* kObjectManager = "org.freedesktop.DBus.ObjectManager";
// A position this far from where a listener thinks it is counts as a jump.
constexpr double kJumpS = 1.0;

constexpr const char* kIntrospection =
    DBUS_INTROSPECT_1_0_XML_DOCTYPE_DECL_NODE
    R"(<node>
 <interface name="org.freedesktop.DBus.Introspectable">
  <method name="Introspect"><arg name="xml" type="s" direction="out"/></method>
 </interface>
 <interface name="org.freedesktop.DBus.Properties">
  <method name="Get"><arg name="interface" type="s" direction="in"/><arg name="name" type="s" direction="in"/><arg name="value" type="v" direction="out"/></method>
  <method name="GetAll"><arg name="interface" type="s" direction="in"/><arg name="values" type="a{sv}" direction="out"/></method>
  <method name="Set"><arg name="interface" type="s" direction="in"/><arg name="name" type="s" direction="in"/><arg name="value" type="v" direction="in"/></method>
  <signal name="PropertiesChanged"><arg name="interface" type="s"/><arg name="changed" type="a{sv}"/><arg name="invalidated" type="as"/></signal>
 </interface>
 <interface name="org.mpris.MediaPlayer2">
  <method name="Raise"/>
  <method name="Quit"/>
  <property name="CanQuit" type="b" access="read"/>
  <property name="CanRaise" type="b" access="read"/>
  <property name="HasTrackList" type="b" access="read"/>
  <property name="Identity" type="s" access="read"/>
  <property name="DesktopEntry" type="s" access="read"/>
  <property name="SupportedUriSchemes" type="as" access="read"/>
  <property name="SupportedMimeTypes" type="as" access="read"/>
 </interface>
 <interface name="org.mpris.MediaPlayer2.Player">
  <method name="Next"/>
  <method name="Previous"/>
  <method name="Pause"/>
  <method name="PlayPause"/>
  <method name="Stop"/>
  <method name="Play"/>
  <method name="Seek"><arg name="Offset" type="x" direction="in"/></method>
  <method name="SetPosition"><arg name="TrackId" type="o" direction="in"/><arg name="Position" type="x" direction="in"/></method>
  <method name="OpenUri"><arg name="Uri" type="s" direction="in"/></method>
  <signal name="Seeked"><arg name="Position" type="x"/></signal>
  <property name="PlaybackStatus" type="s" access="read"/>
  <property name="Metadata" type="a{sv}" access="read"/>
  <property name="Position" type="x" access="read"><annotation name="org.freedesktop.DBus.Property.EmitsChangedSignal" value="false"/></property>
  <property name="Rate" type="d" access="readwrite"/>
  <property name="MinimumRate" type="d" access="read"/>
  <property name="MaximumRate" type="d" access="read"/>
  <property name="Volume" type="d" access="readwrite"/>
  <property name="CanGoNext" type="b" access="read"/>
  <property name="CanGoPrevious" type="b" access="read"/>
  <property name="CanPlay" type="b" access="read"/>
  <property name="CanPause" type="b" access="read"/>
  <property name="CanSeek" type="b" access="read"/>
  <property name="CanControl" type="b" access="read"><annotation name="org.freedesktop.DBus.Property.EmitsChangedSignal" value="false"/></property>
 </interface>
</node>
)";

const char* const kRootProps[] = {"CanQuit",      "CanRaise",            "HasTrackList",      "Identity",
                                  "DesktopEntry", "SupportedUriSchemes", "SupportedMimeTypes"};
// BlueZ sets the position back to 0 when it reads the metadata, so the
// position comes after it.
const char* const kPlayerProps[] = {"PlaybackStatus", "Metadata",    "Position",  "Rate",          "MinimumRate",
                                    "MaximumRate",    "Volume",      "CanGoNext", "CanGoPrevious", "CanPlay",
                                    "CanPause",       "CanSeek",     "CanControl"};

const char* statusName(Status s) {
  return s == Status::Playing ? "Playing" : s == Status::Paused ? "Paused" : "Stopped";
}

// libdbus ends the process when it is handed text that is not UTF-8, and a
// file name can be anything.
std::string utf8(std::string s) {
  s = s.c_str();  // nothing after a zero byte
  while (!dbus_validate_utf8(s.c_str(), nullptr)) {
    // Replace the first byte that breaks it.
    size_t ok = 0;
    while (ok < s.size()) {
      unsigned char c = static_cast<unsigned char>(s[ok]);
      size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
      if (n == 0 || ok + n > s.size() || !dbus_validate_utf8(s.substr(ok, n).c_str(), nullptr)) break;
      ok += n;
    }
    if (ok >= s.size()) return {};
    s[ok] = '?';
  }
  return s;
}

int64_t micros(double seconds) { return int64_t(std::llround(std::max(0.0, seconds) * 1e6)); }

std::string trackPath(uint64_t track) { return "/manatee/track/" + std::to_string(track); }

// ------------------------------------------------------------- values

void putVariant(DBusMessageIter* it, int type, const void* value) {
  const char sig[] = {char(type), 0};
  DBusMessageIter v;
  dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, sig, &v);
  dbus_message_iter_append_basic(&v, type, value);
  dbus_message_iter_close_container(it, &v);
}

void putText(DBusMessageIter* it, const char* s, int type = DBUS_TYPE_STRING) { putVariant(it, type, &s); }

void putBool(DBusMessageIter* it, bool b) {
  dbus_bool_t v = b;
  putVariant(it, DBUS_TYPE_BOOLEAN, &v);
}

void putNumber(DBusMessageIter* it, double d) { putVariant(it, DBUS_TYPE_DOUBLE, &d); }

void putTime(DBusMessageIter* it, double seconds) {
  dbus_int64_t v = micros(seconds);
  putVariant(it, DBUS_TYPE_INT64, &v);
}

void putTexts(DBusMessageIter* it, const std::vector<std::string>& list) {
  DBusMessageIter v, a;
  dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "as", &v);
  dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "s", &a);
  for (auto& s : list) {
    const char* c = s.c_str();
    dbus_message_iter_append_basic(&a, DBUS_TYPE_STRING, &c);
  }
  dbus_message_iter_close_container(&v, &a);
  dbus_message_iter_close_container(it, &v);
}

// One {name, value} of an a{sv}; `put` writes the value.
template <class F>
void putEntry(DBusMessageIter* dict, const char* key, F put) {
  DBusMessageIter e;
  dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &e);
  dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &key);
  put(&e);
  dbus_message_iter_close_container(dict, &e);
}

void putMetadata(DBusMessageIter* it, const State& s, uint64_t track) {
  DBusMessageIter v, d;
  dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "a{sv}", &v);
  dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "{sv}", &d);
  if (s.status != Status::Stopped) {
    std::string id = trackPath(track);
    putEntry(&d, "mpris:trackid", [&](auto* e) { putText(e, id.c_str(), DBUS_TYPE_OBJECT_PATH); });
    putEntry(&d, "xesam:title", [&](auto* e) { putText(e, s.title.c_str()); });
    if (!s.artist.empty()) putEntry(&d, "xesam:artist", [&](auto* e) { putTexts(e, {s.artist}); });
    if (s.length > 0) putEntry(&d, "mpris:length", [&](auto* e) { putTime(e, s.length); });
  }
  dbus_message_iter_close_container(&v, &d);
  dbus_message_iter_close_container(it, &v);
}

// The property as a variant; false (nothing written) for a name neither
// interface has.
bool putProperty(DBusMessageIter* it, const std::string& iface, const std::string& name, const State& s,
                 uint64_t track) {
  if (iface == kRoot) {
    if (name == "CanQuit" || name == "CanRaise" || name == "HasTrackList") putBool(it, false);
    else if (name == "Identity") putText(it, "Manatee");
    else if (name == "DesktopEntry") putText(it, "manatee");
    else if (name == "SupportedUriSchemes" || name == "SupportedMimeTypes") putTexts(it, {});
    else return false;
    return true;
  }
  if (iface != kPlayer) return false;
  if (name == "PlaybackStatus") putText(it, statusName(s.status));
  else if (name == "Metadata") putMetadata(it, s, track);
  else if (name == "Position") putTime(it, s.position);
  else if (name == "Rate" || name == "MinimumRate" || name == "MaximumRate") putNumber(it, 1.0);
  else if (name == "Volume") putNumber(it, s.volume);
  else if (name == "CanGoNext") putBool(it, s.canNext);
  else if (name == "CanGoPrevious") putBool(it, s.canPrevious);
  else if (name == "CanPlay") putBool(it, s.canPlay);
  else if (name == "CanPause") putBool(it, s.canPause);
  else if (name == "CanSeek") putBool(it, s.canSeek);
  else if (name == "CanControl") putBool(it, true);
  else return false;
  return true;
}

struct MessageDeleter {
  void operator()(DBusMessage* m) const { dbus_message_unref(m); }
};
using MessagePtr = std::unique_ptr<DBusMessage, MessageDeleter>;

MessagePtr busCall(const char* member) {
  return MessagePtr(dbus_message_new_method_call(DBUS_SERVICE_DBUS, DBUS_PATH_DBUS, DBUS_INTERFACE_DBUS, member));
}

// A message for BlueZ that does not start bluetoothd where it is off.
MessagePtr bluezCall(const char* path, const char* iface, const char* member) {
  MessagePtr m(dbus_message_new_method_call(kBluez, path, iface, member));
  if (m) dbus_message_set_auto_start(m.get(), FALSE);
  return m;
}

std::string errorOf(DBusMessage* reply) {
  const char* name = dbus_message_get_error_name(reply);
  const char* text = nullptr;
  dbus_message_get_args(reply, nullptr, DBUS_TYPE_STRING, &text, DBUS_TYPE_INVALID);
  return std::string(name ? name : "error") + (text && *text ? std::string(": ") + text : "");
}

bool isError(DBusMessage* reply) { return dbus_message_get_type(reply) == DBUS_MESSAGE_TYPE_ERROR; }

// True when the a{sa{sv}} at `it` (an object's interfaces) has `name`.
bool hasInterface(DBusMessageIter* it, const char* name) {
  if (dbus_message_iter_get_arg_type(it) != DBUS_TYPE_ARRAY) return false;
  DBusMessageIter a, e;
  for (dbus_message_iter_recurse(it, &a); dbus_message_iter_get_arg_type(&a) == DBUS_TYPE_DICT_ENTRY;
       dbus_message_iter_next(&a)) {
    dbus_message_iter_recurse(&a, &e);
    if (dbus_message_iter_get_arg_type(&e) != DBUS_TYPE_STRING) continue;
    const char* s;
    dbus_message_iter_get_basic(&e, &s);
    if (std::strcmp(s, name) == 0) return true;
  }
  return false;
}

}  // namespace

// ---------------------------------------------------------------- a bus

// One connection, used only on the thread. libdbus is driven through its
// watches and every call is sent without waiting for the answer, so a
// stuck daemon never holds the thread (or quitting) up.
struct Mpris::Bus {
  Bus(Mpris* m, bool bluez, std::string address) : mpris(m), bluez(bluez), address(std::move(address)) {}
  ~Bus() { close(); }

  Mpris* mpris;
  const bool bluez;  // the system bus, for BlueZ; else the session bus
  const std::string address;
  DBusConnection* conn = nullptr;
  std::vector<DBusWatch*> watches;
  bool up = false;    // the bus answered Hello
  bool lost = false;  // close it when libdbus is done with it
  std::string why;    // it was lost
  std::string lastError;
  Clock::time_point retryAt = Clock::now(), helloBy;
  int backoffMs = 0;
  Shown told;  // what listeners have heard
  // BlueZ's adapters with a Media1, by path: our player is (or is being)
  // registered there. `bluezRun` goes up when bluetoothd comes or goes, so
  // late answers are known.
  std::map<std::string, bool> adapters;
  uint64_t bluezRun = 0;

  const char* label() const { return bluez ? "system bus" : "session bus"; }

  // One line per new reason, not one per try.
  void failed(const std::string& e) {
    if (e != lastError) LOGW("media keys: no %s (%s)", label(), e.c_str());
    lastError = e;
    backoffMs = backoffMs == 0 ? mpris->o_.retryMs : std::min(backoffMs * 2, mpris->o_.maxRetryMs);
    retryAt = Clock::now() + std::chrono::milliseconds(backoffMs);
  }

  void open() {
    DBusError err = DBUS_ERROR_INIT;
    conn = dbus_connection_open_private(address.c_str(), &err);
    if (!conn) {
      failed(err.message ? err.message : "no connection");
      dbus_error_free(&err);
      return;
    }
    up = lost = false;
    dbus_connection_set_exit_on_disconnect(conn, FALSE);
    dbus_connection_set_watch_functions(conn, addWatch, removeWatch, nullptr, this, nullptr);
    dbus_connection_add_filter(conn, onSignal, this, nullptr);
    static const DBusObjectPathVTable table = {nullptr, onCall, nullptr, nullptr, nullptr, nullptr};
    dbus_connection_register_object_path(conn, kPath, &table, this);
    helloBy = Clock::now() + std::chrono::milliseconds(mpris->o_.helloMs);
    call(busCall("Hello"), [this](DBusMessage* r) {
      const char* name = nullptr;
      if (isError(r) || !dbus_message_get_args(r, nullptr, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID)) {
        drop(errorOf(r));
        return;
      }
      dbus_bus_set_unique_name(conn, name);
      up = true;
      told = mpris->shown();
      bluez ? startBluez() : requestName(kName);
    });
  }

  void close() {
    if (!conn) return;
    dbus_connection_close(conn);
    dbus_connection_unref(conn);
    conn = nullptr;
    watches.clear();
    adapters.clear();
    ++bluezRun;
    up = lost = false;
  }

  void drop(const std::string& reason) {
    if (!lost) why = reason;
    lost = true;
  }

  // Sends `m` and runs `done` with the answer (or the error) later, from
  // dispatch.
  void call(MessagePtr m, std::function<void(DBusMessage*)> done) {
    DBusPendingCall* p = nullptr;
    if (!m || !dbus_connection_send_with_reply(conn, m.get(), &p, DBUS_TIMEOUT_INFINITE) || !p) return;
    using Fn = std::function<void(DBusMessage*)>;
    dbus_pending_call_set_notify(
        p,
        [](DBusPendingCall* p, void* fn) {
          if (MessagePtr r{dbus_pending_call_steal_reply(p)}) (*static_cast<Fn*>(fn))(r.get());
        },
        new Fn(std::move(done)), [](void* fn) { delete static_cast<Fn*>(fn); });
    dbus_pending_call_unref(p);
  }

  void send(MessagePtr m) {
    if (m) dbus_connection_send(conn, m.get(), nullptr);
  }

  // ------------------------------------------------------ session bus

  void requestName(const std::string& name) {
    MessagePtr m = busCall("RequestName");
    const char* n = name.c_str();
    dbus_uint32_t flags = DBUS_NAME_FLAG_DO_NOT_QUEUE;
    dbus_message_append_args(m.get(), DBUS_TYPE_STRING, &n, DBUS_TYPE_UINT32, &flags, DBUS_TYPE_INVALID);
    call(std::move(m), [this, name](DBusMessage* r) {
      dbus_uint32_t got = 0;
      if (isError(r) || !dbus_message_get_args(r, nullptr, DBUS_TYPE_UINT32, &got, DBUS_TYPE_INVALID)) {
        LOGW("media keys: no name on the session bus (%s)", errorOf(r).c_str());
        return;
      }
      if (got == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER || got == DBUS_REQUEST_NAME_REPLY_ALREADY_OWNER) {
        worked();
        LOGI("media keys: on the session bus as %s", name.c_str());
      } else if (name == kName) {
        // Another copy of the app has it.
        requestName(std::string(kName) + ".instance" + std::to_string(::getpid()));
      } else {
        LOGW("media keys: the names on the session bus are taken");
      }
    });
  }

  void worked() {
    backoffMs = 0;
    lastError.clear();
  }

  // ------------------------------------------------------------ BlueZ

  void startBluez() {
    worked();
    // Before the first question, so nothing slips between.
    dbus_bus_add_match(conn,
                       "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                       "member='NameOwnerChanged',arg0='org.bluez'",
                       nullptr);
    dbus_bus_add_match(conn, "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager'",
                       nullptr);
    findAdapters();
  }

  void findAdapters() {
    call(bluezCall("/", kObjectManager, "GetManagedObjects"), [this, run = bluezRun](DBusMessage* r) {
      if (run != bluezRun) return;
      if (isError(r)) {
        // Not running: NameOwnerChanged tells when it starts.
        LOGI("media keys: no BlueZ for headphone buttons (%s)", errorOf(r).c_str());
        return;
      }
      DBusMessageIter it, a, e;
      if (!dbus_message_iter_init(r, &it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY) return;
      for (dbus_message_iter_recurse(&it, &a); dbus_message_iter_get_arg_type(&a) == DBUS_TYPE_DICT_ENTRY;
           dbus_message_iter_next(&a)) {
        dbus_message_iter_recurse(&a, &e);
        adapterAt(&e);
      }
    });
  }

  // An object path followed by its interfaces: an adapter if one is Media1.
  void adapterAt(DBusMessageIter* it) {
    if (dbus_message_iter_get_arg_type(it) != DBUS_TYPE_OBJECT_PATH) return;
    const char* path;
    dbus_message_iter_get_basic(it, &path);
    std::string p = path;
    if (dbus_message_iter_next(it) && hasInterface(it, kBluezMedia)) registerOn(p);
  }

  void registerOn(const std::string& adapter) {
    if (!adapters.emplace(adapter, false).second) return;
    MessagePtr m = bluezCall(adapter.c_str(), kBluezMedia, "RegisterPlayer");
    DBusMessageIter it, d;
    dbus_message_iter_init_append(m.get(), &it);
    const char* path = kPath;
    dbus_message_iter_append_basic(&it, DBUS_TYPE_OBJECT_PATH, &path);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &d);
    // BlueZ reads the state from here once, then follows the signals.
    Shown s = told;
    s.position = mpris->shown().position;
    putEntry(&d, "Identity", [&](auto* e) { putProperty(e, kRoot, "Identity", s, s.track); });
    for (const char* n : kPlayerProps) putEntry(&d, n, [&](auto* e) { putProperty(e, kPlayer, n, s, s.track); });
    dbus_message_iter_close_container(&it, &d);
    call(std::move(m), [this, adapter, run = bluezRun](DBusMessage* r) {
      auto at = adapters.find(adapter);
      if (run != bluezRun || at == adapters.end()) return;
      if (isError(r) && !dbus_message_is_error(r, "org.bluez.Error.AlreadyExists")) {
        LOGW("media keys: BlueZ on %s refused the player (%s)", adapter.c_str(), errorOf(r).c_str());
        return;
      }
      at->second = true;
      LOGI("media keys: BlueZ on %s sends headphone buttons here", adapter.c_str());
    });
  }

  void signal(DBusMessage* m) {
    if (dbus_message_is_signal(m, DBUS_INTERFACE_LOCAL, "Disconnected")) {
      drop("the connection closed");
      return;
    }
    if (!bluez || !up) return;
    if (dbus_message_is_signal(m, DBUS_INTERFACE_DBUS, "NameOwnerChanged") &&
        dbus_message_has_sender(m, DBUS_SERVICE_DBUS)) {
      const char *name, *was, *now;
      if (!dbus_message_get_args(m, nullptr, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &was, DBUS_TYPE_STRING, &now,
                                 DBUS_TYPE_INVALID) ||
          std::strcmp(name, kBluez) != 0)
        return;
      adapters.clear();
      ++bluezRun;
      LOGI("media keys: BlueZ %s", *now ? "started" : "stopped");
      if (*now) findAdapters();
    } else if (dbus_message_is_signal(m, kObjectManager, "InterfacesAdded")) {
      DBusMessageIter it;
      if (dbus_message_iter_init(m, &it)) adapterAt(&it);
    } else if (dbus_message_is_signal(m, kObjectManager, "InterfacesRemoved")) {
      const char* path;
      char** names = nullptr;
      int n = 0;
      if (!dbus_message_get_args(m, nullptr, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING, &names,
                                 &n, DBUS_TYPE_INVALID))
        return;
      for (int i = 0; i < n; ++i)
        if (std::strcmp(names[i], kBluezMedia) == 0 && adapters.erase(path))
          LOGI("media keys: the Bluetooth adapter %s went away", path);
      dbus_free_string_array(names);
    }
  }

  // ------------------------------------------------------- the object

  // Tells listeners what changed since they last heard.
  void publish() {
    if (!up) return;
    const Shown now = mpris->shown();
    std::vector<const char*> names;
    if (now.status != told.status) names.push_back("PlaybackStatus");
    if (!sameTrack(now, told)) names.push_back("Metadata");
    if (now.volume != told.volume) names.push_back("Volume");
    if (now.canNext != told.canNext) names.push_back("CanGoNext");
    if (now.canPrevious != told.canPrevious) names.push_back("CanGoPrevious");
    if (now.canPlay != told.canPlay) names.push_back("CanPlay");
    if (now.canPause != told.canPause) names.push_back("CanPause");
    if (now.canSeek != told.canSeek) names.push_back("CanSeek");
    bool jumped = now.jumps != told.jumps;
    told = now;
    if (bluez && adapters.empty()) return;  // nobody listens
    if (!names.empty()) {
      MessagePtr m(dbus_message_new_signal(kPath, DBUS_INTERFACE_PROPERTIES, "PropertiesChanged"));
      DBusMessageIter it, d;
      dbus_message_iter_init_append(m.get(), &it);
      const char* iface = kPlayer;
      dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &iface);
      dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &d);
      for (const char* n : names) putEntry(&d, n, [&](auto* e) { putProperty(e, kPlayer, n, now, now.track); });
      dbus_message_iter_close_container(&it, &d);
      dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &d);
      dbus_message_iter_close_container(&it, &d);
      send(std::move(m));
    }
    if (jumped) {
      MessagePtr m(dbus_message_new_signal(kPath, kPlayer, "Seeked"));
      dbus_int64_t at = micros(now.position);
      dbus_message_append_args(m.get(), DBUS_TYPE_INT64, &at, DBUS_TYPE_INVALID);
      send(std::move(m));
    }
  }

  void command(Command::Kind k, const char* name, double value = 0) {
    LOGI("media keys: %s (%s)", name, bluez ? "headphones" : "session bus");
    if (mpris->o_.onCommand) mpris->o_.onCommand({k, value});
  }

  MessagePtr error(DBusMessage* m, const char* name, const std::string& text) {
    return MessagePtr(dbus_message_new_error(m, name, text.c_str()));
  }

  // The answer to a method call, or none when the object has no such method.
  MessagePtr answer(DBusMessage* m) {
    auto is = [m](const char* iface, const char* member) { return dbus_message_is_method_call(m, iface, member); };
    auto ok = [m] { return MessagePtr(dbus_message_new_method_return(m)); };
    if (is(DBUS_INTERFACE_INTROSPECTABLE, "Introspect")) {
      MessagePtr r = ok();
      dbus_message_append_args(r.get(), DBUS_TYPE_STRING, &kIntrospection, DBUS_TYPE_INVALID);
      return r;
    }
    if (is(kRoot, "Raise") || is(kRoot, "Quit")) return ok();  // CanRaise and CanQuit are false
    static const struct {
      const char* name;
      Command::Kind kind;
    } kButtons[] = {{"Play", Command::Play},           {"Pause", Command::Pause}, {"PlayPause", Command::PlayPause},
                    {"Stop", Command::Stop},           {"Next", Command::Next},   {"Previous", Command::Previous}};
    for (auto& b : kButtons)
      if (is(kPlayer, b.name)) {
        command(b.kind, b.name);
        return ok();
      }
    if (is(kPlayer, "Seek")) {
      dbus_int64_t by;
      if (!dbus_message_get_args(m, nullptr, DBUS_TYPE_INT64, &by, DBUS_TYPE_INVALID))
        return error(m, DBUS_ERROR_INVALID_ARGS, "Seek takes an offset");
      command(Command::Seek, "Seek", double(by) / 1e6);
      return ok();
    }
    if (is(kPlayer, "SetPosition")) {
      const char* track;
      dbus_int64_t to;
      if (!dbus_message_get_args(m, nullptr, DBUS_TYPE_OBJECT_PATH, &track, DBUS_TYPE_INT64, &to, DBUS_TYPE_INVALID))
        return error(m, DBUS_ERROR_INVALID_ARGS, "SetPosition takes a track and a position");
      // The spec: not for a video that is no longer the one playing, nor
      // past its ends.
      Shown s = mpris->shown();
      if (s.status != Status::Stopped && trackPath(s.track) == track && to >= 0 &&
          (s.length <= 0 || double(to) / 1e6 <= s.length))
        command(Command::SetPosition, "SetPosition", double(to) / 1e6);
      return ok();
    }
    if (is(kPlayer, "OpenUri")) return error(m, DBUS_ERROR_NOT_SUPPORTED, "Manatee opens no addresses from here");
    if (is(DBUS_INTERFACE_PROPERTIES, "Get")) {
      const char *iface, *name;
      if (!dbus_message_get_args(m, nullptr, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID))
        return error(m, DBUS_ERROR_INVALID_ARGS, "Get takes an interface and a property");
      MessagePtr r = ok();
      DBusMessageIter it;
      dbus_message_iter_init_append(r.get(), &it);
      Shown s = mpris->shown();
      if (!putProperty(&it, iface, name, s, s.track))
        return error(m, DBUS_ERROR_UNKNOWN_PROPERTY, std::string("No property ") + name);
      return r;
    }
    if (is(DBUS_INTERFACE_PROPERTIES, "GetAll")) {
      const char* iface;
      if (!dbus_message_get_args(m, nullptr, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID))
        return error(m, DBUS_ERROR_INVALID_ARGS, "GetAll takes an interface");
      bool root = std::strcmp(iface, kRoot) == 0;
      if (!root && std::strcmp(iface, kPlayer) != 0)
        return error(m, DBUS_ERROR_UNKNOWN_INTERFACE, std::string("No interface ") + iface);
      MessagePtr r = ok();
      DBusMessageIter it, d;
      dbus_message_iter_init_append(r.get(), &it);
      dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &d);
      Shown s = mpris->shown();
      auto put = [&](const char* n) { putEntry(&d, n, [&](auto* e) { putProperty(e, iface, n, s, s.track); }); };
      if (root)
        for (const char* n : kRootProps) put(n);
      else
        for (const char* n : kPlayerProps) put(n);
      dbus_message_iter_close_container(&it, &d);
      return r;
    }
    if (is(DBUS_INTERFACE_PROPERTIES, "Set")) return set(m);
    return nullptr;
  }

  MessagePtr set(DBusMessage* m) {
    DBusMessageIter it, v;
    if (!dbus_message_has_signature(m, "ssv") || !dbus_message_iter_init(m, &it))
      return error(m, DBUS_ERROR_INVALID_ARGS, "Set takes an interface, a property and a value");
    const char *iface, *name;
    dbus_message_iter_get_basic(&it, &iface);
    dbus_message_iter_next(&it);
    dbus_message_iter_get_basic(&it, &name);
    dbus_message_iter_next(&it);
    dbus_message_iter_recurse(&it, &v);
    bool volume = std::strcmp(name, "Volume") == 0;
    if (std::strcmp(iface, kPlayer) != 0 || (!volume && std::strcmp(name, "Rate") != 0))
      return error(m, DBUS_ERROR_PROPERTY_READ_ONLY, std::string("Cannot set ") + name);
    if (dbus_message_iter_get_arg_type(&v) != DBUS_TYPE_DOUBLE)
      return error(m, DBUS_ERROR_INVALID_ARGS, std::string(name) + " is a number");
    double d;
    dbus_message_iter_get_basic(&v, &d);
    // The only rate is 1, so setting it changes nothing.
    if (volume && std::isfinite(d)) command(Command::Volume, "Volume", std::clamp(d, 0.0, 1.0));
    return MessagePtr(dbus_message_new_method_return(m));
  }

  // -------------------------------------------------- libdbus callbacks

  static dbus_bool_t addWatch(DBusWatch* w, void* self) {
    static_cast<Bus*>(self)->watches.push_back(w);
    return TRUE;
  }
  static void removeWatch(DBusWatch* w, void* self) { std::erase(static_cast<Bus*>(self)->watches, w); }
  static DBusHandlerResult onSignal(DBusConnection*, DBusMessage* m, void* self) {
    if (dbus_message_get_type(m) == DBUS_MESSAGE_TYPE_SIGNAL) static_cast<Bus*>(self)->signal(m);
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
  }
  static DBusHandlerResult onCall(DBusConnection*, DBusMessage* m, void* self) {
    if (dbus_message_get_type(m) != DBUS_MESSAGE_TYPE_METHOD_CALL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    Bus* b = static_cast<Bus*>(self);
    MessagePtr r = b->answer(m);
    if (!r) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;  // libdbus answers UnknownMethod
    if (!dbus_message_get_no_reply(m)) b->send(std::move(r));
    return DBUS_HANDLER_RESULT_HANDLED;
  }
};

// ---------------------------------------------------------------- Mpris

Mpris::Options Mpris::fromEnvironment() {
  auto env = [](const char* n) {
    const char* v = std::getenv(n);
    return std::string(v ? v : "");
  };
  Options o;
  o.sessionBus = env("DBUS_SESSION_BUS_ADDRESS");
  // libdbus would start a bus of its own (dbus-launch) when told of none.
  if (std::string dir = env("XDG_RUNTIME_DIR"); o.sessionBus.empty() && !dir.empty())
    o.sessionBus = "unix:path=" + dir + "/bus";
  o.systemBus = env("DBUS_SYSTEM_BUS_ADDRESS");
  if (o.systemBus.empty()) o.systemBus = "unix:path=/var/run/dbus/system_bus_socket";
  return o;
}

Mpris::Mpris(Options o) : o_(std::move(o)), heardAt_(Clock::now()) {
  wakeFd_ = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  thread_ = std::thread([this] { run(); });
}

Mpris::~Mpris() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    stop_ = true;
  }
  wake();
  thread_.join();
  if (wakeFd_ >= 0) ::close(wakeFd_);
}

void Mpris::wake() {
  uint64_t one = 1;
  (void)!::write(wakeFd_, &one, sizeof one);
}

bool Mpris::sameTrack(const Shown& a, const Shown& b) {
  return a.track == b.track && (a.status == Status::Stopped) == (b.status == Status::Stopped) && a.title == b.title &&
         a.artist == b.artist && a.length == b.length;
}

bool Mpris::same(const Shown& a, const Shown& b) {
  return a.status == b.status && a.jumps == b.jumps && sameTrack(a, b) && a.volume == b.volume &&
         a.canPlay == b.canPlay && a.canPause == b.canPause && a.canNext == b.canNext &&
         a.canPrevious == b.canPrevious && a.canSeek == b.canSeek;
}

Mpris::Shown Mpris::shown() {
  std::lock_guard<std::mutex> lock(mu_);
  return state_;
}

void Mpris::setState(State s) {
  bool changed;
  {
    std::lock_guard<std::mutex> lock(mu_);
    Shown n;
    static_cast<State&>(n) = std::move(s);
    if (n.status == Status::Stopped) {
      double volume = n.volume;
      static_cast<State&>(n) = State{};
      n.volume = volume;
    }
    n.jumps = state_.jumps;
    n.track = state_.track;
    bool fresh = n.key != state_.key || (state_.status == Status::Stopped) != (n.status == Status::Stopped);
    if (fresh && n.status != Status::Stopped) ++n.track;
    // The player's idea of the length can waver while it reads the file.
    if (!fresh && std::fabs(n.length - state_.length) < 1) n.length = state_.length;
    n.title = utf8(std::move(n.title));
    n.artist = utf8(std::move(n.artist));
    auto now = Clock::now();
    double heard = heardPos_;
    if (state_.status == Status::Playing) heard += std::chrono::duration<double>(now - heardAt_).count();
    bool track = !sameTrack(n, state_);
    if (track) heard = 0;  // where BlueZ puts a new track
    if (track || n.status != state_.status) {
      heardPos_ = heard;
      heardAt_ = now;
    }
    if (n.position < 0) {
      n.position = fresh ? 0 : state_.position;
    } else if (n.status != Status::Stopped && std::fabs(n.position - heard) > kJumpS) {
      heardPos_ = n.position;
      heardAt_ = now;
      ++n.jumps;
    }
    changed = !same(n, state_);
    state_ = std::move(n);
  }
  if (changed) wake();
}

void Mpris::run() {
  // libdbus would turn SIGPIPE off for the whole program, and the programs
  // it starts; it sends with MSG_NOSIGNAL, so there is no need.
  dbus_connection_set_change_sigpipe(FALSE);
  std::vector<std::unique_ptr<Bus>> buses;
  if (!o_.sessionBus.empty()) buses.push_back(std::make_unique<Bus>(this, false, o_.sessionBus));
  else LOGI("media keys: no session bus");
  if (!o_.systemBus.empty()) buses.push_back(std::make_unique<Bus>(this, true, o_.systemBus));
  std::vector<pollfd> fds;
  std::vector<std::pair<Bus*, DBusWatch*>> who;
  for (;;) {
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (stop_) break;
    }
    bool more = false;
    auto next = Clock::time_point::max();
    for (auto& b : buses) {
      if (!b->conn && Clock::now() >= b->retryAt) b->open();
      if (b->conn) {
        // A busy bus gets its turn again after the others.
        int left = 64;
        while (dbus_connection_dispatch(b->conn) == DBUS_DISPATCH_DATA_REMAINS && --left > 0) {
        }
        more |= left == 0;
        if (!b->up && !b->lost && Clock::now() >= b->helloBy) b->drop("no answer");
        if (b->lost) {
          std::string why = b->why;
          b->close();
          b->failed(why);
        }
      }
      if (!b->conn) next = std::min(next, b->retryAt);
      else if (!b->up) next = std::min(next, b->helloBy);
      b->publish();
    }

    fds.assign(1, pollfd{wakeFd_, POLLIN, 0});
    who.assign(1, {nullptr, nullptr});
    for (auto& b : buses)
      for (DBusWatch* w : b->watches) {
        if (!dbus_watch_get_enabled(w)) continue;
        unsigned f = dbus_watch_get_flags(w);
        fds.push_back({dbus_watch_get_unix_fd(w),
                       short((f & DBUS_WATCH_READABLE ? POLLIN : 0) | (f & DBUS_WATCH_WRITABLE ? POLLOUT : 0)), 0});
        who.push_back({b.get(), w});
      }
    int wait = -1;
    if (more) wait = 0;
    else if (next != Clock::time_point::max())
      wait = int(std::clamp<int64_t>(
          std::chrono::duration_cast<std::chrono::milliseconds>(next - Clock::now()).count() + 1, 0, 3600000));
    if (::poll(fds.data(), nfds_t(fds.size()), wait) < 0 && errno != EINTR) {
      LOGW("media keys: poll failed (%s), off", std::strerror(errno));
      break;
    }
    if (fds[0].revents) {
      uint64_t n;
      (void)!::read(wakeFd_, &n, sizeof n);
    }
    for (size_t i = 1; i < fds.size(); ++i) {
      short r = fds[i].revents;
      auto [b, w] = who[i];
      // Handling one watch can take another away.
      if (!r || std::find(b->watches.begin(), b->watches.end(), w) == b->watches.end()) continue;
      dbus_watch_handle(w, (r & POLLIN ? DBUS_WATCH_READABLE : 0) | (r & POLLOUT ? DBUS_WATCH_WRITABLE : 0) |
                               (r & POLLHUP ? DBUS_WATCH_HANGUP : 0) | (r & (POLLERR | POLLNVAL) ? DBUS_WATCH_ERROR : 0));
    }
  }
}

}  // namespace mt::media
