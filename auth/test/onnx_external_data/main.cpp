// An ONNX initializer can keep its data in an external file, which ONNX
// Runtime opens by itself, by path, while building the session. Checks that
// makeEngineFromStore() (face/common/onnx_session.h) never gets that far:
// a model is loaded only from the model store, and one with external data is
// refused before ONNX Runtime sees it, even when the data file is readable.

#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include "model_store.h"
#include "onnx_session.h"
#include "sha256.h"
#include "test_util.h"

using namespace testutil;

namespace {

bool builds(const std::string& username, const biopass::StoreRoot& root,
            const std::string& sha256) {
  try {
    biopass::makeEngineFromStore<biopass::OnnxSession>(username, root, sha256, "test");
    return true;
  } catch (const std::exception&) {
    return false;
  }
}

}  // namespace

int main() {
  umask(022);
  const std::string dir = makeTempDir();
  expect(chdir(dir.c_str()) == 0, "enter temp dir");
  const struct passwd* self = getpwuid(geteuid());
  expect(self != nullptr, "current user has a passwd entry");
  if (self == nullptr) {
    return finish();
  }
  const std::string user = self->pw_name;
  const biopass::StoreRoot root{dir, "store", geteuid()};

  const std::string clean = cleanModel();
  const std::string clean_sha = biopass::sha256Hex(clean);
  expect(biopass::installStoreModel(root, clean_sha, clean) == biopass::StoreWrite::Ok,
         "install a model with inline data");
  expect(builds(user, root, clean_sha), "a model from the store builds");

  // The external data file exists and is readable: ORT would load it.
  writeFile(dir + "/weights.bin", std::string(64, '\0'));
  const std::string external = externalDataModel("weights.bin");
  const std::string external_sha = biopass::sha256Hex(external);
  expect(biopass::installStoreModel(root, external_sha, external) == biopass::StoreWrite::Ok,
         "put a model with external data in the store");
  expect(!builds(user, root, external_sha),
         "a model with external data is refused, readable data file or not");

  expect(!builds(user, root, std::string(64, 'e')), "a hash that is not in the store is refused");
  expect(!builds(user, root, dir + "/model.onnx"), "a path is not a model name");
  expect(!builds("biopass-no-such-user", root, clean_sha), "unknown user is refused");

  chmod((dir + "/store/models").c_str(), 0775);
  expect(!builds(user, root, clean_sha), "a group-writable store is refused");

  const std::string cleanup = "rm -rf '" + dir + "'";
  if (system(cleanup.c_str()) != 0) {
    std::printf("cleanup failed\n");
  }
  return finish();
}
