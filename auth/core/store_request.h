#pragma once

#include <chrono>
#include <cstddef>
#include <string>

#include "user_store.h"

namespace biopass {

// Requests to the root tools arrive on stdin, never as files: a file in the
// user's home could be swapped between the app writing it and root reading
// it. A request is a header line, then records; a record is one text line,
// followed by exactly <len> raw bytes when it carries a payload.
//
// biopass-store apply:
//   BIOPASS-STORE 1
//   expect-generation <n>          required, first
//   replace-stale                  optional
//   config <len>\n<bytes>
//   models <len>\n<bytes>
//   add-face <name> <len>\n<bytes>
//   remove-face <name>
//   end
//
// biopass-models install:
//   BIOPASS-MODELS 1
//   model <sha256> <len>\n<bytes>  1..kMaxModelsPerRequest times
//   end

inline constexpr char kStoreRequestHeader[] = "BIOPASS-STORE 1";
inline constexpr char kModelsRequestHeader[] = "BIOPASS-MODELS 1";
inline constexpr size_t kMaxStoreRequestBytes = 64u << 20;
inline constexpr size_t kMaxModelsPerRequest = 16;

// Reads lines and byte blocks from an fd with one deadline for the whole
// request and a cap on its total size.
class FramedReader {
 public:
  FramedReader(int fd, size_t max_total, std::chrono::seconds timeout);

  // One line without its '\n'. False at end of input, on a line longer than
  // 256 bytes, on a NUL or control byte, past the cap or the deadline.
  bool line(std::string& out);
  // Exactly `len` bytes. False when the input ends early, past the cap or
  // the deadline.
  bool bytes(size_t len, std::string& out);
  // True when nothing follows.
  bool atEnd();

 private:
  // Fills buf_ with at least one more byte. False at end of input or error.
  bool fill();

  int fd_;
  size_t left_;
  std::chrono::steady_clock::time_point deadline_;
  std::string buf_;
  size_t pos_ = 0;
  bool eof_ = false;
};

// Parses a whole `biopass-store apply` request. False on anything that is
// not exactly the format above (unknown record, repeated config or models,
// bad number, missing "end", trailing bytes). Sizes are capped here; names
// and contents are checked by applyStoreChange().
bool readStoreRequest(FramedReader& in, StoreChange& change);

enum class ModelRecord { Model, End, Bad };

// After readModelsHeader(), reads one `model` record or the final `end`.
bool readModelsHeader(FramedReader& in);
ModelRecord readModelRecord(FramedReader& in, std::string& sha256, std::string& bytes);

}  // namespace biopass
