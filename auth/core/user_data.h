#pragma once

#include <memory>
#include <optional>
#include <string>

#include "model_store.h"
#include "user_models.h"
#include "user_store.h"

namespace biopass {

// Everything one helper run uses from the root-owned stores: the user's
// store (config, faces), their model ids, and where model files live.
// Nothing here ever comes from the home directory.
struct UserData {
  // nullptr when the user has no usable store: no config, no faces.
  std::shared_ptr<const UserStore> store;
  StoreRoot root;

  // Opens the user's store and parses its models.yaml. A models.yaml that
  // breaks the rules gives no models at all, built-in ones included.
  static UserData load(const std::string& username, const StoreRoot& root = {});

  // model id -> hash and architecture. nullopt for an unknown id.
  std::optional<ModelInfo> resolveModel(const std::string& model_id) const;

 private:
  std::optional<UserModels> models_ = UserModels{};
};

}  // namespace biopass
