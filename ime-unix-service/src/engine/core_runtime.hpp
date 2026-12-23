#pragma once

#include <ime-core/core.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace ime::unix_service {

class StderrLogger;

namespace detail {

std::filesystem::path resolve_vulkan_pipeline_cache_dir(std::string_view cache_home, std::string_view home);

enum class RuntimeInferenceProvider : std::uint8_t {
    automatic,
    mlx,
    llama_cpp,
};

RuntimeInferenceProvider parse_inference_provider(std::string_view value);
std::string_view inference_provider_name(RuntimeInferenceProvider provider) noexcept;
std::string_view core_provider_name(llavon::ime::core::InferenceProvider provider) noexcept;
std::string_view core_backend_name(llavon::ime::core::InferenceBackend backend) noexcept;
llavon::ime::core::InferenceProvider resolve_inference_provider(RuntimeInferenceProvider provider) noexcept;
std::optional<llavon::ime::core::InferenceProvider> fallback_inference_provider(
    RuntimeInferenceProvider configured,
    llavon::ime::core::InferenceProvider failed) noexcept;

}  // namespace detail

std::filesystem::path default_vulkan_pipeline_cache_dir();

struct RuntimeConfig {
    std::filesystem::path model_path;
    // The model installed with the input method. Used instead of model_path when
    // that file is missing or was built for another vocabulary (for example a
    // personalized model trained from an older base model).
    std::filesystem::path fallback_model_path;
    // Called after a model built for another vocabulary was replaced by the
    // fallback, so the selection can be dropped like on Windows.
    std::function<void(const std::filesystem::path&)> incompatible_model_replaced;
    std::filesystem::path tables_dir;
    std::filesystem::path vulkan_pipeline_cache_dir = default_vulkan_pipeline_cache_dir();
    detail::RuntimeInferenceProvider inference_provider = detail::RuntimeInferenceProvider::automatic;
    // 0 = the model's training length, like the Windows service.
    std::uint32_t context_length = 0;
    std::uint32_t threads = 8;
    int gpu_layers = -2;

    llavon::ime::core::CoreConfig to_core_config(std::shared_ptr<llavon::ime::core::Logger> logger = {}) const;
};

struct RuntimeSnapshot {
    bool model_loaded = false;
    std::string configured_provider;
    std::string active_provider;
    std::string active_backend;
    std::string active_device;
    bool gpu_offload = false;
    bool gpu_fallback = false;
    std::string fallback_reason;
    std::string last_error;
};

class CoreRuntime final {
public:
    explicit CoreRuntime(RuntimeConfig config);

    CoreRuntime(const CoreRuntime&) = delete;
    CoreRuntime& operator=(const CoreRuntime&) = delete;

    void validate_configuration() const;
    std::unique_ptr<llavon::ime::core::Session> create_session();
    bool loaded() const noexcept;
    RuntimeSnapshot runtime_snapshot() const;

private:
    void ensure_loaded();

    RuntimeConfig config_;
    std::once_flag load_once_;
    mutable std::mutex state_mutex_;
    std::shared_ptr<llavon::ime::core::Core> core_;
    std::shared_ptr<StderrLogger> logger_;
    RuntimeSnapshot snapshot_;
};

}  // namespace ime::unix_service
