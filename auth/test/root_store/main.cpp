#include <endian.h>
#include <fcntl.h>
#include <pwd.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

#include <string>

#include "model_store.h"
#include "secure_dir.h"
#include "sha256.h"
#include "test_util.h"
#include "user_store.h"

using namespace testutil;
using biopass::ApplyResult;
using biopass::StoreRead;
using biopass::StoreRoot;
using biopass::StoreWrite;

namespace {

std::string replaceAll(std::string text, const std::string& from, const std::string& to) {
  for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
  }
  return text;
}

void secureDirChecks(const std::string& tmp) {
  const uid_t me = geteuid();
  biopass::UniqueFd made(biopass::openOwnedPath(tmp, "a/b/c", me, 2, 0755));
  expect(!made.ok(), "a missing component above the created ones is not created");
  mkdir((tmp + "/a").c_str(), 0755);
  made.reset(biopass::openOwnedPath(tmp, "a/b/c", me, 2, 0755));
  expect(made.ok() && modeOf(tmp + "/a/b/c") == 0755, "last two components are created");
  expect(biopass::UniqueFd(biopass::openOwnedPath(tmp, "a/b/c", me)).ok(), "open existing path");
  expect(!biopass::UniqueFd(biopass::openOwnedPath(tmp, "a/../a", me)).ok(), ".. is refused");
  expect(!biopass::UniqueFd(biopass::openOwnedPath(tmp, "a//b", me)).ok(),
         "empty component is refused");
  expect(!biopass::UniqueFd(biopass::openOwnedPath("relative", "a", me)).ok(),
         "relative base is refused");

  chmod((tmp + "/a/b").c_str(), 0775);
  expect(!biopass::UniqueFd(biopass::openOwnedPath(tmp, "a/b/c", me)).ok(),
         "group-writable directory in the middle is refused");
  chmod((tmp + "/a/b").c_str(), 0755);
  expect(!biopass::UniqueFd(biopass::openOwnedPath(tmp, "a/b/c", me + 1)).ok(),
         "directory owned by someone else is refused");

  expect(symlink((tmp + "/a/b").c_str(), (tmp + "/a/link").c_str()) == 0, "plant symlink");
  expect(!biopass::UniqueFd(biopass::openOwnedPath(tmp, "a/link/c", me)).ok(),
         "symlinked directory is refused");

  writeFile(tmp + "/a/file", "data");
  chmod((tmp + "/a/file").c_str(), 0644);
  biopass::UniqueFd dir(biopass::openOwnedPath(tmp, "a", me));
  std::string text;
  biopass::UniqueFd file(biopass::openOwnedFile(dir.get(), "file", me, 022, 16));
  expect(file.ok() && biopass::readAllFd(file.get(), 16, text) && text == "data",
         "owned file is read");
  expect(!biopass::UniqueFd(biopass::openOwnedFile(dir.get(), "file", me, 022, 3)).ok(),
         "file over the size limit is refused");
  chmod((tmp + "/a/file").c_str(), 0664);
  expect(!biopass::UniqueFd(biopass::openOwnedFile(dir.get(), "file", me, 022, 16)).ok(),
         "group-writable file is refused");
  chmod((tmp + "/a/file").c_str(), 0644);
  expect(!biopass::UniqueFd(biopass::openOwnedFile(dir.get(), "file", me + 1, 022, 16)).ok(),
         "file owned by someone else is refused");
  expect(symlink((tmp + "/a/file").c_str(), (tmp + "/a/filelink").c_str()) == 0, "plant symlink");
  expect(!biopass::UniqueFd(biopass::openOwnedFile(dir.get(), "filelink", me, 022, 16)).ok(),
         "symlinked file is refused");
  mkfifo((tmp + "/a/fifo").c_str(), 0644);
  alarm(10);  // a hang becomes a failed run
  expect(!biopass::UniqueFd(biopass::openOwnedFile(dir.get(), "fifo", me, 022, 16)).ok(),
         "FIFO is refused without blocking");
  alarm(0);
}

void modelStoreChecks(const std::string& tmp) {
  const StoreRoot root{tmp, "lib/biopass", geteuid()};
  mkdir((tmp + "/lib").c_str(), 0755);
  const std::string models = tmp + "/lib/biopass/models";
  const std::string model = cleanModel();
  const std::string sha = biopass::sha256Hex(model);
  std::string out;

  expect(biopass::modelFileName(sha) == sha + ".onnx", "file name is the hash");
  expect(biopass::modelFileName("../../etc/passwd").empty() &&
             biopass::modelFileName(std::string(64, 'A')).empty(),
         "anything but 64 lowercase hex gives no file name");
  expect(biopass::readStoreModel(root, sha, out) == StoreRead::NotFound, "nothing stored yet");
  expect(!biopass::storeHasModel(root, sha), "storeHasModel on an empty store");
  expect(biopass::removeStoreModel(root, sha) == StoreWrite::Ok, "remove with nothing stored");

  expect(biopass::installStoreModel(root, sha, model) == StoreWrite::Ok, "install");
  expect(modeOf(models) == 0755 && modeOf(models + "/" + sha + ".onnx") == 0644,
         "store dir is 0755, model is 0644");
  expect(biopass::readStoreModel(root, sha, out) == StoreRead::Ok && out == model, "read back");
  expect(biopass::storeHasModel(root, sha), "storeHasModel after install");
  expect(biopass::installStoreModel(root, sha, model) == StoreWrite::Ok,
         "installing the same model again is fine");
  {
    // A temp file left by an install that died is swept by the next install.
    const std::string dead = models + "/.dead.tmp";
    const std::string live = models + "/.live.tmp";
    writeFile(dead, "x");
    writeFile(live, "x");
    const time_t hour_ago = time(nullptr) - 3600;
    const struct timespec times[2] = {{hour_ago, 0}, {hour_ago, 0}};
    expect(utimensat(AT_FDCWD, dead.c_str(), times, 0) == 0, "age the dead temp file");
    expect(biopass::installStoreModel(root, sha, model) == StoreWrite::Ok && !exists(dead) &&
               exists(live),
           "an install sweeps old temp files and keeps recent ones");
    unlink(live.c_str());
  }
  expect(biopass::readStoreModel(root, "../../etc/passwd", out) == StoreRead::Invalid,
         "a path is not a hash");

  const std::string file = models + "/" + sha + ".onnx";
  chmod(file.c_str(), 0664);
  expect(biopass::readStoreModel(root, sha, out) == StoreRead::Unsafe,
         "group-writable model is refused");
  expect(biopass::installStoreModel(root, sha, model) == StoreWrite::Ok && modeOf(file) == 0644 &&
             biopass::readStoreModel(root, sha, out) == StoreRead::Ok,
         "install replaces an unsafe file");

  chmod(models.c_str(), 0775);
  expect(biopass::readStoreModel(root, sha, out) == StoreRead::Unsafe,
         "group-writable store dir is refused");
  expect(biopass::installStoreModel(root, sha, model) == StoreWrite::Unsafe,
         "group-writable store dir is refused for writes");
  chmod(models.c_str(), 0755);

  const std::string external = externalDataModel("weights.bin");
  const std::string external_sha = biopass::sha256Hex(external);
  expect(biopass::installStoreModel(root, external_sha, external) == StoreWrite::Ok,
         "installStoreModel itself does not scan (the tool does)");
  expect(biopass::readStoreModel(root, external_sha, out) == StoreRead::Invalid && out.empty(),
         "model with external data is refused on read");
  const std::string junk_sha = biopass::sha256Hex("junk");
  writeFile(models + "/" + junk_sha + ".onnx", "junk");
  chmod((models + "/" + junk_sha + ".onnx").c_str(), 0644);
  expect(biopass::readStoreModel(root, junk_sha, out) == StoreRead::Invalid,
         "non-ONNX content is refused on read");

  const std::string target = tmp + "/elsewhere.onnx";
  writeFile(target, model);
  const std::string link_sha(64, 'b');
  expect(symlink(target.c_str(), (models + "/" + link_sha + ".onnx").c_str()) == 0,
         "plant symlink");
  expect(biopass::readStoreModel(root, link_sha, out) == StoreRead::Unsafe,
         "symlinked model is refused");

  const StoreRoot wrong_owner{tmp, "lib/biopass", geteuid() + 1};
  expect(biopass::readStoreModel(wrong_owner, sha, out) == StoreRead::Unsafe,
         "store owned by someone else is refused");

  expect(biopass::removeStoreModel(root, sha) == StoreWrite::Ok && !exists(file), "remove");
  expect(biopass::readStoreModel(root, sha, out) == StoreRead::NotFound, "gone");
}

void userStoreChecks(const std::string& tmp, const std::string& defaults_yaml) {
  const struct passwd* self = getpwuid(geteuid());
  if (self == nullptr) {
    std::printf("SKIP user store checks: no passwd entry for this uid\n");
    return;
  }
  const StoreRoot root{tmp, "var/biopass", geteuid()};
  mkdir((tmp + "/var").c_str(), 0755);
  const biopass::StoreUser user{geteuid(), getegid(), self->pw_name};
  const std::string dir = tmp + "/var/biopass/users/" + std::to_string(user.uid);
  // The app-only key is not part of the stored config. The parser ignores it.
  const std::string config = defaults_yaml;
  expect(!config.empty(), "defaults.yaml is readable");

  expect(!biopass::UserStore::open(user.username, root).has_value(), "no store yet");

  biopass::StoreChange first;
  first.config = config;
  first.add_faces = {{"face_1.jpg", "jpeg-one"}, {"face_2.png", "png-two"}};
  biopass::StoreChange no_config;
  no_config.add_faces = first.add_faces;
  expect(biopass::applyStoreChange(root, user, no_config) == ApplyResult::BadInput,
         "a first save without a config is refused");
  expect(!exists(dir), "a refused save writes nothing");
  expect(biopass::applyStoreChange(root, user, first) == ApplyResult::Ok, "first save");

  expect(modeOf(tmp + "/var/biopass/users") == 0711, "users dir is 0711");
  expect(modeOf(dir) == 0750 && modeOf(dir + "/faces") == 0750, "user dirs are 0750");
  expect(modeOf(dir + "/config.yaml") == 0640 && modeOf(dir + "/meta.yaml") == 0640 &&
             modeOf(dir + "/faces/face_1.jpg") == 0640,
         "files are 0640");
  expect(!exists(dir + "/models.yaml"), "no models.yaml without custom models");
  // Read access is an ACL entry for the user (version + 5 entries of 8
  // bytes, the second one naming the uid), not the group.
  for (const std::string& path : {dir, dir + "/faces", dir + "/config.yaml"}) {
    unsigned char acl[64] = {};
    const ssize_t size = getxattr(path.c_str(), "system.posix_acl_access", acl, sizeof(acl));
    uint32_t id = 0;
    memcpy(&id, acl + 4 + 8 + 4, sizeof(id));
    expect(size == 44 && acl[4 + 8] == 0x02 && le32toh(id) == user.uid && acl[4 + 16 + 2] == 0,
           path + ": readable by the user through an ACL, not by the group");
  }
  // A helper run as the user (a lock screen) may search users/ but not read
  // it. Dropping our own read bit reproduces that when run non-root. Root
  // reads it anyway, so the check proves nothing then.
  if (geteuid() == 0) {
    std::printf("SKIP search-only users dir check: running as root\n");
  } else {
    chmod((tmp + "/var/biopass/users").c_str(), 0311);
    biopass::UniqueFd fd;
    biopass::StoreMeta meta;
    expect(biopass::openUserStoreDir(root, user.uid, fd, meta) == biopass::StoreState::Ok,
           "the store opens through a search-only users dir");
    expect(biopass::UserStore::open(user.username, root).has_value(),
           "UserStore::open works through a search-only users dir");
  }
  chmod((tmp + "/var/biopass/users").c_str(), 0711);

  {
    const auto store = biopass::UserStore::open(user.username, root);
    expect(store.has_value(), "store opens");
    if (store) {
      expect(store->meta().generation == 1 && store->meta().uid == user.uid &&
                 store->meta().username == user.username,
             "meta of the first generation");
      expect(store->readFile("config.yaml", 1 << 20) == config, "config reads back");
      expect(!store->readFile("../meta.yaml", 1 << 20) && !store->readFile("", 16) &&
                 !store->readFile("faces/face_1.jpg", 1 << 20),
             "readFile takes a plain name only");
      const auto names = store->faceNames();
      expect(names.size() == 2 && names[0] == "face_1.jpg" && names[1] == "face_2.png",
             "faces are listed sorted");
      expect(store->readFace("face_1.jpg") == std::string("jpeg-one"), "face reads back");
      expect(!store->readFace("../config.yaml") && !store->readFace("missing.jpg"),
             "readFace takes a face name only");
    }
  }

  biopass::StoreChange stale = first;
  stale.add_faces.clear();
  expect(biopass::applyStoreChange(root, user, stale) == ApplyResult::Conflict,
         "a change against an old generation is refused");

  const std::string sha(64, 'd');
  biopass::StoreChange second;
  second.expect_generation = 1;
  second.models =
      "schema_version: 1\nmodels:\n  my-model:\n    name: Mine\n"
      "    task: recognition\n    sha256: " +
      sha + "\n";
  second.config = replaceAll(config, "edgeface-s-gamma-05", "my-model");
  second.remove_faces = {"face_1.jpg"};
  second.add_faces = {{"face_3.jpeg", "jpeg-three"}};
  expect(biopass::applyStoreChange(root, user, second) == ApplyResult::Ok, "second save");
  {
    const auto store = biopass::UserStore::open(user.username, root);
    expect(store && store->meta().generation == 2, "generation counts up");
    if (store) {
      const auto names = store->faceNames();
      expect(names.size() == 2 && names[0] == "face_2.png" && names[1] == "face_3.jpeg",
             "kept, removed and added faces");
      expect(store->readFace("face_2.png") == std::string("png-two"), "kept face is intact");
      expect(store->readFile("models.yaml", 1 << 20) == second.models, "models.yaml is stored");
    }
  }
  expect(!exists(tmp + "/var/biopass/users/." + std::to_string(user.uid) + ".new"),
         "no temp directory left");

  const auto refused = [&](const std::string& what, biopass::StoreChange change) {
    change.expect_generation = 2;
    expect(biopass::applyStoreChange(root, user, change) == ApplyResult::BadInput, what);
  };
  biopass::StoreChange bad;
  bad.config = "schema_version: 1\n";
  refused("config of another schema version", bad);
  bad = {};
  bad.config = "{not yaml";
  refused("config that is not YAML", bad);
  bad = {};
  bad.config = replaceAll(config, "yolov8n-face", "no-such-model");
  refused("config naming an unknown model", bad);
  bad = {};
  bad.models = "schema_version: 1\nmodels: {}\n";
  refused("removing a custom model the config still names", bad);
  bad = {};
  bad.models =
      "schema_version: 1\nmodels:\n  yolov8n-face:\n    name: X\n"
      "    task: detection\n    sha256: " +
      sha + "\n";
  refused("custom model taking a built-in id", bad);
  bad = {};
  bad.add_faces = {{"../evil.jpg", "x"}};
  refused("face name with a path", bad);
  bad = {};
  bad.add_faces = {{".hidden.jpg", "x"}};
  refused("face name starting with a dot", bad);
  bad = {};
  bad.add_faces = {{"notes.txt", "x"}};
  refused("face name without an image extension", bad);
  bad = {};
  bad.add_faces = {{"a.jpg", "x"}, {"a.jpg", "y"}};
  refused("the same face twice", bad);
  bad = {};
  bad.add_faces = {{"a.jpg", ""}};
  refused("empty face", bad);
  bad = {};
  bad.add_faces = {{"face_2.png", "x"}};
  bad.remove_faces = {"face_2.png"};
  refused("adding and removing the same face", bad);
  bad = {};
  for (size_t i = 0; i < biopass::kMaxFaces; ++i) {
    bad.add_faces.emplace_back("many_" + std::to_string(i) + ".jpg", "x");
  }
  refused("more faces than the limit", bad);
  {
    const auto store = biopass::UserStore::open(user.username, root);
    expect(store && store->meta().generation == 2 && store->faceNames().size() == 2,
           "refused changes wrote nothing");
  }

  chmod(dir.c_str(), 0770);
  expect(!biopass::UserStore::open(user.username, root).has_value(),
         "group-writable user dir is refused");
  biopass::StoreChange touch;
  touch.expect_generation = 2;
  expect(biopass::applyStoreChange(root, user, touch) == ApplyResult::Unsafe,
         "group-writable user dir is refused for writes");
  chmod(dir.c_str(), 0750);

  chmod((dir + "/config.yaml").c_str(), 0660);
  {
    const auto store = biopass::UserStore::open(user.username, root);
    expect(store && !store->readFile("config.yaml", 1 << 20), "group-writable config is not read");
  }
  chmod((dir + "/config.yaml").c_str(), 0640);

  chmod((dir + "/faces").c_str(), 0770);
  {
    const auto store = biopass::UserStore::open(user.username, root);
    expect(store && store->faceNames().empty() && !store->readFace("face_2.png"),
           "group-writable faces dir gives no faces");
  }
  chmod((dir + "/faces").c_str(), 0750);

  expect(symlink((tmp + "/elsewhere.jpg").c_str(), (dir + "/faces/planted.jpg").c_str()) == 0,
         "plant symlink");
  writeFile(tmp + "/elsewhere.jpg", "planted");
  {
    const auto store = biopass::UserStore::open(user.username, root);
    expect(store && !store->readFace("planted.jpg"), "symlinked face is not read");
  }
  unlink((dir + "/faces/planted.jpg").c_str());

  const StoreRoot wrong_owner{tmp, "var/biopass", geteuid() + 1};
  expect(!biopass::UserStore::open(user.username, wrong_owner).has_value(),
         "store owned by someone else is refused");

  biopass::StoreUser renamed = user;
  renamed.username = "someone-else";
  biopass::StoreChange takeover;
  takeover.expect_generation = 2;
  expect(biopass::applyStoreChange(root, renamed, takeover) == ApplyResult::StaleOwner,
         "another account's store is not updated");
  takeover.expect_generation = 0;
  takeover.replace_stale = true;
  takeover.config = config;
  expect(biopass::applyStoreChange(root, renamed, takeover) == ApplyResult::Ok,
         "replace-stale starts a new store");
  expect(!biopass::UserStore::open(user.username, root).has_value(),
         "the old account name no longer opens the store");
  expect(biopass::applyStoreChange(root, renamed, takeover) == ApplyResult::Ok,
         "replace-stale replaces the account's own store");
  {
    biopass::UniqueFd fd;
    biopass::StoreMeta meta;
    expect(biopass::openUserStoreDir(root, user.uid, fd, meta) == biopass::StoreState::Ok &&
               meta.username == "someone-else" && meta.generation == 1,
           "the new store starts at generation 1");
    expect(!exists(dir + "/faces/face_2.png"), "the old account's faces are gone");
  }

  const auto uids = biopass::listStoreUids(root);
  // Root never has a store of its own. The test only does when run as root.
  expect(user.uid == 0 || (uids.size() == 1 && uids[0] == user.uid), "listStoreUids");
  expect(biopass::resetUserStore(root, user.uid) == ApplyResult::Ok && !exists(dir), "reset");
  expect(biopass::resetUserStore(root, user.uid) == ApplyResult::Ok, "reset with no store");
  {
    biopass::UniqueFd fd;
    biopass::StoreMeta meta;
    expect(biopass::openUserStoreDir(root, user.uid, fd, meta) == biopass::StoreState::Absent,
           "absent after reset");
  }

  {
    // A store whose meta.yaml cannot be parsed is replaced only when asked.
    biopass::StoreChange fresh;
    fresh.config = config;
    expect(biopass::applyStoreChange(root, user, fresh) == ApplyResult::Ok, "save after reset");
    writeFile(dir + "/meta.yaml", "not: [valid");
    biopass::StoreChange update = fresh;
    update.expect_generation = 1;
    expect(biopass::applyStoreChange(root, user, update) == ApplyResult::StaleOwner,
           "a store with a broken meta.yaml is not updated");
    fresh.replace_stale = true;
    expect(biopass::applyStoreChange(root, user, fresh) == ApplyResult::Ok &&
               biopass::UserStore::open(user.username, root).has_value(),
           "replace-stale starts over from a broken store");
    expect(biopass::resetUserStore(root, user.uid) == ApplyResult::Ok, "reset again");
  }

  using biopass::isFaceName;
  expect(isFaceName("face_1700000000123.jpg") && isFaceName("A-b.c.PNG") &&
             !isFaceName("a b.jpg") && !isFaceName("a/b.jpg") && !isFaceName(".jpg") &&
             !isFaceName(std::string(70, 'a') + ".jpg") && !isFaceName("a.gif"),
         "face name rule");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: root_store_test DEFAULTS_YAML\n");
    return 1;
  }
  umask(022);
  const std::string tmp = makeTempDir();
  secureDirChecks(tmp);
  modelStoreChecks(tmp);
  userStoreChecks(tmp, readFile(argv[1]));
  const std::string cleanup = "rm -rf '" + tmp + "'";
  if (system(cleanup.c_str()) != 0) {
    std::printf("cleanup failed\n");
  }
  return finish();
}
