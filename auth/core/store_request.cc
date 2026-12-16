#include "store_request.h"

#include <errno.h>
#include <poll.h>
#include <unistd.h>

#include <cstdint>
#include <optional>
#include <vector>

#include "sha256.h"
#include "user_models.h"

namespace biopass {

namespace {

constexpr size_t kMaxLine = 256;

std::vector<std::string> splitWords(const std::string& line) {
  std::vector<std::string> words;
  size_t start = 0;
  while (start <= line.size()) {
    const size_t space = line.find(' ', start);
    const size_t end = space == std::string::npos ? line.size() : space;
    words.push_back(line.substr(start, end - start));
    if (space == std::string::npos) {
      break;
    }
    start = space + 1;
  }
  return words;
}

std::optional<uint64_t> parseNumber(const std::string& text, uint64_t max) {
  if (text.empty() || text.size() > 19 || (text.size() > 1 && text[0] == '0')) {
    return std::nullopt;
  }
  uint64_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') {
      return std::nullopt;
    }
    value = value * 10 + static_cast<uint64_t>(c - '0');
  }
  if (value > max) {
    return std::nullopt;
  }
  return value;
}

}  // namespace

FramedReader::FramedReader(int fd, size_t max_total, std::chrono::seconds timeout)
    : fd_(fd), left_(max_total), deadline_(std::chrono::steady_clock::now() + timeout) {}

bool FramedReader::fill() {
  if (eof_ || left_ == 0) {
    return false;
  }
  if (pos_ > 0) {
    buf_.erase(0, pos_);
    pos_ = 0;
  }
  for (;;) {
    const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline_ - std::chrono::steady_clock::now());
    if (wait.count() <= 0) {
      return false;
    }
    struct pollfd pfd = {fd_, POLLIN, 0};
    const int ready = poll(&pfd, 1, static_cast<int>(wait.count()));
    if (ready < 0 && errno == EINTR) {
      continue;
    }
    if (ready <= 0) {
      return false;
    }
    char chunk[65536];
    const size_t want = left_ < sizeof(chunk) ? left_ : sizeof(chunk);
    const ssize_t n = read(fd_, chunk, want);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n < 0) {
      return false;
    }
    if (n == 0) {
      eof_ = true;
      return false;
    }
    buf_.append(chunk, static_cast<size_t>(n));
    left_ -= static_cast<size_t>(n);
    return true;
  }
}

bool FramedReader::line(std::string& out) {
  out.clear();
  for (;;) {
    const size_t nl = buf_.find('\n', pos_);
    if (nl != std::string::npos) {
      if (nl - pos_ > kMaxLine) {
        return false;
      }
      out.assign(buf_, pos_, nl - pos_);
      pos_ = nl + 1;
      for (const unsigned char c : out) {
        if (c < 0x20 || c == 0x7f) {
          return false;
        }
      }
      return true;
    }
    if (buf_.size() - pos_ > kMaxLine || !fill()) {
      return false;
    }
  }
}

bool FramedReader::bytes(size_t len, std::string& out) {
  out.clear();
  while (buf_.size() - pos_ < len) {
    if (!fill()) {
      return false;
    }
  }
  out.assign(buf_, pos_, len);
  pos_ += len;
  return true;
}

bool FramedReader::atEnd() {
  if (buf_.size() - pos_ > 0) {
    return false;
  }
  // Allow one more read to see the end of input.
  if (left_ == 0) {
    left_ = 1;
  }
  return !fill() && eof_;
}

namespace {

// The body of a `<kind> <length>` record, at most `max` bytes.
bool readBody(FramedReader& in, const std::string& length, uint64_t max,
              std::optional<std::string>& body) {
  const std::optional<uint64_t> len = parseNumber(length, max);
  std::string bytes;
  if (!len || !in.bytes(*len, bytes)) {
    return false;
  }
  body = std::move(bytes);
  return true;
}

}  // namespace

bool readStoreRequest(FramedReader& in, StoreChange& change) {
  change = StoreChange{};
  std::string line;
  if (!in.line(line) || line != kStoreRequestHeader) {
    return false;
  }
  if (!in.line(line)) {
    return false;
  }
  {
    const std::vector<std::string> words = splitWords(line);
    if (words.size() != 2 || words[0] != "expect-generation") {
      return false;
    }
    const std::optional<uint64_t> generation = parseNumber(words[1], UINT64_MAX / 2);
    if (!generation) {
      return false;
    }
    change.expect_generation = *generation;
  }
  for (;;) {
    if (!in.line(line)) {
      return false;
    }
    const std::vector<std::string> words = splitWords(line);
    const std::string& kind = words[0];
    if (kind == "end" && words.size() == 1) {
      return in.atEnd();
    }
    if (kind == "replace-stale" && words.size() == 1 && !change.replace_stale) {
      change.replace_stale = true;
    } else if (kind == "config" && words.size() == 2 && !change.config) {
      if (!readBody(in, words[1], kMaxStoreConfigBytes, change.config)) {
        return false;
      }
    } else if (kind == "models" && words.size() == 2 && !change.models) {
      if (!readBody(in, words[1], kMaxModelsYamlBytes, change.models)) {
        return false;
      }
    } else if (kind == "add-face" && words.size() == 3) {
      const std::optional<uint64_t> len = parseNumber(words[2], kMaxFaceBytes);
      std::string body;
      if (!len || *len == 0 || change.add_faces.size() >= kMaxFaces || !in.bytes(*len, body)) {
        return false;
      }
      change.add_faces.emplace_back(words[1], std::move(body));
    } else if (kind == "remove-face" && words.size() == 2) {
      if (change.remove_faces.size() >= kMaxFaces) {
        return false;
      }
      change.remove_faces.push_back(words[1]);
    } else {
      return false;
    }
  }
}

bool readModelsHeader(FramedReader& in) {
  std::string line;
  return in.line(line) && line == kModelsRequestHeader;
}

ModelRecord readModelRecord(FramedReader& in, std::string& sha256, std::string& bytes) {
  std::string line;
  if (!in.line(line)) {
    return ModelRecord::Bad;
  }
  const std::vector<std::string> words = splitWords(line);
  if (words.size() == 1 && words[0] == "end") {
    return in.atEnd() ? ModelRecord::End : ModelRecord::Bad;
  }
  if (words.size() != 3 || words[0] != "model" || !isSha256Hex(words[1])) {
    return ModelRecord::Bad;
  }
  const std::optional<uint64_t> len = parseNumber(words[2], kMaxModelBytes);
  if (!len || *len == 0 || !in.bytes(*len, bytes)) {
    return ModelRecord::Bad;
  }
  sha256 = words[1];
  return ModelRecord::Model;
}

}  // namespace biopass
