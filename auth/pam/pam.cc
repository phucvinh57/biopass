#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <security/pam_appl.h>
#include <security/pam_modules.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include <chrono>
#include <string>
#include <vector>

#include "authtok_channel.h"
#include "helper_argv.h"
#include "helper_status.h"
#include "helper_wait.h"
#include "remote_host.h"

namespace {

// The whole environment of the programs this module starts.
constexpr char kChildPath[] = "PATH=/usr/sbin:/usr/bin:/sbin:/bin";

// Whether the module was given this option in the PAM config line.
bool hasArg(int argc, const char** argv, const char* name) {
  for (int i = 0; i < argc; ++i) {
    if (argv[i] != nullptr && strcmp(argv[i], name) == 0) {
      return true;
    }
  }
  return false;
}

// Status text must never change the authentication result.
void sendMessage(pam_handle_t* pamh, int style, const std::string& text) {
  const void* item = nullptr;
  if (pam_get_item(pamh, PAM_CONV, &item) != PAM_SUCCESS || item == nullptr) {
    return;
  }
  const struct pam_conv* conv = static_cast<const struct pam_conv*>(item);
  if (conv->conv == nullptr) {
    return;
  }

  struct pam_message msg;
  msg.msg_style = style;
  msg.msg = text.c_str();
  const struct pam_message* msgp = &msg;
  struct pam_response* resp = nullptr;
  if (conv->conv(1, &msgp, &resp, conv->appdata_ptr) == PAM_SUCCESS && resp != nullptr) {
    free(resp->resp);
    free(resp);
  }
}

void relayStatusLine(pam_handle_t* pamh, const std::string& line) {
  static constexpr char kInfo[] = "INFO ";
  static constexpr char kError[] = "ERROR ";
  if (line.compare(0, sizeof(kInfo) - 1, kInfo) == 0) {
    sendMessage(pamh, PAM_TEXT_INFO, line.substr(sizeof(kInfo) - 1));
  } else if (line.compare(0, sizeof(kError) - 1, kError) == 0) {
    sendMessage(pamh, PAM_ERROR_MSG, line.substr(sizeof(kError) - 1));
  }
}

// Does not override a PAM_AUTHTOK another module set. Cannot change the result.
void takeAuthtok(pam_handle_t* pamh, int fd) {
  char buf[biopass::kMaxAuthtokLen + 2];
  if (biopass::readAuthtok(fd, buf, sizeof(buf)) > 0) {
    const void* existing = nullptr;
    if (pam_get_item(pamh, PAM_AUTHTOK, &existing) == PAM_SUCCESS && existing == nullptr) {
      pam_set_item(pamh, PAM_AUTHTOK, buf);  // libpam keeps its own copy
    }
  }
  explicit_bzero(buf, sizeof(buf));
}

int runHelperWithDeadline(pam_handle_t* pamh, const char* username, const char* service, bool quiet,
                          bool want_authtok) {
  int status_pipe[2] = {-1, -1};
  if (!quiet && pipe2(status_pipe, O_CLOEXEC) != 0) {
    status_pipe[0] = -1;
    status_pipe[1] = -1;
  }
  int authtok_pipe[2] = {-1, -1};
  if (want_authtok && pipe2(authtok_pipe, O_CLOEXEC) != 0) {
    authtok_pipe[0] = -1;
    authtok_pipe[1] = -1;
  }
  auto close_pipes = [&]() {
    for (int fd : {status_pipe[0], status_pipe[1], authtok_pipe[0], authtok_pipe[1]}) {
      if (fd >= 0) {
        close(fd);
      }
    }
  };

  // Built before fork(): allocation isn't async-signal-safe and the PAM
  // caller may be multithreaded. The relay callback too, so nothing between
  // fork() and the wait can throw and leave the helper unwatched.
  std::vector<std::string> arg_strings;
  std::vector<char*> args;
  biopass::StatusLineFn on_line;
  try {
    arg_strings = biopass::buildHelperArgv(username, service, status_pipe[1], authtok_pipe[1]);
    for (std::string& arg : arg_strings) {
      args.push_back(arg.data());
    }
    args.push_back(nullptr);
    on_line = [pamh](const std::string& line) { relayStatusLine(pamh, line); };
  } catch (...) {
    args.clear();
  }

  pid_t pid = args.empty() ? -1 : fork();
  if (pid < 0) {
    close_pipes();
    return PAM_AUTH_ERR;
  }
  if (pid == 0) {
    if (status_pipe[1] >= 0) {
      close(status_pipe[0]);
      fcntl(status_pipe[1], F_SETFD, 0);
    }
    if (authtok_pipe[1] >= 0) {
      close(authtok_pipe[0]);
      fcntl(authtok_pipe[1], F_SETFD, 0);
    }

    // The helper runs with the caller's privileges (often root), so it gets a
    // fixed environment. LD_*, LIBCAMERA_IPA_*, HOME and XDG_CONFIG_HOME would
    // let the invoking user pick code or config it loads.
    char* const helper_env[] = {const_cast<char*>(kChildPath), nullptr};

    execve("/usr/bin/biopass-helper", args.data(), helper_env);

    // execve failed. No perror(): the caller may parse inherited stdio as a
    // strict line protocol (GNOME Shell's polkit agent).
    _exit(biopass::exitCode(biopass::HelperExit::AuthErr));
  }

  if (status_pipe[1] >= 0) {
    close(status_pipe[1]);
  }
  if (authtok_pipe[1] >= 0) {
    close(authtok_pipe[1]);
  }
  // noexcept: kills the helper and fails closed if relaying throws.
  const int result = biopass::waitForHelper(pid, status_pipe[0], biopass::kHelperTimeout, on_line);
  if (authtok_pipe[0] >= 0) {
    if (result == PAM_SUCCESS) {
      takeAuthtok(pamh, authtok_pipe[0]);
    }
    close(authtok_pipe[0]);
  }
  return result;
}

constexpr std::chrono::seconds kKeyringUpdateTimeout{30};

bool updateSavedPassword(const char* username, const char* password) {
  const size_t len = strlen(password);
  if (!biopass::isValidAuthtok(password, len)) {
    return false;
  }

  // Written before fork(). It fits in the pipe buffer, and no write can raise
  // SIGPIPE in the caller if the child exits early.
  int stdin_pipe[2] = {-1, -1};
  if (pipe2(stdin_pipe, O_CLOEXEC) != 0) {
    return false;
  }
  const bool written = biopass::writeAuthtok(stdin_pipe[1], password, len);
  close(stdin_pipe[1]);
  const int devnull = written ? open("/dev/null", O_RDWR | O_CLOEXEC) : -1;
  if (devnull < 0) {
    close(stdin_pipe[0]);
    return false;
  }

  char* const args[] = {const_cast<char*>("biopass-keyring"), const_cast<char*>("update"),
                        const_cast<char*>(username), nullptr};
  const pid_t pid = fork();
  if (pid == 0) {
    // stdout/stderr go nowhere because the caller's terminal may be parsed
    // (GNOME Settings drives passwd through a pty). Full root, as pkexec
    // gives it: passwd is setuid, so only the effective ids are 0 here.
    if (dup2(stdin_pipe[0], STDIN_FILENO) < 0 || dup2(devnull, STDOUT_FILENO) < 0 ||
        dup2(devnull, STDERR_FILENO) < 0 || setgroups(0, nullptr) != 0 || setresgid(0, 0, 0) != 0 ||
        setresuid(0, 0, 0) != 0) {
      _exit(1);
    }
    char* const env[] = {const_cast<char*>(kChildPath), nullptr};
    execve("/usr/libexec/biopass/biopass-keyring", args, env);
    _exit(1);
  }
  close(stdin_pipe[0]);
  close(devnull);
  if (pid < 0) {
    return false;
  }
  return biopass::waitForHelper(pid, -1, kKeyringUpdateTimeout, nullptr) == PAM_SUCCESS;
}

}  // namespace

PAM_EXTERN int pam_sm_authenticate(pam_handle_t* pamh, int flags, int argc, const char** argv) {
  const bool quiet = (flags & PAM_SILENT) != 0 || hasArg(argc, argv, "quiet");
  // "authtok": after a match, hand the saved password to the modules below
  // (pam_gnome_keyring, pam_kwallet). Opt-in, because pam_unix with
  // try_first_pass after this module would take it as a typed password.
  const bool want_authtok = hasArg(argc, argv, "authtok") && geteuid() == 0;

  const char* service = nullptr;
  if (pam_get_item(pamh, PAM_SERVICE, (const void**)&service) != PAM_SUCCESS) {
    service = nullptr;
  }

  const char* username = nullptr;
  int retval = pam_get_user(pamh, &username, NULL);
  if (retval != PAM_SUCCESS) {
    return retval;
  }

  // Login from another machine: the camera here proves nothing. Ignore, so the
  // next module (password) decides.
  const char* rhost = nullptr;
  if (pam_get_item(pamh, PAM_RHOST, (const void**)&rhost) != PAM_SUCCESS) {
    rhost = nullptr;
  }
  char hostname[HOST_NAME_MAX + 1] = {};
  if (gethostname(hostname, sizeof(hostname) - 1) != 0) {
    hostname[0] = '\0';
  }

  // C caller: no exception may cross this boundary.
  try {
    if (biopass::isRemoteHost(rhost, hostname)) {
      return PAM_IGNORE;
    }
    return runHelperWithDeadline(pamh, username, service, quiet, want_authtok);
  } catch (...) {
    return PAM_AUTH_ERR;
  }
}

PAM_EXTERN int pam_sm_open_session(pam_handle_t*, int, int, const char**) { return PAM_IGNORE; }

PAM_EXTERN int pam_sm_acct_mgmt(pam_handle_t*, int, int, const char**) { return PAM_IGNORE; }

PAM_EXTERN int pam_sm_close_session(pam_handle_t*, int, int, const char**) { return PAM_IGNORE; }

// Must run after the rule that changes the password and only when it
// succeeded (the Debian/Ubuntu "Additional" block). Always PAM_IGNORE.
PAM_EXTERN int pam_sm_chauthtok(pam_handle_t* pamh, int flags, int argc, const char** argv) {
  // PAM_PRELIM_CHECK runs before anything changed. Only root can replace a
  // saved password.
  if ((flags & PAM_UPDATE_AUTHTOK) == 0 || geteuid() != 0) {
    return PAM_IGNORE;
  }
  const bool quiet = (flags & PAM_SILENT) != 0 || hasArg(argc, argv, "quiet");

  const void* username = nullptr;
  const void* password = nullptr;
  if (pam_get_item(pamh, PAM_USER, &username) != PAM_SUCCESS || username == nullptr ||
      pam_get_item(pamh, PAM_AUTHTOK, &password) != PAM_SUCCESS || password == nullptr) {
    return PAM_IGNORE;
  }

  // C caller: no exception may cross this boundary.
  try {
    if (!updateSavedPassword(static_cast<const char*>(username),
                             static_cast<const char*>(password)) &&
        !quiet) {
      sendMessage(pamh, PAM_ERROR_MSG,
                  "Biopass could not update the password saved for keyring unlock. "
                  "Save it again in the Biopass app.");
    }
  } catch (...) {
  }
  return PAM_IGNORE;
}

PAM_EXTERN int pam_sm_setcred(pam_handle_t*, int, int, const char**) { return PAM_IGNORE; }
