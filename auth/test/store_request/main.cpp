// Checks the requests the root tools read on stdin (core/store_request.h)
// and the models.yaml parser (core/user_models.h): only the exact format is
// accepted. The fixtures under fixtures/ are also built by the app
// (app/src-tauri/src/store.rs), so both sides agree on the bytes.

#include <unistd.h>

#include <chrono>
#include <string>
#include <thread>

#include "store_request.h"
#include "test_util.h"
#include "user_models.h"

using namespace testutil;

namespace {

// Feeds `input` to a FramedReader through a pipe.
class Feed {
 public:
  explicit Feed(const std::string& input, size_t cap = biopass::kMaxStoreRequestBytes) {
    int fds[2];
    if (pipe(fds) != 0) {
      exit(1);
    }
    read_fd_ = fds[0];
    writer_ = std::thread([fd = fds[1], input] {
      size_t done = 0;
      while (done < input.size()) {
        const ssize_t n = write(fd, input.data() + done, input.size() - done);
        if (n <= 0) {
          break;
        }
        done += static_cast<size_t>(n);
      }
      close(fd);
    });
    reader_ = std::make_unique<biopass::FramedReader>(read_fd_, cap, std::chrono::seconds(5));
  }
  ~Feed() {
    close(read_fd_);
    writer_.join();
  }
  biopass::FramedReader& reader() { return *reader_; }

 private:
  int read_fd_ = -1;
  std::thread writer_;
  std::unique_ptr<biopass::FramedReader> reader_;
};

bool parses(const std::string& input, biopass::StoreChange* out = nullptr) {
  Feed feed(input);
  biopass::StoreChange change;
  const bool ok = biopass::readStoreRequest(feed.reader(), change);
  if (out != nullptr) {
    *out = change;
  }
  return ok;
}

void storeRequestChecks(const std::string& fixtures) {
  const std::string head = "BIOPASS-STORE 1\nexpect-generation 3\n";
  biopass::StoreChange change;
  expect(parses(head + "end\n", &change) && change.expect_generation == 3 && !change.config &&
             change.add_faces.empty(),
         "empty change");

  const std::string full = readFile(fixtures + "/apply_full.bin");
  expect(!full.empty(), "fixture apply_full.bin is present");
  expect(parses(full, &change), "full fixture parses");
  expect(change.expect_generation == 7 && change.replace_stale, "generation and replace-stale");
  expect(change.config && *change.config == "schema_version: 2\n", "config payload");
  expect(change.models && *change.models == "schema_version: 1\n", "models payload");
  expect(change.add_faces.size() == 2 && change.add_faces[0].first == "face_1.jpg" &&
             change.add_faces[0].second == std::string("\xff\xd8\n\0end\n", 8) &&
             change.add_faces[1].first == "b.png" && change.add_faces[1].second == "x",
         "face payloads keep newlines and NUL bytes");
  expect(change.remove_faces.size() == 1 && change.remove_faces[0] == "old.jpg", "remove-face");

  expect(!parses(""), "empty input");
  expect(!parses("BIOPASS-STORE 2\nexpect-generation 0\nend\n"), "other version");
  expect(!parses("BIOPASS-STORE 1\nend\n"), "expect-generation is required");
  expect(!parses("BIOPASS-STORE 1\nexpect-generation -1\nend\n"), "negative generation");
  expect(!parses("BIOPASS-STORE 1\nexpect-generation 01\nend\n"), "leading zero");
  expect(!parses(head), "missing end");
  expect(!parses(head + "end\nmore"), "bytes after end");
  expect(!parses(head + "frobnicate\nend\n"), "unknown record");
  expect(parses(head + "config 3\nabcend\n"), "the next record follows the payload directly");
  expect(!parses(head + "config 3\nabc\nend\n"), "stray line break after a payload");
  expect(!parses(head + "config 1\na\nconfig 1\nb\nend\n"), "config twice");
  expect(!parses(head + "models 1\na\nmodels 1\nb\nend\n"), "models twice");
  expect(!parses(head + "config 10\nabc\nend\n"), "payload shorter than its length");
  expect(!parses(head + "add-face a.jpg 0\n\nend\n"), "empty face");
  expect(!parses(head + "add-face a.jpg\nend\n"), "add-face without a length");
  expect(!parses(head + "add-face a b.jpg 1\nx\nend\n"), "space in a face name");
  expect(!parses(head + "config 99999999999\n"), "length over the limit");
  expect(!parses(head + "remove-face a.jpg extra\nend\n"), "extra word");
  expect(!parses(head + std::string(300, 'a') + "\nend\n"), "line too long");
  expect(!parses(head + std::string("remove-face a\0.jpg\nend\n", 23)), "NUL in a line");

  {
    // Total size cap: a request larger than the reader allows.
    Feed feed(head + "config 100\n" + std::string(100, 'a') + "\nend\n", 64);
    biopass::StoreChange capped;
    expect(!biopass::readStoreRequest(feed.reader(), capped), "request over the size cap");
  }
}

void modelsRequestChecks() {
  const std::string sha(64, 'a');
  {
    Feed feed(
        "BIOPASS-MODELS 1\nmodel " + sha + " 3\nabcmodel " + std::string(64, 'b') + " 1\nzend\n",
        1 << 20);
    std::string got_sha;
    std::string bytes;
    expect(biopass::readModelsHeader(feed.reader()), "models header");
    expect(biopass::readModelRecord(feed.reader(), got_sha, bytes) == biopass::ModelRecord::Model &&
               got_sha == sha && bytes == "abc",
           "first model record");
    expect(biopass::readModelRecord(feed.reader(), got_sha, bytes) == biopass::ModelRecord::Model &&
               bytes == "z",
           "second model record");
    expect(biopass::readModelRecord(feed.reader(), got_sha, bytes) == biopass::ModelRecord::End,
           "end record");
  }
  const auto firstRecord = [](const std::string& body) {
    Feed feed("BIOPASS-MODELS 1\n" + body, 1 << 20);
    std::string sha256;
    std::string bytes;
    if (!biopass::readModelsHeader(feed.reader())) {
      return biopass::ModelRecord::Bad;
    }
    return biopass::readModelRecord(feed.reader(), sha256, bytes);
  };
  expect(firstRecord("model " + std::string(64, 'A') + " 1\nx\nend\n") == biopass::ModelRecord::Bad,
         "uppercase hash");
  expect(firstRecord("model ../../etc/passwd 1\nx\nend\n") == biopass::ModelRecord::Bad,
         "path as a hash");
  expect(firstRecord("model " + sha + " 0\nend\n") == biopass::ModelRecord::Bad, "empty model");
  expect(firstRecord("model " + sha + " 5\nab") == biopass::ModelRecord::Bad, "short payload");
  expect(firstRecord("end\ntrailing") == biopass::ModelRecord::Bad, "bytes after end");
  {
    Feed feed("BIOPASS-STORE 1\n", 1 << 20);
    expect(!biopass::readModelsHeader(feed.reader()), "wrong header");
  }
}

void userModelsChecks() {
  using biopass::UserModels;
  const std::string sha(64, 'c');
  expect(UserModels::parse("").has_value(), "empty text is no custom models");
  const UserModels builtin;
  const auto yolo = builtin.resolve("yolov8n-face");
  expect(yolo && yolo->task == "detection" && yolo->architecture.empty() &&
             yolo->sha256 == "3e81709ceaae911db2dd23bed39aa1fc980b6320e8a8bbf8b587b2a8feaa5a5a",
         "built-in id resolves to its pin");
  const auto minifas = builtin.resolve("minifas-v2");
  expect(minifas && minifas->architecture == "minifasv2", "built-in architecture");
  expect(!builtin.resolve("my-model") && !builtin.resolve(""), "unknown id");

  const std::string good =
      "schema_version: 1\nmodels:\n  my-model:\n    name: Mine\n"
      "    task: recognition\n    sha256: " +
      sha +
      "\n  my-as:\n    name: AS\n    task: anti_spoofing\n"
      "    architecture: minifasv2\n    sha256: " +
      sha + "\n";
  const auto parsed = UserModels::parse(good);
  expect(parsed && parsed->customCount() == 2, "valid models.yaml");
  expect(parsed && parsed->resolve("my-model") && parsed->resolve("my-model")->sha256 == sha,
         "custom id resolves");
  expect(parsed && parsed->resolve("yolov8n-face").has_value(), "built-ins stay available");

  const auto bad = [&](const std::string& what, const std::string& text) {
    expect(!UserModels::parse(text).has_value(), what);
  };
  const std::string entry = "    name: M\n    task: recognition\n    sha256: " + sha + "\n";
  bad("other schema version", "schema_version: 2\nmodels: {}\n");
  bad("no schema version", "models: {}\n");
  bad("unknown top-level key", "schema_version: 1\nextra: 1\n");
  bad("built-in id as a custom model", "schema_version: 1\nmodels:\n  yolov8n-face:\n" + entry);
  bad("uppercase id", "schema_version: 1\nmodels:\n  My-Model:\n" + entry);
  bad("path as an id", "schema_version: 1\nmodels:\n  ../x:\n" + entry);
  bad("uppercase hash",
      "schema_version: 1\nmodels:\n  m:\n    name: M\n    task: recognition\n"
      "    sha256: " +
          std::string(64, 'C') + "\n");
  bad("short hash",
      "schema_version: 1\nmodels:\n  m:\n    name: M\n    task: recognition\n    sha256: abc\n");
  bad("unknown task",
      "schema_version: 1\nmodels:\n  m:\n    name: M\n    task: magic\n"
      "    sha256: " +
          sha + "\n");
  bad("anti-spoofing without architecture",
      "schema_version: 1\nmodels:\n  m:\n    name: M\n    task: anti_spoofing\n    sha256: " + sha +
          "\n");
  bad("architecture on a recognition model",
      "schema_version: 1\nmodels:\n  m:\n" + entry + "    architecture: minifasv2\n");
  bad("unknown architecture",
      "schema_version: 1\nmodels:\n  m:\n    name: M\n    task: anti_spoofing\n"
      "    architecture: resnet\n    sha256: " +
          sha + "\n");
  bad("unknown field", "schema_version: 1\nmodels:\n  m:\n" + entry + "    path: /tmp/x.onnx\n");
  bad("no name",
      "schema_version: 1\nmodels:\n  m:\n    task: recognition\n    sha256: " + sha + "\n");
  bad("models is a list", "schema_version: 1\nmodels: [1, 2]\n");
  bad("not YAML", "schema_version: [1\n");

  using biopass::isModelId;
  expect(isModelId("a-b-9") && !isModelId("") && !isModelId("a_b") && !isModelId("a/b") &&
             !isModelId(std::string(65, 'a')),
         "model id rule");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: store_request_test FIXTURES_DIR\n");
    return 1;
  }
  storeRequestChecks(argv[1]);
  modelsRequestChecks();
  userModelsChecks();
  return finish();
}
