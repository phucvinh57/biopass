#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace biopass {

// Which TPM made a sealed blob. The value is stored in the file, so never
// renumber it.
enum class TpmBackend : uint8_t {
  Tpm20 = 1,
  Tpm12 = 2,
};

// On-disk format of /var/lib/biopass/keyring/<uid>.sealed, version 1. All
// integers big-endian; nothing may follow the last field.
//
//   0  4  magic "BPKS"
//   4  1  version (1)
//   5  1  flags: bit 0 = bound to PCR 7; other bits must be 0
//   6  2  reserved, 0
//   8  4  uid the password was saved for
//  12  1  backend that sealed it (1 = TPM 2.0 ECC P-256 SRK, 2 = TPM 1.2)
//  13  2  PCR bank hash alg when bound, else 0: 11 = SHA-256 (TPM 2.0),
//         4 = SHA-1 (TPM 1.2)
//  15  4  PCR mask (0x80 = PCR 7) when bound, else 0
//  19  N  payload: whatever the backend needs to unseal, in its own encoding
//         (see tpm2_seal.h and tpm12_seal.h)
inline constexpr size_t kSealedHeaderSize = 19;
inline constexpr size_t kMaxSealedFileSize = 4096;
inline constexpr uint8_t kSealedVersion = 1;
inline constexpr uint8_t kSealedFlagPcr7 = 0x01;
inline constexpr uint16_t kPcrHashSha1 = 0x0004;
inline constexpr uint16_t kPcrHashSha256 = 0x000B;
inline constexpr uint32_t kPcr7Mask = 0x80;

struct SealedBlob {
  uint32_t uid = 0;
  bool pcr7 = false;
  TpmBackend backend = TpmBackend::Tpm20;
  std::vector<uint8_t> payload;
};

// Empty on failure: no payload, an unknown backend, or a payload the backend
// would not have written for that PCR binding.
std::vector<uint8_t> serializeSealed(const SealedBlob& blob);

// nullopt for anything that isn't a well-formed version 1 file.
std::optional<SealedBlob> parseSealed(const uint8_t* data, size_t size);

}  // namespace biopass
