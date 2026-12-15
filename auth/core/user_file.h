#pragma once

#include <cstddef>
#include <optional>
#include <string>

namespace biopass {

// Refuses devices, FIFOs, sockets and directories before reading. The open
// never waits for a FIFO writer (O_NONBLOCK) or takes a controlling tty
// (O_NOCTTY), and fstat() on the opened fd has the last word. Symlinks are
// followed.
std::optional<std::string> readRegularFile(const std::string& path, size_t max_bytes);

}  // namespace biopass
