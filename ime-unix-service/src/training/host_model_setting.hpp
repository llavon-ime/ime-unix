#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace ime::unix_service {

// The input method's own settings file: the Fcitx5 addon configuration on
// Linux, the app's JSON settings on macOS. Its ModelPath selects the model;
// empty means the model installed with the input method.
std::filesystem::path host_settings_file();
std::string configured_model_path();
// Writes (or with nullopt removes) ModelPath. `notify` asks the input method
// to reload its settings.
void write_configured_model_path(const std::optional<std::string>& path, bool notify);
// Removes ModelPath when it still names `model`, which could not be loaded
// because it was built for another base model. Returns whether it was removed.
bool forget_configured_model_path(const std::filesystem::path& model);

}  // namespace ime::unix_service
