#include "tpm_seal.h"

#include "tpm12_seal.h"
#include "tpm2_seal.h"

namespace biopass {

std::unique_ptr<TpmSeal> TpmSeal::openDevice() {
  // Prefer TPM 2.0. A computer has one TPM, so TPM 1.2 is only tried when
  // TPM 2.0 is not there to open.
  if (std::unique_ptr<Tpm2Seal> tpm2 = Tpm2Seal::openDevice()) {
    return std::unique_ptr<TpmSeal>(new TpmSeal(std::move(tpm2)));
  }
  if (std::unique_ptr<Tpm12Seal> tpm12 = Tpm12Seal::openDevice()) {
    return std::unique_ptr<TpmSeal>(new TpmSeal(std::move(tpm12)));
  }
  return nullptr;
}

std::unique_ptr<TpmSeal> TpmSeal::openTpm2Tcti(TSS2_TCTI_INIT_FUNC init, const char* conf) {
  std::unique_ptr<Tpm2Seal> tpm2 = Tpm2Seal::openTcti(init, conf);
  if (!tpm2) {
    return nullptr;
  }
  return std::unique_ptr<TpmSeal>(new TpmSeal(std::move(tpm2)));
}

TpmSeal::TpmSeal(std::unique_ptr<TpmSealStrategy> strategy) : strategy_(std::move(strategy)) {}

TpmSeal::~TpmSeal() = default;

TpmBackend TpmSeal::backend() const { return strategy_->backend(); }

TpmStatus TpmSeal::seal(const SecretBuffer& secret, bool pcr7, uint32_t uid, SealedBlob& out) {
  out = SealedBlob{};
  std::vector<uint8_t> payload;
  const TpmStatus status = strategy_->seal(secret, pcr7, payload);
  if (status != TpmStatus::Ok) {
    return status;
  }
  if (payload.empty()) {
    return TpmStatus::Error;
  }
  out.uid = uid;
  out.pcr7 = pcr7;
  out.backend = strategy_->backend();
  out.payload = std::move(payload);
  return TpmStatus::Ok;
}

std::string TpmSeal::lastErrorDetail() const { return strategy_->lastErrorDetail(); }

TpmStatus TpmSeal::unseal(const SealedBlob& blob, SecretBuffer& out) {
  out.clear();
  if (blob.backend != strategy_->backend() || blob.payload.empty()) {
    // Sealed by another TPM (or the other kind of TPM): only that one can
    // open it, so this is "save the password again", not a broken password.
    return TpmStatus::LoadFailed;
  }
  return strategy_->unseal(blob.payload, blob.pcr7, out);
}

bool tpmPayloadValid(TpmBackend backend, bool pcr7, const std::vector<uint8_t>& payload) {
  switch (backend) {
    case TpmBackend::Tpm20:
      return unmarshalTpm2Payload(payload.data(), payload.size(), pcr7).has_value();
    case TpmBackend::Tpm12:
      return tpm12PayloadValid(payload);
  }
  return false;
}

}  // namespace biopass
