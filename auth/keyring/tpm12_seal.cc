#include "tpm12_seal.h"

#include <string.h>

#include <cstdio>
#include <string>
#include <vector>

#if defined(BIOPASS_HAVE_TSPI)
#include <dlfcn.h>
#include <tspi.h>
#endif

namespace biopass {

bool tpm12PayloadValid(const std::vector<uint8_t>& payload) {
  // A TPM_SEALED_DATA structure. The lower bound only catches an obvious non-match,
  // the TPM checks the rest when it unseals.
  return payload.size() >= 64 && payload.size() <= 1024;
}

#if defined(BIOPASS_HAVE_TSPI)

namespace {

constexpr UINT32 kPcr7 = 7;
constexpr TSS_HOBJECT kNoObject = 0;

// libtspi is loaded at run time, not linked, so the packages don't depend on
// trousers: TPM 2.0 users don't need it, and some distros can't install it.
// TPM 1.2 users install trousers anyway, for tcsd. tspi.h is only needed at
// build time, for the types and function signatures.
struct TspiApi {
  decltype(&Tspi_Context_Create) Context_Create;
  decltype(&Tspi_Context_Close) Context_Close;
  decltype(&Tspi_Context_Connect) Context_Connect;
  decltype(&Tspi_Context_GetTpmObject) Context_GetTpmObject;
  decltype(&Tspi_Context_LoadKeyByUUID) Context_LoadKeyByUUID;
  decltype(&Tspi_Context_CreateObject) Context_CreateObject;
  decltype(&Tspi_Context_CloseObject) Context_CloseObject;
  decltype(&Tspi_Context_FreeMemory) Context_FreeMemory;
  decltype(&Tspi_Policy_SetSecret) Policy_SetSecret;
  decltype(&Tspi_Policy_AssignToObject) Policy_AssignToObject;
  decltype(&Tspi_PcrComposite_SelectPcrIndex) PcrComposite_SelectPcrIndex;
  decltype(&Tspi_Data_Seal) Data_Seal;
  decltype(&Tspi_Data_Unseal) Data_Unseal;
  decltype(&Tspi_GetAttribData) GetAttribData;
  decltype(&Tspi_SetAttribData) SetAttribData;
};

template <typename Fn>
bool loadSymbol(void* lib, const char* name, Fn& fn) {
  fn = reinterpret_cast<Fn>(dlsym(lib, name));
  return fn != nullptr;
}

// Null when libtspi.so.1 or one of its functions is missing: no TPM 1.2 driver.
// The callers run with a fixed environment (no LD_LIBRARY_PATH), so the system
// library path decides which file loads. The library stays loaded until exit.
const TspiApi* loadTspi() {
  static const TspiApi* const api = []() -> const TspiApi* {
    void* lib = dlopen("libtspi.so.1", RTLD_NOW | RTLD_LOCAL);
    if (lib == nullptr) {
      return nullptr;
    }
    static TspiApi table;
    const bool ok =
        loadSymbol(lib, "Tspi_Context_Create", table.Context_Create) &&
        loadSymbol(lib, "Tspi_Context_Close", table.Context_Close) &&
        loadSymbol(lib, "Tspi_Context_Connect", table.Context_Connect) &&
        loadSymbol(lib, "Tspi_Context_GetTpmObject", table.Context_GetTpmObject) &&
        loadSymbol(lib, "Tspi_Context_LoadKeyByUUID", table.Context_LoadKeyByUUID) &&
        loadSymbol(lib, "Tspi_Context_CreateObject", table.Context_CreateObject) &&
        loadSymbol(lib, "Tspi_Context_CloseObject", table.Context_CloseObject) &&
        loadSymbol(lib, "Tspi_Context_FreeMemory", table.Context_FreeMemory) &&
        loadSymbol(lib, "Tspi_Policy_SetSecret", table.Policy_SetSecret) &&
        loadSymbol(lib, "Tspi_Policy_AssignToObject", table.Policy_AssignToObject) &&
        loadSymbol(lib, "Tspi_PcrComposite_SelectPcrIndex", table.PcrComposite_SelectPcrIndex) &&
        loadSymbol(lib, "Tspi_Data_Seal", table.Data_Seal) &&
        loadSymbol(lib, "Tspi_Data_Unseal", table.Data_Unseal) &&
        loadSymbol(lib, "Tspi_GetAttribData", table.GetAttribData) &&
        loadSymbol(lib, "Tspi_SetAttribData", table.SetAttribData);
    if (!ok) {
      dlclose(lib);
      return nullptr;
    }
    return &table;
  }();
  return api;
}

class TssObject {
 public:
  TssObject(const TspiApi& api, TSS_HCONTEXT ctx, TSS_FLAG type, TSS_FLAG init)
      : api_(api), ctx_(ctx) {
    TSS_HOBJECT object = kNoObject;
    if (api_.Context_CreateObject(ctx, type, init, &object) == TSS_SUCCESS) {
      handle_ = object;
    }
  }
  ~TssObject() {
    if (handle_ != kNoObject) {
      api_.Context_CloseObject(ctx_, handle_);
    }
  }
  TssObject(const TssObject&) = delete;
  TssObject& operator=(const TssObject&) = delete;

  TSS_HOBJECT get() const { return handle_; }
  bool ok() const { return handle_ != kNoObject; }

 private:
  const TspiApi& api_;
  TSS_HCONTEXT ctx_;
  TSS_HOBJECT handle_ = kNoObject;
};

// e.g. "Tspi_Data_Seal 0x00000001": the failing call and TSS result code, for the tool's message.
std::string tssStep(const char* step, unsigned rc) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%s 0x%08x", step, rc);
  return std::string(buf);
}

// TPM 1.2 seals the data under the ENCDATA object's usage secret and asks for
// that secret again on unseal. trousers has no default for it, so without a
// policy Tspi_Data_Unseal fails with TSS_E_POLICY_NO_SECRET. The well-known
// secret (20 zero bytes), the value tpm-tools uses, keeps the blob openable
// after a reboot. The TPM, not this value, is what protects it. The policy
// must outlive the call, so it is returned to the caller's scope.
std::unique_ptr<TssObject> wellKnownPolicy(const TspiApi& api, TSS_HCONTEXT ctx,
                                           TSS_HOBJECT object) {
  std::unique_ptr<TssObject> policy(
      new TssObject(api, ctx, TSS_OBJECT_TYPE_POLICY, TSS_POLICY_USAGE));
  if (!policy->ok()) {
    return nullptr;
  }
  BYTE secret[20] = {0};
  if (api.Policy_SetSecret(policy->get(), TSS_SECRET_MODE_SHA1, sizeof(secret), secret) !=
          TSS_SUCCESS ||
      api.Policy_AssignToObject(policy->get(), object) != TSS_SUCCESS) {
    return nullptr;
  }
  return policy;
}

}  // namespace

struct Tpm12Seal::Impl {
  explicit Impl(const TspiApi& tspi) : api(tspi) {}
  ~Impl() {
    if (ctx != kNoObject) {
      api.Context_Close(ctx);
    }
  }
  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  const TspiApi& api;
  TSS_HCONTEXT ctx = kNoObject;
  TSS_HKEY srk = kNoObject;
};

Tpm12Seal::Tpm12Seal(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Tpm12Seal::~Tpm12Seal() = default;

std::unique_ptr<Tpm12Seal> Tpm12Seal::openDevice() {
  const TspiApi* api = loadTspi();
  if (api == nullptr) {
    return nullptr;
  }
  TSS_HCONTEXT ctx = kNoObject;
  if (api->Context_Create(&ctx) != TSS_SUCCESS || ctx == kNoObject) {
    return nullptr;
  }
  std::unique_ptr<Impl> impl(new Impl(*api));
  impl->ctx = ctx;
  // tcsd is the only way in: TPM 1.2 has no /dev/tpmrm0. No daemon, no TPM.
  if (api->Context_Connect(impl->ctx, nullptr) != TSS_SUCCESS) {
    return nullptr;
  }
  TSS_HTPM tpm = kNoObject;
  if (api->Context_GetTpmObject(impl->ctx, &tpm) != TSS_SUCCESS) {
    return nullptr;
  }
  // Loading the storage root key fails when the TPM is cleared or has an owner password.
  TSS_UUID srk_uuid = TSS_UUID_SRK;
  if (api->Context_LoadKeyByUUID(impl->ctx, TSS_PS_TYPE_SYSTEM, srk_uuid, &impl->srk) !=
      TSS_SUCCESS) {
    return nullptr;
  }
  return std::unique_ptr<Tpm12Seal>(new Tpm12Seal(std::move(impl)));
}

TpmStatus Tpm12Seal::seal(const SecretBuffer& secret, bool pcr_bound,
                          std::vector<uint8_t>& payload) {
  payload.clear();
  detail_.clear();
  if (secret.empty() || secret.size() > kMaxSecretLen) {
    detail_ = "secret is empty or too long";
    return TpmStatus::Error;
  }
  TssObject enc(impl_->api, impl_->ctx, TSS_OBJECT_TYPE_ENCDATA, TSS_ENCDATA_SEAL);
  if (!enc.ok()) {
    detail_ = "Tspi_Context_CreateObject (ENCDATA_SEAL)";
    return TpmStatus::Error;
  }
  const std::unique_ptr<TssObject> enc_policy = wellKnownPolicy(impl_->api, impl_->ctx, enc.get());
  if (!enc_policy) {
    detail_ = "Tspi_Policy_SetSecret (seal)";
    return TpmStatus::Error;
  }

  TSS_HPCRS pcrs = kNoObject;
  std::unique_ptr<TssObject> pcr_info;
  if (pcr_bound) {
    pcr_info.reset(
        new TssObject(impl_->api, impl_->ctx, TSS_OBJECT_TYPE_PCRS, TSS_PCRS_STRUCT_INFO));
    if (!pcr_info->ok()) {
      detail_ = "Tspi_Context_CreateObject (PCRS)";
      return TpmStatus::PcrUnsupported;
    }
    const TSS_RESULT sel = impl_->api.PcrComposite_SelectPcrIndex(pcr_info->get(), kPcr7);
    if (sel != TSS_SUCCESS) {
      detail_ = tssStep("Tspi_PcrComposite_SelectPcrIndex", sel);
      return TpmStatus::PcrUnsupported;
    }
    pcrs = pcr_info->get();
  }

  // Tspi_Data_Seal wants the secret writable. Do not leave a second copy.
  std::vector<uint8_t> copy(secret.data(), secret.data() + secret.size());
  const TSS_RESULT rc = impl_->api.Data_Seal(enc.get(), impl_->srk,
                                             static_cast<UINT32>(copy.size()), copy.data(), pcrs);
  explicit_bzero(copy.data(), copy.size());
  if (rc != TSS_SUCCESS) {
    detail_ = tssStep("Tspi_Data_Seal", rc);
    return TpmStatus::Error;
  }

  BYTE* blob = nullptr;
  UINT32 blob_size = 0;
  const TSS_RESULT get = impl_->api.GetAttribData(
      enc.get(), TSS_TSPATTRIB_ENCDATA_BLOB, TSS_TSPATTRIB_ENCDATABLOB_BLOB, &blob_size, &blob);
  if (get != TSS_SUCCESS || blob == nullptr) {
    if (blob != nullptr) {
      impl_->api.Context_FreeMemory(impl_->ctx, blob);
    }
    detail_ = blob == nullptr ? std::string("Tspi_GetAttribData: empty blob")
                              : tssStep("Tspi_GetAttribData", get);
    return TpmStatus::Error;
  }
  payload.assign(blob, blob + blob_size);
  impl_->api.Context_FreeMemory(impl_->ctx, blob);
  if (!tpm12PayloadValid(payload)) {
    detail_ = "sealed blob size " + std::to_string(payload.size());
    payload.clear();
    return TpmStatus::Error;
  }

  SecretBuffer check;
  if (unseal(payload, pcr_bound, check) != TpmStatus::Ok || !check.equals(secret)) {
    detail_ =
        detail_.empty() ? std::string("unsealed secret differs") : "unseal after seal: " + detail_;
    payload.clear();
    return TpmStatus::Error;
  }
  detail_.clear();
  return TpmStatus::Ok;
}

TpmStatus Tpm12Seal::unseal(const std::vector<uint8_t>& payload, bool pcr_bound,
                            SecretBuffer& out) {
  out.clear();
  if (!tpm12PayloadValid(payload)) {
    return TpmStatus::LoadFailed;
  }
  TssObject enc(impl_->api, impl_->ctx, TSS_OBJECT_TYPE_ENCDATA, TSS_ENCDATA_SEAL);
  if (!enc.ok()) {
    detail_ = "Tspi_Context_CreateObject (ENCDATA_SEAL)";
    return TpmStatus::Error;
  }
  const std::unique_ptr<TssObject> enc_policy = wellKnownPolicy(impl_->api, impl_->ctx, enc.get());
  if (!enc_policy) {
    detail_ = "Tspi_Policy_SetSecret (unseal)";
    return TpmStatus::Error;
  }
  std::vector<uint8_t> copy = payload;
  const TSS_RESULT set = impl_->api.SetAttribData(enc.get(), TSS_TSPATTRIB_ENCDATA_BLOB,
                                                  TSS_TSPATTRIB_ENCDATABLOB_BLOB,
                                                  static_cast<UINT32>(copy.size()), copy.data());
  if (set != TSS_SUCCESS) {
    detail_ = tssStep("Tspi_SetAttribData (blob)", set);
    return TpmStatus::LoadFailed;
  }

  BYTE* secret = nullptr;
  UINT32 secret_size = 0;
  const TSS_RESULT rc = impl_->api.Data_Unseal(enc.get(), impl_->srk, &secret_size, &secret);
  if (rc != TSS_SUCCESS || secret == nullptr) {
    if (rc != TSS_SUCCESS) {
      detail_ = tssStep("Tspi_Data_Unseal", rc);
    } else {
      detail_ = "Tspi_Data_Unseal: no secret returned";
    }
    // TPM 1.2 reports a changed PCR 7 and a blob from another TPM the same way.
    // With the binding on, the PCR value is the one to tell the user about.
    return pcr_bound ? TpmStatus::PolicyFailed : TpmStatus::LoadFailed;
  }
  const bool ok = secret_size > 0 && out.assign(secret, secret_size);
  explicit_bzero(secret, secret_size);
  impl_->api.Context_FreeMemory(impl_->ctx, secret);
  return ok ? TpmStatus::Ok : TpmStatus::Error;
}

#else

// Built without trousers: no TPM 1.2 driver, so this never opens.
struct Tpm12Seal::Impl {};

Tpm12Seal::Tpm12Seal(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Tpm12Seal::~Tpm12Seal() = default;

std::unique_ptr<Tpm12Seal> Tpm12Seal::openDevice() { return nullptr; }

TpmStatus Tpm12Seal::seal(const SecretBuffer& secret, bool pcr_bound,
                          std::vector<uint8_t>& payload) {
  (void)secret;
  (void)pcr_bound;
  payload.clear();
  return TpmStatus::NoTpm;
}

TpmStatus Tpm12Seal::unseal(const std::vector<uint8_t>& payload, bool pcr_bound,
                            SecretBuffer& out) {
  (void)payload;
  (void)pcr_bound;
  out.clear();
  return TpmStatus::NoTpm;
}

#endif

std::string Tpm12Seal::lastErrorDetail() const { return detail_; }

}  // namespace biopass
