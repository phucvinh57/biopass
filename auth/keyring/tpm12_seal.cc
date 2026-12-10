#include "tpm12_seal.h"

#include <string.h>

#include <vector>

#if defined(BIOPASS_HAVE_TSPI)
#include <tspi.h>
#endif

namespace biopass {

bool tpm12PayloadValid(const std::vector<uint8_t>& payload) {
  // A TPM_SEALED_DATA structure: two digests, an auth session, the parent's
  // public half and the sealed bytes. The lower bound only catches a file that
  // is obviously not one; the TPM checks the rest when it unseals.
  return payload.size() >= 64 && payload.size() <= 1024;
}

#if defined(BIOPASS_HAVE_TSPI)

namespace {

// TPM 1.2 PCR 7 records the Secure Boot configuration, as in TPM 2.0.
constexpr UINT32 kPcr7 = 7;
constexpr TSS_HOBJECT kNoObject = 0;

// Closes an object on its context when it goes out of scope.
class TssObject {
 public:
  TssObject(TSS_HCONTEXT ctx, TSS_FLAG type, TSS_FLAG init) : ctx_(ctx) {
    TSS_HOBJECT object = kNoObject;
    if (Tspi_Context_CreateObject(ctx, type, init, &object) == TSS_SUCCESS) {
      handle_ = object;
    }
  }
  ~TssObject() {
    if (handle_ != kNoObject) {
      Tspi_Context_CloseObject(ctx_, handle_);
    }
  }
  TssObject(const TssObject&) = delete;
  TssObject& operator=(const TssObject&) = delete;

  TSS_HOBJECT get() const { return handle_; }
  bool ok() const { return handle_ != kNoObject; }

 private:
  TSS_HCONTEXT ctx_;
  TSS_HOBJECT handle_ = kNoObject;
};

}  // namespace

struct Tpm12Seal::Impl {
  TSS_HCONTEXT ctx = kNoObject;
  TSS_HKEY srk = kNoObject;

  ~Impl() {
    if (ctx != kNoObject) {
      // Closes the SRK with it.
      Tspi_Context_Close(ctx);
    }
  }
};

Tpm12Seal::Tpm12Seal(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Tpm12Seal::~Tpm12Seal() = default;

std::unique_ptr<Tpm12Seal> Tpm12Seal::openDevice() {
  TSS_HCONTEXT ctx = kNoObject;
  if (Tspi_Context_Create(&ctx) != TSS_SUCCESS || ctx == kNoObject) {
    return nullptr;
  }
  std::unique_ptr<Impl> impl(new Impl());
  impl->ctx = ctx;
  // tcsd is the only way in: TPM 1.2 has no /dev/tpmrm0. No daemon, no TPM.
  if (Tspi_Context_Connect(impl->ctx, nullptr) != TSS_SUCCESS) {
    return nullptr;
  }
  TSS_HTPM tpm = kNoObject;
  if (Tspi_Context_GetTpmObject(impl->ctx, &tpm) != TSS_SUCCESS) {
    return nullptr;
  }
  // The storage root key is the parent every seal goes under. Loading it fails
  // when the TPM is cleared or has an owner password.
  TSS_UUID srk_uuid = TSS_UUID_SRK;
  if (Tspi_Context_LoadKeyByUUID(impl->ctx, TSS_PS_TYPE_SYSTEM, srk_uuid, &impl->srk) !=
      TSS_SUCCESS) {
    return nullptr;
  }
  return std::unique_ptr<Tpm12Seal>(new Tpm12Seal(std::move(impl)));
}

TpmStatus Tpm12Seal::seal(const SecretBuffer& secret, bool pcr_bound,
                          std::vector<uint8_t>& payload) {
  payload.clear();
  if (secret.empty() || secret.size() > kMaxSecretLen) {
    return TpmStatus::Error;
  }
  TssObject enc(impl_->ctx, TSS_OBJECT_TYPE_ENCDATA, TSS_ENCDATA_SEAL);
  if (!enc.ok()) {
    return TpmStatus::Error;
  }

  TSS_HPCRS pcrs = kNoObject;
  std::unique_ptr<TssObject> pcr_info;
  if (pcr_bound) {
    pcr_info.reset(new TssObject(impl_->ctx, TSS_OBJECT_TYPE_PCRS, TSS_PCRS_STRUCT_INFO));
    if (!pcr_info->ok() ||
        Tspi_PcrComposite_SelectPcrIndex(pcr_info->get(), kPcr7) != TSS_SUCCESS) {
      return TpmStatus::PcrUnsupported;
    }
    pcrs = pcr_info->get();
  }

  // Tspi_Data_Seal wants the secret writable; do not leave a second copy.
  std::vector<uint8_t> copy(secret.data(), secret.data() + secret.size());
  const TSS_RESULT rc =
      Tspi_Data_Seal(enc.get(), impl_->srk, static_cast<UINT32>(copy.size()), copy.data(), pcrs);
  explicit_bzero(copy.data(), copy.size());
  if (rc != TSS_SUCCESS) {
    return TpmStatus::Error;
  }

  BYTE* blob = nullptr;
  UINT32 blob_size = 0;
  const TSS_RESULT get = Tspi_GetAttribData(enc.get(), TSS_TSPATTRIB_ENCDATA_BLOB,
                                            TSS_TSPATTRIB_ENCDATABLOB_BLOB, &blob_size, &blob);
  if (get != TSS_SUCCESS || blob == nullptr) {
    if (blob != nullptr) {
      Tspi_Context_FreeMemory(impl_->ctx, blob);
    }
    return TpmStatus::Error;
  }
  payload.assign(blob, blob + blob_size);
  Tspi_Context_FreeMemory(impl_->ctx, blob);
  if (!tpm12PayloadValid(payload)) {
    payload.clear();
    return TpmStatus::Error;
  }

  // Prove the blob unseals again before anything is stored.
  SecretBuffer check;
  if (unseal(payload, pcr_bound, check) != TpmStatus::Ok || !check.equals(secret)) {
    payload.clear();
    return TpmStatus::Error;
  }
  return TpmStatus::Ok;
}

TpmStatus Tpm12Seal::unseal(const std::vector<uint8_t>& payload, bool pcr_bound,
                            SecretBuffer& out) {
  out.clear();
  if (!tpm12PayloadValid(payload)) {
    return TpmStatus::LoadFailed;
  }
  TssObject enc(impl_->ctx, TSS_OBJECT_TYPE_ENCDATA, TSS_ENCDATA_SEAL);
  if (!enc.ok()) {
    return TpmStatus::Error;
  }
  std::vector<uint8_t> copy = payload;
  if (Tspi_SetAttribData(enc.get(), TSS_TSPATTRIB_ENCDATA_BLOB, TSS_TSPATTRIB_ENCDATABLOB_BLOB,
                         static_cast<UINT32>(copy.size()), copy.data()) != TSS_SUCCESS) {
    return TpmStatus::LoadFailed;
  }

  BYTE* secret = nullptr;
  UINT32 secret_size = 0;
  const TSS_RESULT rc = Tspi_Data_Unseal(enc.get(), impl_->srk, &secret_size, &secret);
  if (rc != TSS_SUCCESS || secret == nullptr) {
    // TPM 1.2 reports a changed PCR 7 and a blob from another TPM the same way;
    // with the binding on, the PCR value is the one to tell the user about.
    return pcr_bound ? TpmStatus::PolicyFailed : TpmStatus::LoadFailed;
  }
  const bool ok = secret_size > 0 && out.assign(secret, secret_size);
  explicit_bzero(secret, secret_size);
  Tspi_Context_FreeMemory(impl_->ctx, secret);
  return ok ? TpmStatus::Ok : TpmStatus::Error;
}

#else

// Built without trousers: there is no TPM 1.2 driver, so this strategy never
// opens and TpmSeal uses TPM 2.0 or reports "no TPM".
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

}  // namespace biopass
