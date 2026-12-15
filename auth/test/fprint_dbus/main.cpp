// FingerprintAuth against a fake fprintd on a private bus (GTestDBus). The
// fake answers the calls a scenario allows, records every call it gets, and
// sends the status signals the scenario lists once a scan starts. Checked:
// the result of each way a verification or enrollment can end, and that the
// reader is always stopped and released after it was started and claimed.
// Needs dbus-daemon; skipped (77) without it. No real reader is touched.
#include <gio/gio.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "fingerprint_auth.h"

namespace {

using biopass::AuthResult;

constexpr char kService[] = "net.reactivated.Fprint";
constexpr char kManagerPath[] = "/net/reactivated/Fprint/Manager";
constexpr char kDevicePath[] = "/net/reactivated/Fprint/Device/0";
constexpr char kDeviceInterface[] = "net.reactivated.Fprint.Device";
constexpr char kUser[] = "tester";

constexpr char kIntrospection[] =
    "<node>"
    " <interface name='net.reactivated.Fprint.Manager'>"
    "  <method name='GetDefaultDevice'><arg type='o' direction='out'/></method>"
    " </interface>"
    " <interface name='net.reactivated.Fprint.Device'>"
    "  <method name='ListEnrolledFingers'>"
    "   <arg type='s' direction='in'/><arg type='as' direction='out'/></method>"
    "  <method name='Claim'><arg type='s' direction='in'/></method>"
    "  <method name='Release'/>"
    "  <method name='VerifyStart'><arg type='s' direction='in'/></method>"
    "  <method name='VerifyStop'/>"
    "  <method name='EnrollStart'><arg type='s' direction='in'/></method>"
    "  <method name='EnrollStop'/>"
    "  <method name='DeleteEnrolledFinger'><arg type='s' direction='in'/></method>"
    "  <signal name='VerifyStatus'><arg type='s'/><arg type='b'/></signal>"
    "  <signal name='EnrollStatus'><arg type='s'/><arg type='b'/></signal>"
    " </interface>"
    "</node>";

// What the fake fprintd does in one test case.
struct Scenario {
  bool has_device = true;
  // ListEnrolledFingers: the fingers, or the NoEnrolledPrints error when empty.
  std::vector<std::string> fingers = {"right-index-finger"};
  bool claim_ok = true;
  bool start_ok = true;
  bool delete_ok = true;
  // Sent as VerifyStatus/EnrollStatus right after the start call returns.
  std::vector<std::pair<std::string, bool>> statuses;
  // Drop the bus name when a scan starts, as a crashed fprintd would.
  bool leave_on_start = false;
};

struct Fake {
  std::mutex mutex;
  Scenario scenario;
  std::vector<std::string> calls;
  GDBusConnection* connection = nullptr;
  GMainLoop* loop = nullptr;
};

bool ownName(GDBusConnection* connection, bool own) {
  GVariant* ret = g_dbus_connection_call_sync(
      connection, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
      own ? "RequestName" : "ReleaseName",
      own ? g_variant_new("(su)", kService, 0U) : g_variant_new("(s)", kService), nullptr,
      G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, nullptr);
  if (ret == nullptr) {
    return false;
  }
  g_variant_unref(ret);
  return true;
}

void failCall(GDBusMethodInvocation* invocation, const char* name) {
  g_dbus_method_invocation_return_dbus_error(invocation, name, "refused by the test");
}

void onMethodCall(GDBusConnection* connection, const gchar*, const gchar*, const gchar*,
                  const gchar* method_name, GVariant*, GDBusMethodInvocation* invocation,
                  gpointer user_data) {
  Fake* fake = static_cast<Fake*>(user_data);
  const std::string method = method_name;
  Scenario scenario;
  {
    const std::lock_guard<std::mutex> lock(fake->mutex);
    fake->calls.push_back(method);
    scenario = fake->scenario;
  }

  if (method == "GetDefaultDevice") {
    if (!scenario.has_device) {
      failCall(invocation, "net.reactivated.Fprint.Error.NoSuchDevice");
      return;
    }
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(o)", kDevicePath));
  } else if (method == "ListEnrolledFingers") {
    if (scenario.fingers.empty()) {
      failCall(invocation, "net.reactivated.Fprint.Error.NoEnrolledPrints");
      return;
    }
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("as"));
    for (const std::string& finger : scenario.fingers) {
      g_variant_builder_add(&builder, "s", finger.c_str());
    }
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(as)", &builder));
  } else if (method == "Claim" && !scenario.claim_ok) {
    failCall(invocation, "net.reactivated.Fprint.Error.AlreadyInUse");
  } else if (method == "DeleteEnrolledFinger" && !scenario.delete_ok) {
    failCall(invocation, "net.reactivated.Fprint.Error.NoEnrolledPrints");
  } else if (method == "VerifyStart" || method == "EnrollStart") {
    if (!scenario.start_ok) {
      failCall(invocation, "net.reactivated.Fprint.Error.Internal");
      return;
    }
    g_dbus_method_invocation_return_value(invocation, nullptr);
    const char* signal = method == "VerifyStart" ? "VerifyStatus" : "EnrollStatus";
    for (const auto& [status, done] : scenario.statuses) {
      g_dbus_connection_emit_signal(connection, nullptr, kDevicePath, kDeviceInterface, signal,
                                    g_variant_new("(sb)", status.c_str(), done), nullptr);
    }
    if (scenario.leave_on_start) {
      ownName(connection, false);
    }
  } else {
    g_dbus_method_invocation_return_value(invocation, nullptr);
  }
}

const GDBusInterfaceVTable kVTable = {onMethodCall, nullptr, nullptr, {nullptr}};

// The fake's own thread and main context: the code under test blocks its
// thread in synchronous calls.
void serve(Fake* fake, std::string address, std::promise<bool> ready) {
  GMainContext* context = g_main_context_new();
  g_main_context_push_thread_default(context);
  GDBusConnection* connection = g_dbus_connection_new_for_address_sync(
      address.c_str(),
      static_cast<GDBusConnectionFlags>(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
      nullptr, nullptr, nullptr);
  GDBusNodeInfo* node = g_dbus_node_info_new_for_xml(kIntrospection, nullptr);
  const bool ok = connection != nullptr && node != nullptr &&
                  g_dbus_connection_register_object(connection, kManagerPath, node->interfaces[0],
                                                    &kVTable, fake, nullptr, nullptr) != 0 &&
                  g_dbus_connection_register_object(connection, kDevicePath, node->interfaces[1],
                                                    &kVTable, fake, nullptr, nullptr) != 0 &&
                  ownName(connection, true);
  GMainLoop* loop = g_main_loop_new(context, FALSE);
  {
    const std::lock_guard<std::mutex> lock(fake->mutex);
    fake->connection = connection;
    fake->loop = loop;
  }
  ready.set_value(ok);
  if (ok) {
    g_main_loop_run(loop);
  }
  g_main_loop_unref(loop);
  if (node != nullptr) {
    g_dbus_node_info_unref(node);
  }
  if (connection != nullptr) {
    g_object_unref(connection);
  }
  g_main_context_pop_thread_default(context);
  g_main_context_unref(context);
}

int g_failures = 0;

void expect(bool ok, const std::string& what) {
  std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
  if (!ok) {
    ++g_failures;
  }
}

std::string joined(const std::vector<std::string>& calls) {
  std::string out;
  for (const std::string& call : calls) {
    out += (out.empty() ? "" : " ") + call;
  }
  return out;
}

void begin(Fake& fake, const Scenario& scenario) {
  const std::lock_guard<std::mutex> lock(fake.mutex);
  fake.scenario = scenario;
  fake.calls.clear();
}

std::string callsOf(Fake& fake) {
  // Let a call the code under test did not wait for reach the fake.
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const std::lock_guard<std::mutex> lock(fake.mutex);
  return joined(fake.calls);
}

const char* nameOf(AuthResult result) {
  switch (result) {
    case AuthResult::Success:
      return "Success";
    case AuthResult::Failure:
      return "Failure";
    case AuthResult::Retry:
      return "Retry";
    case AuthResult::Unavailable:
      return "Unavailable";
  }
  return "?";
}

// One verification: the result and the exact calls fprintd saw.
void verifyCase(Fake& fake, const char* what, const Scenario& scenario, AuthResult want,
                const std::string& want_calls, uint32_t timeout_ms = 3000,
                std::atomic<bool>* cancel = nullptr) {
  begin(fake, scenario);
  biopass::FingerprintMethodConfig config;
  config.timeout = timeout_ms;
  biopass::FingerprintAuth auth(config);
  auth.beginAuthenticationSession();
  const AuthResult got = auth.authenticate(kUser, biopass::AuthConfig{}, cancel);
  const std::string calls = callsOf(fake);
  expect(got == want,
         std::string("verify, ") + what + ": " + nameOf(want) + " (got " + nameOf(got) + ")");
  expect(calls == want_calls, std::string("verify, ") + what + ": calls [" + calls + "]");
}

void verifyCases(Fake& fake) {
  const std::string full =
      "GetDefaultDevice ListEnrolledFingers Claim VerifyStart VerifyStop Release";
  Scenario s;

  s.statuses = {{"verify-match", true}};
  verifyCase(fake, "match", s, AuthResult::Success, full);

  s.statuses = {{"verify-no-match", true}};
  verifyCase(fake, "no match", s, AuthResult::Failure, full);

  s.statuses = {{"verify-swipe-too-short", false}, {"verify-match", true}};
  verifyCase(fake, "retry hint then match", s, AuthResult::Success, full);

  s.statuses = {{"verify-swipe-too-short", true}};
  verifyCase(fake, "scan ended without a verdict", s, AuthResult::Retry, full);

  s.statuses = {{"verify-disconnected", true}};
  verifyCase(fake, "reader unplugged", s, AuthResult::Unavailable, full);

  s.statuses = {};
  verifyCase(fake, "no touch before the timeout", s, AuthResult::Retry, full, 200);

  s = Scenario{};
  s.has_device = false;
  verifyCase(fake, "no reader", s, AuthResult::Unavailable, "GetDefaultDevice");

  s = Scenario{};
  s.fingers = {};
  verifyCase(fake, "nothing enrolled", s, AuthResult::Unavailable,
             "GetDefaultDevice ListEnrolledFingers");

  s = Scenario{};
  s.claim_ok = false;
  verifyCase(fake, "reader busy", s, AuthResult::Unavailable,
             "GetDefaultDevice ListEnrolledFingers Claim");

  s = Scenario{};
  s.start_ok = false;
  verifyCase(fake, "scan does not start", s, AuthResult::Failure,
             "GetDefaultDevice ListEnrolledFingers Claim VerifyStart Release");

  s = Scenario{};
  std::atomic<bool> cancelled{true};
  verifyCase(fake, "cancelled before it began", s, AuthResult::Failure, "", 3000, &cancelled);

  std::atomic<bool> cancel_later{false};
  std::thread canceller([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    cancel_later.store(true);
  });
  verifyCase(fake, "cancelled while waiting", s, AuthResult::Failure, full, 5000, &cancel_later);
  canceller.join();
}

struct Seen {
  std::vector<std::string> statuses;
};

void onEnrollStatus(bool, const char* status, void* user_data) {
  static_cast<Seen*>(user_data)->statuses.push_back(status);
}

void enrollCase(Fake& fake, const char* what, const Scenario& scenario, bool want,
                const std::string& want_calls, const std::string& want_statuses) {
  begin(fake, scenario);
  biopass::FingerprintAuth auth(biopass::FingerprintMethodConfig{});
  Seen seen;
  const bool got = auth.enroll(kUser, "left-thumb", onEnrollStatus, &seen);
  const std::string calls = callsOf(fake);
  expect(got == want, std::string("enroll, ") + what + ": " + (want ? "stored" : "not stored"));
  expect(calls == want_calls, std::string("enroll, ") + what + ": calls [" + calls + "]");
  expect(joined(seen.statuses) == want_statuses,
         std::string("enroll, ") + what + ": statuses [" + joined(seen.statuses) + "]");
}

void enrollCases(Fake& fake) {
  const std::string full = "GetDefaultDevice Claim EnrollStart EnrollStop Release";
  Scenario s;

  s.statuses = {{"enroll-stage-passed", false}, {"enroll-completed", true}};
  enrollCase(fake, "completed", s, true, full, "enroll-stage-passed enroll-completed");

  s.statuses = {{"enroll-failed", true}};
  enrollCase(fake, "failed", s, false, full, "enroll-failed");

  s.statuses = {{"enroll-disconnected", false}};
  enrollCase(fake, "reader unplugged", s, false, full, "enroll-disconnected");

  s = Scenario{};
  s.start_ok = false;
  enrollCase(fake, "does not start", s, false, "GetDefaultDevice Claim EnrollStart Release", "");

  s = Scenario{};
  s.claim_ok = false;
  enrollCase(fake, "reader busy", s, false, "GetDefaultDevice Claim", "");

  s = Scenario{};
  s.has_device = false;
  enrollCase(fake, "no reader", s, false, "GetDefaultDevice", "");
}

void listAndRemoveCases(Fake& fake) {
  biopass::FingerprintAuth auth(biopass::FingerprintMethodConfig{});
  Scenario s;

  s.fingers = {"left-thumb", "right-index-finger"};
  begin(fake, s);
  std::optional<std::vector<std::string>> fingers = auth.listEnrolledFingers(kUser);
  expect(fingers && joined(*fingers) == "left-thumb right-index-finger", "list: two fingers");
  expect(callsOf(fake) == "GetDefaultDevice ListEnrolledFingers", "list: calls");

  s.fingers = {};
  begin(fake, s);
  fingers = auth.listEnrolledFingers(kUser);
  expect(fingers && fingers->empty(), "list: none enrolled is an empty list");

  s = Scenario{};
  s.has_device = false;
  begin(fake, s);
  expect(!auth.listEnrolledFingers(kUser), "list: no reader is not an empty list");

  s = Scenario{};
  begin(fake, s);
  expect(auth.removeFinger(kUser, "left-thumb"), "remove: deleted");
  expect(callsOf(fake) == "GetDefaultDevice Claim DeleteEnrolledFinger Release", "remove: calls");

  s.delete_ok = false;
  begin(fake, s);
  expect(!auth.removeFinger(kUser, "left-thumb"), "remove: fprintd refuses");
  expect(callsOf(fake) == "GetDefaultDevice Claim DeleteEnrolledFinger Release",
         "remove: the reader is released after a refusal");

  s = Scenario{};
  s.claim_ok = false;
  begin(fake, s);
  expect(!auth.removeFinger(kUser, "left-thumb"), "remove: reader busy");
  expect(callsOf(fake) == "GetDefaultDevice Claim", "remove: nothing deleted when busy");
}

// Last: the fake gives up its bus name and never takes it back.
void fprintdLeavesCases(Fake& fake) {
  Scenario s;
  s.leave_on_start = true;
  begin(fake, s);
  biopass::FingerprintMethodConfig config;
  config.timeout = 5000;
  biopass::FingerprintAuth auth(config);
  const AuthResult got = auth.authenticate(kUser, biopass::AuthConfig{}, nullptr);
  expect(got == AuthResult::Unavailable,
         std::string("verify, fprintd leaves the bus: Unavailable (got ") + nameOf(got) + ")");
}

}  // namespace

int main() {
  gchar* daemon = g_find_program_in_path("dbus-daemon");
  if (daemon == nullptr) {
    std::printf("SKIP: dbus-daemon is not installed\n");
    return 77;
  }
  g_free(daemon);

  GTestDBus* bus = g_test_dbus_new(G_TEST_DBUS_NONE);
  g_test_dbus_up(bus);
  const std::string address = g_test_dbus_get_bus_address(bus);
  g_setenv("DBUS_SYSTEM_BUS_ADDRESS", address.c_str(), TRUE);

  Fake fake;
  std::promise<bool> ready;
  std::future<bool> is_ready = ready.get_future();
  std::thread server(serve, &fake, address, std::move(ready));
  if (!is_ready.get()) {
    std::printf("[FAIL] the fake fprintd did not start\n");
    server.join();
    return 1;
  }
  // The shared system-bus connection would end the process when the bus stops.
  GDBusConnection* shared = g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, nullptr);
  if (shared != nullptr) {
    g_dbus_connection_set_exit_on_close(shared, FALSE);
  }

  verifyCases(fake);
  enrollCases(fake);
  listAndRemoveCases(fake);
  fprintdLeavesCases(fake);

  {
    const std::lock_guard<std::mutex> lock(fake.mutex);
    g_main_loop_quit(fake.loop);
  }
  server.join();
  if (shared != nullptr) {
    g_object_unref(shared);
  }
  std::fflush(stdout);
  // No g_test_dbus_down: it waits for every connection to go, and the shared
  // one stays for the life of the process.
  g_test_dbus_stop(bus);
  return g_failures == 0 ? 0 : 1;
}
