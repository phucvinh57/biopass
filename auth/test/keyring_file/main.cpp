// Checks the sealed password file format (keyring/sealed_file.h): a blob
// round-trips, and anything malformed or inconsistent is refused.

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "sealed_file.h"
#include "tpm2_seal.h"

namespace {

int g_failures = 0;

void expect(bool cond, const std::string& what) {
  std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", what.c_str());
  if (!cond) {
    g_failures++;
  }
}

int finish() {
  if (g_failures != 0) {
    std::printf("%d FAILED\n", g_failures);
    return 1;
  }
  std::printf("ALL PASS\n");
  return 0;
}

}  // namespace

// A TPM 2.0 blob, bound or not: the payload is what tpm2_seal.cc writes.
biopass::SealedBlob makeBlob(bool pcr7) {
  biopass::SealedBlob blob;
  blob.uid = 1000;
  blob.pcr7 = pcr7;
  blob.backend = biopass::TpmBackend::Tpm20;
  TPM2B_DIGEST policy{};
  policy.size = 32;
  std::memset(policy.buffer, 0xab, 32);
  TPM2B_PUBLIC pub = biopass::sealedObjectTemplate(pcr7 ? &policy : nullptr);
  pub.publicArea.unique.keyedHash.size = 32;
  std::memset(pub.publicArea.unique.keyedHash.buffer, 0x11, 32);
  TPM2B_PRIVATE priv{};
  priv.size = 100;
  std::memset(priv.buffer, 0x5a, 100);
  blob.payload = biopass::marshalTpm2Payload(pub, pcr7, priv);
  return blob;
}

// A TPM 1.2 blob: the file format does not look inside its payload.
biopass::SealedBlob makeTpm12Blob(bool pcr7) {
  biopass::SealedBlob blob;
  blob.uid = 1001;
  blob.pcr7 = pcr7;
  blob.backend = biopass::TpmBackend::Tpm12;
  blob.payload.assign(100, 0x33);
  return blob;
}

bool parses(const std::vector<uint8_t>& data) {
  return biopass::parseSealed(data.data(), data.size()).has_value();
}

int main() {
  for (const bool pcr7 : {false, true}) {
    const std::string tag = pcr7 ? " (pcr7)" : " (unbound)";
    const biopass::SealedBlob blob = makeBlob(pcr7);
    const std::vector<uint8_t> data = biopass::serializeSealed(blob);
    expect(!data.empty() && data.size() <= biopass::kMaxSealedFileSize, "serializes" + tag);
    const auto back = biopass::parseSealed(data.data(), data.size());
    expect(back.has_value() && back->uid == 1000 && back->pcr7 == pcr7 &&
               back->backend == biopass::TpmBackend::Tpm20 && back->payload == blob.payload,
           "round-trips" + tag);

    if (back) {
      const auto parts =
          biopass::unmarshalTpm2Payload(back->payload.data(), back->payload.size(), pcr7);
      expect(parts.has_value() && parts->second.size == 100 &&
                 parts->first.publicArea.authPolicy.size == (pcr7 ? 32 : 0),
             "payload round-trips" + tag);
    } else {
      expect(false, "payload round-trips" + tag);
    }

    auto mutate = [&](size_t at, uint8_t value) {
      std::vector<uint8_t> copy = data;
      copy[at] = value;
      return copy;
    };
    expect(!parses(mutate(0, 'X')), "bad magic refused" + tag);
    expect(!parses(mutate(4, 2)), "unknown version refused" + tag);
    expect(!parses(mutate(5, data[5] | 0x02)), "unknown flag refused" + tag);
    expect(!parses(mutate(5, data[5] ^ 0x01)), "flag/pcr mismatch refused" + tag);
    expect(!parses(mutate(7, 1)), "reserved bytes refused" + tag);
    expect(!parses(mutate(12, 3)), "unknown backend refused" + tag);
    expect(!parses(mutate(16, 0x40)), "other PCR mask refused" + tag);

    std::vector<uint8_t> truncated(data.begin(), data.end() - 1);
    expect(!parses(truncated), "truncated refused" + tag);
    std::vector<uint8_t> trailing = data;
    trailing.push_back(0);
    expect(!parses(trailing), "trailing byte refused" + tag);
    expect(!parses(std::vector<uint8_t>(data.begin(), data.begin() + 10)),
           "short header refused" + tag);
  }

  // A TPM 1.2 file: the backend decides how to read the payload.
  const biopass::SealedBlob tpm12 = makeTpm12Blob(true);
  const std::vector<uint8_t> tpm12_data = biopass::serializeSealed(tpm12);
  expect(!tpm12_data.empty(), "TPM 1.2 blob serializes");
  const auto tpm12_back = biopass::parseSealed(tpm12_data.data(), tpm12_data.size());
  expect(tpm12_back.has_value() && tpm12_back->backend == biopass::TpmBackend::Tpm12 &&
             tpm12_back->payload == tpm12.payload,
         "TPM 1.2 blob round-trips");

  biopass::SealedBlob too_short = makeTpm12Blob(false);
  too_short.payload.assign(8, 0);
  expect(biopass::serializeSealed(too_short).empty(), "short TPM 1.2 payload not written");
  biopass::SealedBlob too_long = makeTpm12Blob(false);
  too_long.payload.assign(2048, 0);
  expect(biopass::serializeSealed(too_long).empty(), "oversized TPM 1.2 payload not written");

  std::vector<uint8_t> huge(biopass::kMaxSealedFileSize + 1, 0);
  expect(!parses(huge), "over 4 KiB refused");
  expect(!biopass::parseSealed(nullptr, 0).has_value(), "null refused");
  expect(biopass::serializeSealed(biopass::SealedBlob{}).empty(), "empty payload not written");

  // An object the template would not make (e.g. auth value allowed while bound).
  TPM2B_PUBLIC odd = biopass::sealedObjectTemplate(nullptr);
  odd.publicArea.objectAttributes |= TPMA_OBJECT_USERWITHAUTH;
  expect(biopass::marshalTpm2Payload(odd, true, TPM2B_PRIVATE{}).empty(),
         "bound object with userWithAuth not written");
  TPM2B_PUBLIC odd2 = biopass::sealedObjectTemplate(nullptr);
  odd2.publicArea.objectAttributes &= ~TPMA_OBJECT_FIXEDTPM;
  expect(biopass::marshalTpm2Payload(odd2, false, TPM2B_PRIVATE{}).empty(),
         "duplicable object not written");
  return finish();
}
