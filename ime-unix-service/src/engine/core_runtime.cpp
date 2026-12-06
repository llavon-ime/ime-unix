#include "core_runtime.hpp"

#include "engine/stderr_logger.hpp"

#include <array>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace ime::unix_service {

detail::RuntimeInferenceProvider detail::parse_inference_provider(std::string_view value) {
    if (value == "auto") return RuntimeInferenceProvider::automatic;
    if (value == "mlx") return RuntimeInferenceProvider::mlx;
    if (value == "llama_cpp") return RuntimeInferenceProvider::llama_cpp;
    throw std::invalid_argument("invalid inference provider: " + std::string(value));
}

llavon::ime::core::InferenceProvider detail::resolve_inference_provider(
    RuntimeInferenceProvider provider) noexcept {
    switch (provider) {
        case RuntimeInferenceProvider::automatic:
            return llavon::ime::core::inference_provider_available(
                       llavon::ime::core::InferenceProvider::mlx)
                ? llavon::ime::core::InferenceProvider::mlx
                : llavon::ime::core::InferenceProvider::llama_cpp;
        case RuntimeInferenceProvider::mlx:
            return llavon::ime::core::InferenceProvider::mlx;
        case RuntimeInferenceProvider::llama_cpp:
            return llavon::ime::core::InferenceProvider::llama_cpp;
    }
    return llavon::ime::core::InferenceProvider::llama_cpp;
}

std::optional<llavon::ime::core::InferenceProvider> detail::fallback_inference_provider(
    RuntimeInferenceProvider configured,
    llavon::ime::core::InferenceProvider failed) noexcept {
    if (configured == RuntimeInferenceProvider::automatic &&
        failed == llavon::ime::core::InferenceProvider::mlx &&
        llavon::ime::core::inference_provider_available(llavon::ime::core::InferenceProvider::llama_cpp)) {
        return llavon::ime::core::InferenceProvider::llama_cpp;
    }
    return std::nullopt;
}

std::filesystem::path detail::resolve_vulkan_pipeline_cache_dir(std::string_view cache_home, std::string_view home) {
    const std::filesystem::path cache_root(cache_home);
    const std::filesystem::path home_root(home);
#ifdef __APPLE__
    // Match the native macOS cache location even when an XDG environment is
    // inherited from a terminal. Vulkan remains optional on this platform.
    (void)cache_root;
    if (home_root.is_absolute()) return home_root / "Library/Caches/llavon-ime/vulkan";
#else
    // XDG directories must be absolute. Never create a cache relative to the
    // frontend's working directory or fall back to a shared temporary path.
    if (cache_root.is_absolute()) return cache_root / "llavon-ime/vulkan";
    if (home_root.is_absolute()) return home_root / ".cache/llavon-ime/vulkan";
#endif
    return {};
}

std::filesystem::path default_vulkan_pipeline_cache_dir() {
    const auto* cache_home = std::getenv("XDG_CACHE_HOME");
    const auto* home = std::getenv("HOME");
    return detail::resolve_vulkan_pipeline_cache_dir(cache_home ? cache_home : "", home ? home : "");
}

llavon::ime::core::CoreConfig RuntimeConfig::to_core_config(std::shared_ptr<llavon::ime::core::Logger> logger) const {
    return {
        .model_path = model_path,
        .tables_dir = tables_dir,
        .vulkan_pipeline_cache_dir = vulkan_pipeline_cache_dir,
        .context_length = context_length,
        .threads = threads,
        .gpu_layers = gpu_layers,
        .inference_provider = detail::resolve_inference_provider(inference_provider),
        .inference_device = {},
        .logger = std::move(logger),
    };
}

namespace {

bool usable_fallback(const RuntimeConfig& config) {
    return !config.fallback_model_path.empty() && config.fallback_model_path != config.model_path &&
           std::filesystem::is_regular_file(config.fallback_model_path);
}

std::shared_ptr<llavon::ime::core::Core> load_core(llavon::ime::core::CoreConfig& core_config,
                                                   detail::RuntimeInferenceProvider configured) {
    try {
        return std::make_shared<llavon::ime::core::Core>(core_config);
    } catch (const llavon::ime::core::ModelVocabularyMismatch&) {
        throw;  // Another backend cannot fix the model file itself.
    } catch (const std::exception& error) {
        const auto fallback = detail::fallback_inference_provider(configured, core_config.inference_provider);
        if (!fallback) throw;
        std::clog << "[SRV] MLX initialization failed (" << error.what()
                  << "); falling back to llama.cpp\n";
        core_config.inference_provider = *fallback;
        return std::make_shared<llavon::ime::core::Core>(core_config);
    }
}

}  // namespace

CoreRuntime::CoreRuntime(RuntimeConfig config) : config_(std::move(config)) {}

void CoreRuntime::validate_configuration() const {
    if (!std::filesystem::is_regular_file(config_.model_path) && !usable_fallback(config_)) {
        throw std::runtime_error("model file not found: " + config_.model_path.string());
    }
    if (!std::filesystem::is_directory(config_.tables_dir)) {
        throw std::runtime_error("tables directory not found: " + config_.tables_dir.string());
    }

    constexpr std::array required_tables{
        "tokenizer-v2.json",
        "bopomofo_char.json",
    };
    for (const auto* relative_path : required_tables) {
        const auto path = config_.tables_dir / relative_path;
        if (!std::filesystem::is_regular_file(path)) {
            throw std::runtime_error("required table file not found: " + path.string());
        }
    }
    if (config_.threads == 0) throw std::runtime_error("threads must be positive");
}

std::unique_ptr<llavon::ime::core::Session> CoreRuntime::create_session() {
    ensure_loaded();
    std::shared_ptr<llavon::ime::core::Core> core;
    {
        std::lock_guard lock(state_mutex_);
        core = core_;
    }
    if (!core) throw std::runtime_error("ime-core is unavailable");
    return core->create_session();
}

bool CoreRuntime::loaded() const noexcept {
    std::lock_guard lock(state_mutex_);
    return core_ != nullptr;
}

void CoreRuntime::ensure_loaded() {
    std::call_once(load_once_, [this]() {
        validate_configuration();
        auto logger = std::make_shared<StderrLogger>();
        auto core_config = config_.to_core_config(logger);
        if (!std::filesystem::is_regular_file(core_config.model_path)) {
            std::clog << "[SRV] model file not found: " << core_config.model_path.string()
                      << "; using the installed model " << config_.fallback_model_path.string() << '\n';
            core_config.model_path = config_.fallback_model_path;
        }
        std::shared_ptr<llavon::ime::core::Core> core;
        try {
            core = load_core(core_config, config_.inference_provider);
        } catch (const llavon::ime::core::ModelVocabularyMismatch& error) {
            if (core_config.model_path == config_.fallback_model_path || !usable_fallback(config_)) throw;
            std::clog << "[SRV] model " << core_config.model_path.string() << " has " << error.model_tokens()
                      << " tokens but the tables expect " << error.tokenizer_tokens()
                      << "; it was built for another base model. Using the installed model "
                      << config_.fallback_model_path.string() << '\n';
            const auto incompatible = core_config.model_path;
            core_config.model_path = config_.fallback_model_path;
            core_config.inference_provider = detail::resolve_inference_provider(config_.inference_provider);
            core = load_core(core_config, config_.inference_provider);
            // Only once the replacement loaded: drop the stale selection.
            if (config_.incompatible_model_replaced) {
                try {
                    config_.incompatible_model_replaced(incompatible);
                } catch (const std::exception& failure) {
                    std::clog << "[SRV] unable to clear the incompatible model selection: " << failure.what() << '\n';
                }
            }
        }
        std::lock_guard lock(state_mutex_);
        core_ = std::move(core);
        logger_ = std::move(logger);
    });
}

}  // namespace ime::unix_service
