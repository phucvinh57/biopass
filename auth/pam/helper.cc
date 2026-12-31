#include <fcntl.h>
#include <grp.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/stdout_sinks.h>
#include <spdlog/spdlog.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>

#include <CLI/CLI.hpp>
#include <algorithm>
#include <condition_variable>
#include <ctime>
#include <exception>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "auth_config.h"
#include "auth_deadline.h"
#include "auth_manager.h"
#include "authtok_channel.h"
#include "capture_policy.h"
#include "common/camera_capture.h"
#include "detection/face_detection.h"
#include "face_auth.h"
#include "fingerprint_auth.h"
#include "fs_user.h"
#include "helper_exit.h"
#include "image_io.h"
#include "ir_camera_as.h"
#include "keyring_services.h"
#include "passwd_entry.h"
#include "sealed_file.h"
#include "sealed_store.h"
#include "secret_buffer.h"
#include "shadow_check.h"
#include "status_reporter.h"
#include "tpm_seal.h"
#include "user_data.h"
#include "user_log.h"
#include "user_paths.h"
#include "user_session.h"

using biopass::Detection;
using biopass::FaceDetection;

static_assert(biopass::kMaxAuthtokLen == biopass::kMaxSecretLen);

namespace {

std::string todayDateString() {
  std::time_t now = std::time(nullptr);
  std::tm local{};
  localtime_r(&now, &local);
  char buf[sizeof("yyyy-mm-dd")];
  std::strftime(buf, sizeof(buf), "%Y-%m-%d", &local);
  return std::string(buf);
}

// Never write to stdout/stderr here. The PAM caller may parse them as a line
// protocol (GNOME Shell's polkit agent), and a stray line makes it retry auth
// in a loop.
void setupBiopassLogger(const std::string& username, bool debug) {
  std::vector<spdlog::sink_ptr> sinks;

  const std::optional<biopass::UserPaths> user =
      debug ? biopass::resolveUser(username) : std::nullopt;
  if (user) {
    const biopass::LogRoot root;
    biopass::UniqueFd dir(biopass::openUserLogDir(root, user->uid));
    const std::string log_path =
        dir.ok()
            ? biopass::touchLogFile(dir.get(), todayDateString() + ".log", root.owner, user->uid)
            : std::string();
    if (!log_path.empty()) {
      try {
        sinks.push_back(std::make_shared<spdlog::sinks::basic_file_sink_mt>(log_path,
                                                                            /*truncate=*/false));
      } catch (const spdlog::spdlog_ex&) {
      }
    }
  }

  auto logger = std::make_shared<spdlog::logger>("biopass", sinks.begin(), sinks.end());
  spdlog::set_default_logger(logger);
  spdlog::set_level(debug ? spdlog::level::debug : spdlog::level::off);
}

struct UnsealJob {
  std::mutex mutex;
  std::condition_variable done_cv;
  bool done = false;
  biopass::TpmStatus status = biopass::TpmStatus::Error;
  biopass::SecretBuffer password;
};

// Unseals `blob` with the TPM (TPM 2.0, else TPM 1.2), giving up at
// `deadline`. ESYS's synchronous calls ignore Esys_SetTimeout, so the work
// runs on a thread that is abandoned when late. Returns nullptr when
// abandoned. The thread is still blocked on the TPM device, so the caller
// must end the process with _exit() rather than return from main.
std::shared_ptr<UnsealJob> unsealWithDeadline(const biopass::SealedBlob& blob,
                                              std::chrono::steady_clock::time_point deadline) {
  auto job = std::make_shared<UnsealJob>();
  std::thread worker([job, blob]() {
    biopass::TpmStatus status = biopass::TpmStatus::NoTpm;
    // An escaping exception would abort the helper and fail a match.
    try {
      std::unique_ptr<biopass::TpmSeal> tpm = biopass::TpmSeal::openDevice();
      if (tpm) {
        status = tpm->unseal(blob, job->password);
      }
    } catch (...) {
      job->password.clear();
      status = biopass::TpmStatus::Error;
    }
    std::lock_guard<std::mutex> lock(job->mutex);
    job->status = status;
    job->done = true;
    job->done_cv.notify_all();
  });
  std::unique_lock<std::mutex> lock(job->mutex);
  if (!job->done_cv.wait_until(lock, deadline, [&job] { return job->done; })) {
    lock.unlock();
    worker.detach();
    return nullptr;
  }
  lock.unlock();
  worker.join();
  return job;
}

constexpr std::chrono::milliseconds kSessionQueryTimeout{500};

// The user's saved keyring password, still sealed. Nothing when there is none
// or it cannot be used.
std::optional<biopass::SealedBlob> loadSealedBlob(uid_t uid) {
  std::vector<uint8_t> data;
  const biopass::StoreResult read = biopass::readSealed(biopass::SealedStore{}, uid, data);
  if (read != biopass::StoreResult::Ok) {
    if (read != biopass::StoreResult::NotFound) {
      spdlog::warn("Biopass: saved keyring password unreadable ({})", static_cast<int>(read));
    }
    return std::nullopt;
  }
  std::optional<biopass::SealedBlob> blob = biopass::parseSealed(data.data(), data.size());
  if (!blob || blob->uid != uid) {
    spdlog::warn("Biopass: saved keyring password is malformed");
    return std::nullopt;
  }
  return blob;
}

// Says why the TPM did not give the password back: to the user when they can
// fix it by saving the password again, to the log otherwise.
void reportUnsealFailure(biopass::TpmStatus status, biopass::TpmBackend backend) {
  switch (status) {
    case biopass::TpmStatus::NoTpm:
      if (backend == biopass::TpmBackend::Tpm12) {
        // TPM 1.2 goes through tcsd, needs libtspi.so.1 (trousers) at run time
        // and a -DBIOPASS_TPM12=ON build.
        spdlog::warn(
            "Biopass: no usable TPM 1.2 (needs the trousers package with tcsd "
            "running, and a build with -DBIOPASS_TPM12=ON) to unlock the keyring");
      } else if (access("/dev/tpmrm0", F_OK) == 0) {
        // Present but not openable. On Fedora, SELinux denies xdm_t access
        // without the biopass policy module.
        spdlog::warn("Biopass: cannot open /dev/tpmrm0 to unlock the keyring (SELinux?)");
      } else {
        spdlog::warn("Biopass: no TPM to unlock the keyring");
      }
      return;
    case biopass::TpmStatus::PolicyFailed:
      biopass::reportInfo(
          "Secure Boot settings changed, so your keyring stays locked. Save your password again "
          "in Biopass.");
      return;
    case biopass::TpmStatus::LoadFailed:
      biopass::reportInfo(
          "The TPM was reset, so your keyring stays locked. Save your password again in Biopass.");
      return;
    default:
      spdlog::warn("Biopass: TPM unseal failed");
      return;
  }
}

// Never changes the authentication result. On any problem the keyring stays
// locked. Returns false when a stalled TPM was abandoned, and the caller must
// then _exit() (see unsealWithDeadline).
bool releaseKeyringPassword(const std::string& username, const std::string& service, int fd,
                            std::chrono::steady_clock::time_point kill_deadline) {
  // The sealed files are root-only, so a locker that runs PAM as the user
  // can't read them. Lockers that authenticate as root (GNOME via
  // gdm-password) do.
  if (fd < 0 || geteuid() != 0 || !biopass::isKeyringService(service)) {
    return true;
  }
  const std::optional<biopass::UserPaths> user = biopass::resolveUser(username);
  if (!user) {
    return true;
  }
  const std::optional<biopass::SealedBlob> blob = loadSealedBlob(user->uid);
  if (!blob) {
    return true;
  }
  if (biopass::hasGraphicalSession(user->uid, kSessionQueryTimeout)) {
    spdlog::info("Biopass: user already has a desktop session, keyring left as is");
    return true;
  }

  const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
      kill_deadline - std::chrono::steady_clock::now());
  if (left < biopass::kKeyringMinBudget) {
    spdlog::warn("Biopass: no time left to unlock the keyring");
    return true;
  }

  // The password is about to be in memory. No core dump, no ptrace.
  prctl(PR_SET_DUMPABLE, 0);
  const struct rlimit no_core = {0, 0};
  setrlimit(RLIMIT_CORE, &no_core);

  const std::shared_ptr<UnsealJob> job =
      unsealWithDeadline(*blob, kill_deadline - biopass::kKeyringMinBudget / 2);
  if (!job) {
    spdlog::warn("Biopass: TPM too slow, keyring not unlocked");
    return false;
  }
  if (job->status != biopass::TpmStatus::Ok) {
    reportUnsealFailure(job->status, blob->backend);
    return true;
  }
  const biopass::SecretBuffer& password = job->password;

  // Catches a changed password, and a uid that now belongs to someone else.
  const biopass::PasswordCheck check = biopass::verifyLocalPassword(username, password.c_str());
  if (check == biopass::PasswordCheck::Mismatch) {
    biopass::reportInfo(
        "Your password changed, so your keyring stays locked. Save it again in Biopass.");
    return true;
  }
  if (check == biopass::PasswordCheck::Unreadable) {
    spdlog::warn("Biopass: cannot read /etc/shadow to check the saved keyring password (SELinux?)");
    return true;
  }
  if (check != biopass::PasswordCheck::Match) {
    spdlog::warn("Biopass: cannot check the saved keyring password ({})", static_cast<int>(check));
    return true;
  }
  if (!biopass::writeAuthtok(fd, password.c_str(), password.size())) {
    spdlog::warn("Biopass: could not hand the keyring password to PAM");
  }
  return true;
}

// One reply line of the preview protocol.
void replyLine(const std::string& line) { std::cout << line << "\n" << std::flush; }

// A header line, then the JPEG bytes it announces.
void replyJpeg(const std::string& header, const std::vector<uint8_t>& jpeg) {
  std::cout << header << "\n";
  std::cout.write(reinterpret_cast<const char*>(jpeg.data()),
                  static_cast<std::streamsize>(jpeg.size()));
  std::cout.flush();
}

// FRAME: the whole picture. Face boxes ride on the header, largest first (the
// one CAPTURE takes); none without a detector.
void replyFrame(biopass::ICameraCaptureSession& session, FaceDetection* detector, int quality,
                std::vector<uint8_t>& jpeg) {
  ImageRGB img = session.capture();
  if (img.empty()) {
    replyLine("ERR capture failed");
    return;
  }
  if (!encodeJpeg(img, quality, jpeg)) {
    replyLine("ERR jpeg encode failed");
    return;
  }
  std::vector<Detection> faces;
  if (detector != nullptr) {
    faces = detector->inference(img);
  }
  std::ostringstream header;
  header << "OK " << jpeg.size() << " " << img.width << " " << img.height << " " << faces.size();
  for (const auto& face : faces) {
    header << " " << face.box.x1 << " " << face.box.y1 << " " << face.box.x2 << " " << face.box.y2;
  }
  replyJpeg(header.str(), jpeg);
}

// CAPTURE: the largest face, plus camera geometry when IR was requested.
void replyCapture(std::unique_ptr<biopass::ICameraCaptureSession>& session,
                  const std::optional<std::string>& camera, const std::string& ir_camera,
                  FaceDetection* detector, std::vector<uint8_t>& jpeg) {
  if (detector == nullptr) {
    replyLine("ERR detection model not loaded");
    return;
  }
  ImageRGB img = session->capture();
  if (img.empty()) {
    replyLine("ERR capture failed");
    return;
  }
  auto faces = detector->inference(img);
  if (faces.empty()) {
    replyLine("NO_FACE");
    return;
  }
  if (!encodeJpeg(faces[0].image, 95, jpeg)) {
    replyLine("ERR jpeg encode failed");
    return;
  }
  std::ostringstream header;
  header << "OK " << jpeg.size();
  if (!ir_camera.empty()) {
    if (faces.size() != 1) {
      replyLine("ERR IR calibration needs exactly one face in the RGB image");
      return;
    }
    const bool direct = biopass::shareLibcameraCamera(camera, ir_camera);
    session.reset();
    auto ir_session =
        biopass::openCameraSession(ir_camera,
                                   direct ? biopass::CameraCaptureFormat::DirectV4L2Grey
                                          : biopass::CameraCaptureFormat::V4L2Grey,
                                   biopass::kIrCaptureWarmupFrames, biopass::kIrCaptureTimeoutMs);
    if (!ir_session || !ir_session->isOpen()) {
      replyLine("ERR failed to open IR camera for calibration");
      return;
    }
    const biopass::AntiSpoofingConfig ir_defaults;
    const auto attempt = biopass::calibrateIrFromSession(
        *ir_session, [detector](const ImageRGB& frame) { return detector->inference(frame); },
        faces[0].box, img.width, img.height, direct, ir_defaults.ir_warmup_delay_ms,
        ir_defaults.ir_presence_timeout_ms);
    if (attempt.status == biopass::IrCalibrationStatus::UnusableImage) {
      replyLine("ERR IR calibration needs a usable monochrome IR image");
      return;
    }
    if (attempt.status == biopass::IrCalibrationStatus::NeedSingleFace) {
      replyLine("ERR IR calibration needs exactly one face in the IR image");
      return;
    }
    if (attempt.status == biopass::IrCalibrationStatus::DetectionFailed) {
      replyLine("ERR IR face detection failed during calibration");
      return;
    }
    if (!attempt.calibration) {
      replyLine("ERR IR calibration failed; keep your face still and centred");
      return;
    }
    const auto& calibration = *attempt.calibration;
    header << " " << img.width << " " << img.height << " " << calibration.ir_size[0] << " "
           << calibration.ir_size[1] << " " << calibration.area_ratio;
  }
  replyJpeg(header.str(), jpeg);
}

}  // namespace

// Streams JPEG frames over stdout, reads commands on stdin:
//   FRAME          -> OK <byte_count> <w> <h> <n> [<x1> <y1> <x2> <y2>]*n\n<bytes>
//                     | ERR <msg>\n  (n face boxes, largest first; 0 without a model)
//   CAPTURE        -> detect + crop the face, as a JPEG:
//                     OK <byte_count> [rgb_w rgb_h ir_w ir_h area_ratio]\n<bytes>
//                     | NO_FACE\n | ERR <msg>\n
//   QUIT           -> exit
// A captured face goes back over stdout, never into a file, so nothing the
// user's other processes can write sits between the capture and
// biopass-store.
int previewSession(const std::string& cameraPath, const std::string& irCameraPath,
                   const std::string& modelSha256, int jpegQuality) {
  std::optional<std::string> deviceOpt;
  if (!cameraPath.empty()) {
    deviceOpt = cameraPath;
  }

  spdlog::set_default_logger(std::make_shared<spdlog::logger>(
      "biopass", std::make_shared<spdlog::sinks::stderr_sink_mt>()));

  spdlog::set_level(spdlog::level::err);
  auto session = biopass::openCameraSession(deviceOpt);
  spdlog::set_level(spdlog::level::info);
  if (!session || !session->isOpen()) {
    std::cout << "ERR failed to open camera\n" << std::flush;
    return 1;
  }

  std::unique_ptr<FaceDetection> faceDetector;
  if (!modelSha256.empty()) {
    try {
      biopass::ModelBytes model;
      if (biopass::readStoreModel(biopass::StoreRoot{}, modelSha256, model.data) !=
          biopass::StoreRead::Ok) {
        throw std::runtime_error("the model is not installed");
      }
      faceDetector = std::make_unique<FaceDetection>(model);
    } catch (const std::exception& e) {
      std::cout << "ERR failed to load detection model: " << e.what() << "\n" << std::flush;
      return 1;
    }
  }

  std::cout << "READY\n" << std::flush;

  std::vector<uint8_t> jpegBuf;
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line == "QUIT") {
      break;
    }

    if (!session || !session->isOpen()) {
      session = biopass::openCameraSession(deviceOpt);
      if (!session || !session->isOpen()) {
        replyLine("ERR failed to reopen camera");
        continue;
      }
    }
    if (line == "FRAME") {
      replyFrame(*session, faceDetector.get(), jpegQuality, jpegBuf);
    } else if (line == "CAPTURE") {
      replyCapture(session, deviceOpt, irCameraPath, faceDetector.get(), jpegBuf);
    } else {
      replyLine("ERR unknown command");
    }
  }

  return 0;
}

// What test-login runs under, so a user's ignored-services list can't hide it
// by accident and the logs say where a run came from.
constexpr const char* kTestService = "biopass-test";

// Ends a run that stops before any method tries. `test_mode` runs always end
// with a RESULT line saying why (the app reads it). The auth path stays silent
// here: pam.cc has nothing to show for a skipped run.
biopass::HelperExit ignored(bool test_mode, const char* code) {
  if (test_mode) {
    biopass::reportResult(code);
  }
  return biopass::HelperExit::Ignore;
}

// `test_mode` is test-login: the calling user's own saved settings, face only
// (a fingerprint prompt would wait for a touch the test can't ask for), no
// greeting, and a RESULT line on every path.
biopass::HelperExit authenticate(const std::string& username, const std::string& service,
                                 bool test_mode = false) {
  using biopass::HelperExit;
  const auto deadline = std::chrono::steady_clock::now() + biopass::kAuthBudget;

  // No store (or one failing its checks) means Biopass is not set up for this
  // user, so step aside.
  const biopass::UserData data = biopass::UserData::load(username);
  if (!data.store) {
    return ignored(test_mode, "not_set_up");
  }
  const std::optional<biopass::BiopassConfig> loaded = biopass::readConfig(*data.store);
  if (!loaded) {
    return ignored(test_mode, "not_set_up");
  }
  const biopass::BiopassConfig& config = *loaded;

  if (!service.empty() &&
      std::find(config.strategy.ignore_services.begin(), config.strategy.ignore_services.end(),
                service) != config.strategy.ignore_services.end()) {
    return ignored(test_mode, "ignored");
  }

  setupBiopassLogger(username, config.strategy.debug);

  // sudo over ssh sets no remote PAM_RHOST, but the caller's logind session is
  // remote. The camera here says nothing about who is typing there.
  if (biopass::callerSessionIsRemote(getppid(), kSessionQueryTimeout)) {
    spdlog::info("Remote session, skipping face login");
    biopass::reportInfo("Face login is off in remote sessions");
    return ignored(test_mode, "ignored");
  }

  biopass::AuthConfig runtime_config;
  runtime_config.debug = config.strategy.debug;

  biopass::AuthManager manager;
  manager.setMode(config.strategy.execution_mode);
  manager.setConfig(runtime_config);
  manager.setDeadline(deadline);

  int numOfMethods = 0;
  for (const biopass::MethodKind method : config.strategy.order) {
    switch (method) {
      case biopass::MethodKind::Face:
        if (config.methods.face.enable) {
          manager.addMethod(
              std::make_unique<biopass::FaceAuth>(config.methods.face, username, data));
          numOfMethods++;
        }
        break;
      case biopass::MethodKind::Fingerprint:
        if (config.methods.fingerprint.enable && !test_mode) {
          manager.addMethod(std::make_unique<biopass::FingerprintAuth>(config.methods.fingerprint));
          numOfMethods++;
        }
        break;
    }
  }

  if (numOfMethods == 0) {
    return ignored(test_mode, "no_methods");
  }

  const biopass::AuthOutcome outcome = manager.authenticate(username);
  if (outcome == biopass::AuthOutcome::Success) {
    const std::optional<biopass::UserPaths> user = biopass::resolveUser(username);
    if (!test_mode && (!user || !biopass::hasGraphicalSession(user->uid, kSessionQueryTimeout))) {
      biopass::reportInfo("Hello, " + username + "!");
    }
  } else if (outcome == biopass::AuthOutcome::Failure && !biopass::errorReported()) {
    // A method that already said why (too dark, no face, ...) needs no generic line.
    biopass::reportError("Couldn't recognize you");
  }

  // Machine-readable end of the run: the exit code says success/failure/ignore,
  // this says why ("no_face", "too_dark", "camera_unavailable", "spoof_rejected",
  // "not_recognized", "timeout"); "failed" or "ignored" when no method gave a reason.
  std::string result_code = manager.failReason();
  if (outcome == biopass::AuthOutcome::Success) {
    result_code = "success";
  } else if (result_code.empty()) {
    result_code = outcome == biopass::AuthOutcome::Ignore ? "ignored" : "failed";
  }
  biopass::reportResult(result_code);
  return biopass::toHelperExit(outcome);
}

// Runs the face login for the account that started this process, for the
// settings page's "Test login". Status lines go to stdout, nothing else does.
// It never touches the keyring password, and never runs for root or another
// account: the username comes from the real uid, not from the command line.
int testLogin() {
  const uid_t uid = getuid();
  if (geteuid() == 0 || geteuid() != uid) {
    std::cerr << "test-login only runs as the calling, non-root user\n";
    return biopass::exitCode(biopass::HelperExit::AuthErr);
  }
  const std::optional<biopass::PasswdEntry> entry = biopass::passwdByUid(uid);
  if (!entry || entry->name.empty()) {
    std::cerr << "test-login: cannot resolve the calling user\n";
    return biopass::exitCode(biopass::HelperExit::AuthErr);
  }

  spdlog::set_default_logger(std::make_shared<spdlog::logger>("biopass"));
  spdlog::set_level(spdlog::level::off);
  setenv("TSS2_LOG", "all+NONE", 1);

  // Keep a private copy of stdout for the status lines, then point stdout and
  // stderr at /dev/null so a library can't write into the protocol.
  const int status_fd = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
  const int devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
  if (status_fd < 0 || devnull < 0) {
    std::cerr << "test-login: cannot set up the status channel\n";
    return biopass::exitCode(biopass::HelperExit::AuthErr);
  }
  dup2(devnull, STDOUT_FILENO);
  dup2(devnull, STDERR_FILENO);
  if (devnull > STDERR_FILENO) {
    close(devnull);
  }
  biopass::setStatusFd(status_fd);

  try {
    return biopass::exitCode(authenticate(entry->name, kTestService, /*test_mode=*/true));
  } catch (const std::exception& e) {
    spdlog::error("Biopass: test login threw: {}", e.what());
  } catch (...) {
    spdlog::error("Biopass: test login threw");
  }
  biopass::reportResult("failed");
  return biopass::exitCode(biopass::HelperExit::AuthErr);
}

int main(int argc, char** argv) {
  const auto kill_deadline =
      std::chrono::steady_clock::now() + biopass::kHelperTimeout - biopass::kTeardownMargin;

  CLI::App app{"Biopass Helper Tool"};
  app.set_version_flag("--version,-v", BIOPASS_VERSION);
  app.require_subcommand(1, 1);

  auto preview_cmd = app.add_subcommand(
      "preview-session",
      "Long-running camera session: streams JPEG frames + handles capture via stdin/stdout");
  std::string previewCameraPath, previewIrCameraPath, previewModelSha256;
  int previewQuality = 70;
  preview_cmd->add_option("--camera,-c", previewCameraPath,
                          "Camera device path (e.g. /dev/video0). Empty = auto-select first.");
  preview_cmd->add_option("--ir-camera", previewIrCameraPath,
                          "IR camera used to calibrate each CAPTURE; omitted = RGB only");
  preview_cmd->add_option("--model-sha256", previewModelSha256,
                          "SHA-256 of the detection model in /var/lib/biopass/models "
                          "(required for the CAPTURE command)");
  preview_cmd->add_option("--quality,-q", previewQuality,
                          "JPEG encoding quality 1-100 (default 70)");

  auto test_login_cmd = app.add_subcommand(
      "test-login", "Try the calling user's saved face login once; status lines go to stdout");

  std::string username;
  std::string pamService;
  int statusFd = -1;
  int authtokFd = -1;
  auto auth_cmd = app.add_subcommand("auth", "Authenticate a user with Biopass");
  auth_cmd->add_option("--username,-u", username, "Username for authentication")->required();
  auth_cmd->add_option("--service,-s", pamService, "PAM service name");
  auth_cmd->add_option("--status-fd", statusFd,
                       "Inherited fd for status lines relayed to the PAM conversation");
  auth_cmd->add_option("--authtok-fd", authtokFd,
                       "Inherited fd that receives the saved keyring password after a match");

  try {
    app.parse(argc, argv);
  } catch (const CLI::ParseError& e) {
    // CLI11 exits 0 for --help/--version, which the PAM module would read as
    // success, so every parse stop is an error here. Text goes to stderr,
    // never stdout, and the auth path prints nothing.
    const bool authMode = argc > 1 && std::string(argv[1]) == "auth";
    if (!authMode) {
      app.exit(e, std::cerr, std::cerr);
    }
    return biopass::exitCode(biopass::HelperExit::AuthErr);
  }

  if (app.got_subcommand(preview_cmd)) {
    return previewSession(previewCameraPath, previewIrCameraPath, previewModelSha256,
                          previewQuality);
  }

  if (app.got_subcommand(test_login_cmd)) {
    return testLogin();
  }

  if (app.got_subcommand(auth_cmd)) {
    // spdlog's default logger writes to stdout, which belongs to the PAM
    // caller. Silence it before anything logs. setupBiopassLogger replaces it
    // once the config is known.
    spdlog::set_default_logger(std::make_shared<spdlog::logger>("biopass"));
    spdlog::set_level(spdlog::level::off);
    // Same for libraries (tpm2-tss logs to stderr). Output goes to /dev/null.
    setenv("TSS2_LOG", "all+NONE", 1);
    const int devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (devnull >= 0) {
      dup2(devnull, STDOUT_FILENO);
      dup2(devnull, STDERR_FILENO);
      if (devnull > STDERR_FILENO) {
        close(devnull);
      }
    }
    // Close-on-exec, so no child (e.g. libcamera's IPA proxy) inherits it.
    if (authtokFd >= 0 && (authtokFd <= STDERR_FILENO || fcntl(authtokFd, F_GETFD) < 0 ||
                           fcntl(authtokFd, F_SETFD, FD_CLOEXEC) < 0)) {
      authtokFd = -1;
    }
    if (username.empty()) {
      return biopass::exitCode(biopass::HelperExit::Ignore);
    }
    // ScopedFsUser switches only the fsuid/fsgid. Root's supplementary groups
    // would still grant group access, so drop them before any thread starts.
    if (geteuid() == 0 && setgroups(0, nullptr) != 0) {
      return biopass::exitCode(biopass::HelperExit::AuthErr);
    }
    // Only methods that start scanning report, so skipped runs stay silent.
    biopass::setStatusFd(statusFd);
    // An unexpected exception would abort with a core dump. Fail closed.
    try {
      const biopass::HelperExit result = authenticate(username, pamService);
      if (result == biopass::HelperExit::Ok) {
        // Its own try: a keyring problem must not turn a match into AuthErr.
        bool finished = true;
        try {
          finished = releaseKeyringPassword(username, pamService, authtokFd, kill_deadline);
        } catch (...) {
          spdlog::warn("Biopass: keyring unlock threw");
        }
        if (!finished) {
          // A thread is still blocked on the TPM: skip static destructors.
          spdlog::default_logger()->flush();
          _exit(biopass::exitCode(result));
        }
      }
      if (authtokFd >= 0) {
        close(authtokFd);
      }
      return biopass::exitCode(result);
    } catch (const std::exception& e) {
      spdlog::error("Biopass: authentication threw: {}", e.what());
    } catch (...) {
      spdlog::error("Biopass: authentication threw");
    }
    return biopass::exitCode(biopass::HelperExit::AuthErr);
  }

  spdlog::error("No valid subcommand provided");
  return 1;
}
