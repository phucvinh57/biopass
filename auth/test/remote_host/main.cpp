#include <cstdio>

#include "remote_host.h"

namespace {

using biopass::isRemoteHost;

int g_failures = 0;

void expect(bool cond, const char* what) {
  std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", what);
  if (!cond) {
    g_failures++;
  }
}

}  // namespace

int main() {
  const std::string host = "Desk-PC";

  expect(!isRemoteHost(nullptr, host), "null rhost is local");
  expect(!isRemoteHost("", host), "empty rhost is local");
  expect(!isRemoteHost("localhost", host), "localhost is local");
  expect(!isRemoteHost("LocalHost", host), "localhost is case-insensitive");
  expect(!isRemoteHost("localhost.localdomain", host), "localhost.localdomain is local");
  expect(!isRemoteHost("127.0.0.1", host), "127.0.0.1 is local");
  expect(!isRemoteHost("::1", host), "::1 is local");
  expect(!isRemoteHost("Desk-PC", host), "local hostname is local");
  expect(!isRemoteHost("desk-pc", host), "local hostname is case-insensitive");
  expect(!isRemoteHost("DESK-PC", host), "local hostname upper case is local");

  expect(isRemoteHost("192.168.1.20", host), "LAN IP is remote");
  expect(isRemoteHost("2001:db8::1", host), "IPv6 address is remote");
  expect(isRemoteHost("laptop.example.com", host), "other hostname is remote");
  expect(isRemoteHost("Desk-PC.example.com", host), "hostname with a domain is another host");
  expect(isRemoteHost("laptop", ""), "unknown local hostname does not make anything local");
  expect(!isRemoteHost("localhost", ""), "localhost stays local without a hostname");

  return g_failures == 0 ? 0 : 1;
}
