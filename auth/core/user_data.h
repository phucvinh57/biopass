#pragma once

#include <memory>
#include <optional>
#include <string>

#include "model_store.h"
#include "user_models.h"
#include "user_store.h"

namespace biopass {

struct UserData {
  std::shared_ptr<const UserStore> store;
  StoreRoot root;

  // A models.yaml that breaks the rules gives no models, built-in ones too.
  static UserData load(const std::string& username, const StoreRoot& root = {});

  std::optional<ModelInfo> resolveModel(const std::string& model_id) const;

 private:
  std::optional<UserModels> models_ = UserModels{};
};

}  // namespace biopass
