#include "user_session.h"

#include <gio/gio.h>

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace biopass {

namespace {

using Clock = std::chrono::steady_clock;

constexpr const char* kLogind = "org.freedesktop.login1";

// Cancels `cancellable` at `deadline` unless destroyed first, so even the bus
// connect (which takes no timeout) can't outlast it.
class CancelAt {
 public:
  CancelAt(GCancellable* cancellable, Clock::time_point deadline)
      : thread_([this, cancellable, deadline] {
          std::unique_lock<std::mutex> lock(mutex_);
          if (!cv_.wait_until(lock, deadline, [this] { return done_; })) {
            g_cancellable_cancel(cancellable);
          }
        }) {}
  ~CancelAt() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      done_ = true;
    }
    cv_.notify_one();
    thread_.join();
  }
  CancelAt(const CancelAt&) = delete;
  CancelAt& operator=(const CancelAt&) = delete;

 private:
  std::mutex mutex_;
  std::condition_variable cv_;
  bool done_ = false;
  std::thread thread_;  // last: starts after the members it uses
};

struct Query {
  GDBusConnection* bus;
  GCancellable* cancellable;
  Clock::time_point deadline;

  // Time left for one call. At least 1 ms, the cancellable ends it anyway.
  int timeoutMs() const {
    const auto left =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    return static_cast<int>(std::max<long long>(left, 1));
  }

  // Caller unrefs the result.
  GVariant* call(const char* path, const char* iface, const char* method, GVariant* args,
                 const GVariantType* reply_type) const {
    return g_dbus_connection_call_sync(bus, kLogind, path, iface, method, args, reply_type,
                                       G_DBUS_CALL_FLAGS_NO_AUTO_START, timeoutMs(), cancellable,
                                       nullptr);
  }

  GVariant* property(const char* path, const char* iface, const char* name) const {
    GVariant* reply = call(path, "org.freedesktop.DBus.Properties", "Get",
                           g_variant_new("(ss)", iface, name), G_VARIANT_TYPE("(v)"));
    if (reply == nullptr) {
      return nullptr;
    }
    GVariant* value = nullptr;
    g_variant_get(reply, "(v)", &value);
    g_variant_unref(reply);
    return value;
  }

  bool sessionBool(const char* path, const char* name) const {
    GVariant* value = property(path, "org.freedesktop.login1.Session", name);
    if (value == nullptr) {
      return false;
    }
    const bool out =
        g_variant_is_of_type(value, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(value);
    g_variant_unref(value);
    return out;
  }

  std::string sessionString(const char* path, const char* name) const {
    GVariant* value = property(path, "org.freedesktop.login1.Session", name);
    if (value == nullptr) {
      return {};
    }
    std::string out;
    if (g_variant_is_of_type(value, G_VARIANT_TYPE_STRING)) {
      out = g_variant_get_string(value, nullptr);
    }
    g_variant_unref(value);
    return out;
  }
};

bool queryLogind(const Query& q, uid_t uid) {
  // Fails when the user has no logind state (nobody logged in).
  GVariant* user_reply =
      q.call("/org/freedesktop/login1", "org.freedesktop.login1.Manager", "GetUser",
             g_variant_new("(u)", static_cast<guint32>(uid)), G_VARIANT_TYPE("(o)"));
  if (user_reply == nullptr) {
    return false;
  }
  bool found = false;
  const char* user_path = nullptr;
  g_variant_get(user_reply, "(&o)", &user_path);
  GVariant* display = q.property(user_path, "org.freedesktop.login1.User", "Display");
  if (display != nullptr) {
    if (g_variant_is_of_type(display, G_VARIANT_TYPE("(so)"))) {
      const char* session_path = nullptr;
      g_variant_get(display, "(&s&o)", nullptr, &session_path);
      if (std::string_view(session_path) != "/") {
        found = isRunningGraphicalSession(q.sessionString(session_path, "Type"),
                                          q.sessionString(session_path, "State"));
      }
    }
    g_variant_unref(display);
  }
  g_variant_unref(user_reply);
  return found;
}

// True only when logind knows the session of `pid` and flags it remote.
bool queryCallerRemote(const Query& q, pid_t pid) {
  GVariant* reply =
      q.call("/org/freedesktop/login1", "org.freedesktop.login1.Manager", "GetSessionByPID",
             g_variant_new("(u)", static_cast<guint32>(pid)), G_VARIANT_TYPE("(o)"));
  if (reply == nullptr) {
    return false;
  }
  const char* session_path = nullptr;
  g_variant_get(reply, "(&o)", &session_path);
  const bool remote = q.sessionBool(session_path, "Remote");
  g_variant_unref(reply);
  return remote;
}

// Connects to the system bus and runs `fn(Query)` before `timeout` ends.
// False when anything fails.
template <typename Fn>
bool withLogind(std::chrono::milliseconds timeout, Fn fn) {
  const Clock::time_point deadline = Clock::now() + timeout;
  GCancellable* cancellable = g_cancellable_new();
  bool result = false;
  {
    const CancelAt cancel_at(cancellable, deadline);
    GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, cancellable, nullptr);
    if (bus != nullptr) {
      result = fn(Query{bus, cancellable, deadline});
      g_object_unref(bus);
    }
  }
  g_object_unref(cancellable);
  return result;
}

}  // namespace

bool isRunningGraphicalSession(std::string_view type, std::string_view state) {
  const bool graphical = type == "x11" || type == "wayland" || type == "mir";
  const bool running = state == "online" || state == "active";
  return graphical && running;
}

bool hasGraphicalSession(uid_t uid, std::chrono::milliseconds timeout) {
  return withLogind(timeout, [uid](const Query& q) { return queryLogind(q, uid); });
}

bool callerSessionIsRemote(pid_t pid, std::chrono::milliseconds timeout) {
  return withLogind(timeout, [pid](const Query& q) { return queryCallerRemote(q, pid); });
}

}  // namespace biopass
