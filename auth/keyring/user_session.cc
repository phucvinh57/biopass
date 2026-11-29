#include "user_session.h"

#include <gio/gio.h>

#include <string>

namespace biopass {

namespace {

constexpr const char* kLogind = "org.freedesktop.login1";

// Reads one property through org.freedesktop.DBus.Properties.Get. The caller
// unrefs the returned value; null on error.
GVariant* getProperty(GDBusConnection* bus, const char* path, const char* iface, const char* name,
                      int timeout_ms) {
  GVariant* reply =
      g_dbus_connection_call_sync(bus, kLogind, path, "org.freedesktop.DBus.Properties", "Get",
                                  g_variant_new("(ss)", iface, name), G_VARIANT_TYPE("(v)"),
                                  G_DBUS_CALL_FLAGS_NO_AUTO_START, timeout_ms, nullptr, nullptr);
  if (reply == nullptr) {
    return nullptr;
  }
  GVariant* value = nullptr;
  g_variant_get(reply, "(v)", &value);
  g_variant_unref(reply);
  return value;
}

std::string getStringProperty(GDBusConnection* bus, const char* path, const char* name,
                              int timeout_ms) {
  GVariant* value = getProperty(bus, path, "org.freedesktop.login1.Session", name, timeout_ms);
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

}  // namespace

bool isRunningGraphicalSession(std::string_view type, std::string_view state) {
  const bool graphical = type == "x11" || type == "wayland" || type == "mir";
  const bool running = state == "online" || state == "active";
  return graphical && running;
}

bool hasGraphicalSession(uid_t uid, std::chrono::milliseconds timeout) {
  const int timeout_ms = static_cast<int>(timeout.count());
  GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, nullptr);
  if (bus == nullptr) {
    return false;
  }

  bool found = false;
  // GetUser fails when the user has no logind state (nobody logged in).
  GVariant* user_reply = g_dbus_connection_call_sync(
      bus, kLogind, "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "GetUser",
      g_variant_new("(u)", static_cast<guint32>(uid)), G_VARIANT_TYPE("(o)"),
      G_DBUS_CALL_FLAGS_NO_AUTO_START, timeout_ms, nullptr, nullptr);
  if (user_reply != nullptr) {
    const char* user_path = nullptr;
    g_variant_get(user_reply, "(&o)", &user_path);
    // Display is the user's graphical session if there is one, else "/".
    GVariant* display =
        getProperty(bus, user_path, "org.freedesktop.login1.User", "Display", timeout_ms);
    if (display != nullptr) {
      if (g_variant_is_of_type(display, G_VARIANT_TYPE("(so)"))) {
        const char* session_path = nullptr;
        g_variant_get(display, "(&s&o)", nullptr, &session_path);
        if (std::string_view(session_path) != "/") {
          found =
              isRunningGraphicalSession(getStringProperty(bus, session_path, "Type", timeout_ms),
                                        getStringProperty(bus, session_path, "State", timeout_ms));
        }
      }
      g_variant_unref(display);
    }
    g_variant_unref(user_reply);
  }
  g_object_unref(bus);
  return found;
}

}  // namespace biopass
