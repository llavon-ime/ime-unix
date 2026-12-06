#pragma once

#include <array>
#include <filesystem>
#include <string>
#include <string_view>

namespace ime::unix_service {

// The checkpoint personalized models are trained from. It must share the
// vocabulary of the installed inference model and tables.
inline constexpr std::string_view kBaseModelRepository = "tony65535/llavon-ime-v2-250m";
inline constexpr std::array<std::string_view, 3> kBaseModelFiles{
    "config.json", "tokenizer-v7.json", "model.safetensors"};
// Files of the first-generation checkpoint (tony65535/llavon-ime-llama-250m).
// Runs trained from it produce models the current core cannot load.
inline constexpr std::array<std::string_view, 3> kLegacyBaseModelFiles{
    "config.json", "ime_vocab.json", "model.safetensors"};

// True when every current checkpoint file is present.
bool is_current_base_model(const std::filesystem::path& directory);

// Content identity shared with the Windows manager. A revision alone cannot
// distinguish a checkpoint whose remote files were replaced in place.
std::string compute_base_model_fingerprint(const std::filesystem::path& directory);
bool valid_base_model_fingerprint(std::string_view fingerprint) noexcept;

}  // namespace ime::unix_service
