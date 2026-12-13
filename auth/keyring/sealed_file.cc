#include "sealed_file.h"

#include <string.h>

#include "tpm_seal.h"

namespace biopass {

namespace {

constexpr uint8_t kMagic[4] = {'B', 'P', 'K', 'S'};

void putU16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v >> 8);
  p[1] = static_cast<uint8_t>(v);
}

void putU32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v >> 24);
  p[1] = static_cast<uint8_t>(v >> 16);
  p[2] = static_cast<uint8_t>(v >> 8);
  p[3] = static_cast<uint8_t>(v);
}

uint16_t getU16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

uint32_t getU32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

// The PCR bank a bound blob is checked against: TPM 2.0 has SHA-256, TPM 1.2
// only SHA-1.
uint16_t pcrHashAlg(TpmBackend backend) {
  return backend == TpmBackend::Tpm20 ? kPcrHashSha256 : kPcrHashSha1;
}

}  // namespace

std::vector<uint8_t> serializeSealed(const SealedBlob& blob) {
  if (!tpmPayloadValid(blob.backend, blob.pcr7, blob.payload) ||
      kSealedHeaderSize + blob.payload.size() > kMaxSealedFileSize) {
    return {};
  }
  std::vector<uint8_t> out(kSealedHeaderSize + blob.payload.size(), 0);
  uint8_t* p = out.data();
  memcpy(p, kMagic, sizeof(kMagic));
  p[4] = kSealedVersion;
  p[5] = blob.pcr7 ? kSealedFlagPcr7 : 0;
  putU16(p + 6, 0);
  putU32(p + 8, blob.uid);
  p[12] = static_cast<uint8_t>(blob.backend);
  putU16(p + 13, blob.pcr7 ? pcrHashAlg(blob.backend) : 0);
  putU32(p + 15, blob.pcr7 ? kPcr7Mask : 0);

  memcpy(p + kSealedHeaderSize, blob.payload.data(), blob.payload.size());
  return out;
}

std::optional<SealedBlob> parseSealed(const uint8_t* data, size_t size) {
  if (data == nullptr || size <= kSealedHeaderSize || size > kMaxSealedFileSize) {
    return std::nullopt;
  }
  if (memcmp(data, kMagic, sizeof(kMagic)) != 0 || data[4] != kSealedVersion) {
    return std::nullopt;
  }
  const uint8_t flags = data[5];
  if ((flags & ~kSealedFlagPcr7) != 0 || getU16(data + 6) != 0) {
    return std::nullopt;
  }

  SealedBlob blob;
  blob.pcr7 = (flags & kSealedFlagPcr7) != 0;
  blob.uid = getU32(data + 8);
  switch (data[12]) {
    case static_cast<uint8_t>(TpmBackend::Tpm20):
      blob.backend = TpmBackend::Tpm20;
      break;
    case static_cast<uint8_t>(TpmBackend::Tpm12):
      blob.backend = TpmBackend::Tpm12;
      break;
    default:
      return std::nullopt;
  }
  const uint16_t pcr_alg = getU16(data + 13);
  const uint32_t pcr_mask = getU32(data + 15);
  if (blob.pcr7 ? (pcr_alg != pcrHashAlg(blob.backend) || pcr_mask != kPcr7Mask)
                : (pcr_alg != 0 || pcr_mask != 0)) {
    return std::nullopt;
  }

  blob.payload.assign(data + kSealedHeaderSize, data + size);
  if (!tpmPayloadValid(blob.backend, blob.pcr7, blob.payload)) {
    return std::nullopt;
  }
  return blob;
}

}  // namespace biopass
