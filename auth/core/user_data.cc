#include "user_data.h"

#include <spdlog/spdlog.h>

namespace biopass {

UserData UserData::load(const std::string& username, const StoreRoot& root) {
  UserData data;
  data.root = root;
  std::optional<UserStore> store = UserStore::open(username, root);
  if (!store) {
    return data;
  }
  if (const auto text = store->readFile("models.yaml", kMaxModelsYamlBytes)) {
    data.models_ = UserModels::parse(*text);
    if (!data.models_) {
      spdlog::error("Biopass: models.yaml is not valid, no model can be used");
    }
  }
  data.store = std::make_shared<const UserStore>(std::move(*store));
  return data;
}

std::optional<ModelInfo> UserData::resolveModel(const std::string& model_id) const {
  if (!models_ || model_id.empty()) {
    return std::nullopt;
  }
  return models_->resolve(model_id);
}

}  // namespace biopass
