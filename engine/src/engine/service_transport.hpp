#pragma once

#include "protocol/protocol.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <deque>
#include <string>
#include <thread>

namespace llavon::ime {

struct Config;

struct ServiceTransportOptions {
    std::filesystem::path socket_path;
    std::filesystem::path service_path;
    std::filesystem::path model_path;
    // Loaded instead of model_path when that file is missing or was built for
    // another vocabulary, e.g. a personalized model of an older base model.
    std::filesystem::path fallback_model_path;
    std::filesystem::path tables_dir;
    std::string inference_provider = "auto";
    // 0: the service uses the model's training length (not a user setting).
    std::uint32_t context_length = 0;
    std::uint32_t threads = 8;
    int gpu_layers = -2;
    std::size_t max_sessions = 8;
    std::size_t max_idle_sessions = 4;
    std::size_t max_concurrent_predictions = 2;
    std::uint32_t idle_timeout_seconds = 1800;
    bool auto_start = true;
    std::chrono::milliseconds connect_timeout{1000};
    std::chrono::milliseconds spawn_wait_timeout{5000};
    std::chrono::milliseconds spawn_backoff{10000};
    std::chrono::milliseconds handshake_timeout{5000};
    std::chrono::milliseconds request_timeout{30000};
    // The first prediction after connecting may load a model and prepare GPU pipelines.
    std::chrono::milliseconds cold_prediction_timeout{120000};
    std::size_t max_pending_requests = 128;
};

struct InferenceStatusSnapshot {
    bool connected = false;
    bool model_loaded = false;
    bool runtime_queried = false;
    std::string configured_provider = "auto";
    std::string configured_device = "gpu";
    std::string active_provider;
    std::string active_backend;
    std::string active_device;
    bool gpu_offload = false;
    bool gpu_fallback = false;
    std::string fallback_reason;
    std::string last_error;
};

// Keep frontend runtime policy in one place. Platform paths and explicit model
// overrides are supplied by the host, not inferred from its UI toolkit.
ServiceTransportOptions service_options_from_config(const Config& config, ServiceTransportOptions options = {},
                                                   bool preserve_model_path = false);
bool same_service_runtime(const ServiceTransportOptions& left, const ServiceTransportOptions& right);

class ServiceTransport final {
public:
    using Callback = std::function<void(protocol::Message)>;

    explicit ServiceTransport(ServiceTransportOptions options = {});
    ~ServiceTransport();

    ServiceTransport(const ServiceTransport&) = delete;
    ServiceTransport& operator=(const ServiceTransport&) = delete;

    void open_session(Callback callback);
    // Applied to predictions requested from now on; no service restart.
    void set_pronoun_variant_preference(bool enabled) { prefer_non_pronoun_variants_.store(enabled); }
    void predict(const protocol::SessionId& session_id, std::uint64_t request_id, std::uint64_t buffer_revision,
                 std::u16string context, std::vector<protocol::PaddingEntry> padding, Callback callback);
    void close_session(const protocol::SessionId& session_id, Callback callback);
    void status(std::optional<protocol::SessionId> session_id, Callback callback);
    void runtime_info(Callback callback);
    void shutdown(Callback callback);
    void record_commit(protocol::RecordCommitRequest request);
    // Tells the service that the user immediately corrected the commit with
    // Backspace, so the staged record is dropped instead of written.
    void discard_commit(protocol::SessionId event_id);

    void stop();
    // Restarts the transport against a new service configuration without
    // touching the rest of the engine (accessibility backends, sessions).
    void reconfigure(ServiceTransportOptions options);
    bool connected() const noexcept;
    std::optional<protocol::ServiceEpoch> service_epoch() const;
    InferenceStatusSnapshot inference_status() const;
    const ServiceTransportOptions& options() const noexcept;

    static std::filesystem::path default_socket_path();
    static std::filesystem::path default_service_path();

private:
    std::atomic<bool> prefer_non_pronoun_variants_{false};
    enum class RequestKind : std::uint8_t { Open, Predict, Close, Status, RuntimeInfo, Shutdown, RecordCommit, DiscardCommit };
    struct Pending {
        RequestKind kind;
        protocol::Message message;
        Callback callback;
    };

    void enqueue(RequestKind kind, protocol::Message message, Callback callback);
    void run(std::stop_token stop);
    bool ensure_connected();
    void disconnect() noexcept;
    void shutdown_service() noexcept;
    void fail(Pending pending, protocol::ErrorCode code, std::string message);
    static bool matches(RequestKind kind, const protocol::Message& request, const protocol::Message& response);
    static protocol::Error correlation_error(const protocol::Message& request, protocol::ErrorCode code, std::string message);
    void observe_response(const protocol::Message& response);

    ServiceTransportOptions options_;
    mutable std::mutex mutex_;
    std::condition_variable_any condition_;
    std::deque<Pending> queue_;
    std::optional<protocol::ServiceEpoch> epoch_;
    bool stopping_ = false;
    bool connected_ = false;
    bool cold_prediction_ = true;
    int socket_fd_ = -1;
    InferenceStatusSnapshot inference_status_;
    std::chrono::steady_clock::time_point spawn_backoff_until_{};
    std::jthread worker_;
};

}  // namespace llavon::ime
