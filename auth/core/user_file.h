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

// Use in the root helper for any path the user controls, so a symlink can only
// lead to files the user could read anyway.
std::optional<std::string> readUserFile(const std::string& username, const std::string& path,
                                        size_t max_bytes);

}  // namespace biopass
