#include "raw_key_harness.hpp"

#include "ipc/unix_socket.hpp"
#include "protocol/protocol.hpp"

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <unistd.h>
#include <variant>
#include <vector>

using namespace llavon::ime;
using namespace llavon::ime::rawkey;

namespace {

protocol::ByteVector receive_frame(const UnixSocketConnection& connection) {
    auto header = connection.recv_exact(4);
    std::uint32_t length = 0;
    std::memcpy(&length, header.data(), sizeof(length));
    auto payload = connection.recv_exact(length);
    header.insert(header.end(), payload.begin(), payload.end());
    return header;
}

// Answers every prediction with the same ranking: the model prefers 她.
class PronounService {
public:
    PronounService() {
        static std::size_t serial = 0;
        socket = std::filesystem::temp_directory_path() /
                 ("llavon-ime-rawkey-pronoun-" + std::to_string(::getpid()) + "-" + std::to_string(++serial) + ".sock");
        std::filesystem::remove(socket);
        server_.bind_listen(socket);
        worker_ = std::thread([this] { serve(); });
    }
    ~PronounService() {
        if (!connected.load()) {
            try { (void)UnixSocketClient{}.connect(socket); } catch (...) {}
        }
        if (worker_.joinable()) worker_.join();
        std::error_code error;
        std::filesystem::remove(socket, error);
    }
    std::filesystem::path socket;
    std::atomic<bool> connected{false};
    std::atomic<std::size_t> predictions{0};

private:
    void serve() {
        try {
            auto connection = server_.accept_one();
            connected = true;
            protocol::ServiceEpoch epoch{};
            epoch[0] = 0x61;
            protocol::SessionId session{};
            session[0] = 0x2a;
            for (;;) {
                const auto message = protocol::decode(receive_frame(connection));
                if (std::holds_alternative<protocol::StatusRequest>(message)) {
                    connection.send_all(protocol::encode(protocol::Message{
                        protocol::StatusResponse{epoch, false, false, 0, 8, std::nullopt}}));
                } else if (std::holds_alternative<protocol::OpenSessionRequest>(message)) {
                    connection.send_all(protocol::encode(protocol::Message{protocol::OpenSessionResponse{session, epoch}}));
                } else if (const auto* predict = std::get_if<protocol::PredictRequest>(&message)) {
                    std::vector<std::vector<char32_t>> candidates(predict->padding.size(),
                                                                  {U'她', U'他', U'它', U'牠', U'塌'});
                    connection.send_all(protocol::encode(protocol::Message{protocol::Prediction{
                        session, predict->request_id, predict->buffer_revision, std::move(candidates)}}));
                    ++predictions;
                } else if (const auto* close = std::get_if<protocol::CloseSessionRequest>(&message)) {
                    connection.send_all(protocol::encode(protocol::Message{protocol::CloseSessionResponse{close->session_id}}));
                } else {
                    return;
                }
            }
        } catch (...) {
            // The harness closed the connection.
        }
    }

    UnixSocketServer server_;
    std::thread worker_;
};

std::vector<char32_t> candidates_after(Harness& harness, PronounService& service) {
    std::vector<char32_t> result;
    (void)harness.pump_until([&] {
        auto* session = harness.session();
        if (session == nullptr || service.predictions.load() == 0) return false;
        const auto* candidates = session->buffer.segment_candidates(0);
        if (candidates == nullptr || candidates->empty()) return false;
        result = *candidates;
        return !session->prediction.pending;
    }, std::chrono::seconds(10));
    return result;
}

}  // namespace

// 關閉 她 / 它 / 牠 matches the Windows option: off keeps the model ranking;
// on puts the best other candidate first and keeps every other relative rank.
RAWKEY_SUITE("pronoun variant preference", pronoun_variant_preference) {
    {
        PronounService service;
        HarnessOptions options;
        options.socket_path = service.socket.string();
        Harness harness(options);
        harness.set_config("SmartEnglish", "False");
        harness.type("w8 ");
        const auto candidates = candidates_after(harness, service);
        RAWKEY_ASSERT(candidates.size() >= 5);
        RAWKEY_ASSERT(candidates.size() >= 5 && candidates[0] == U'她' && candidates[1] == U'他');
        RAWKEY_ASSERT(harness.preedit() == "她");
        harness.detach();
    }
    {
        PronounService service;
        HarnessOptions options;
        options.socket_path = service.socket.string();
        Harness harness(options);
        harness.set_configs({{"SmartEnglish", "False"}, {"PreferNonPronounVariants", "True"}});
        harness.type("w8 ");
        const auto candidates = candidates_after(harness, service);
        RAWKEY_ASSERT(candidates.size() >= 5);
        RAWKEY_ASSERT(candidates.size() >= 5 && candidates[0] == U'他' && candidates[1] == U'她' &&
                      candidates[2] == U'它' && candidates[3] == U'牠' && candidates[4] == U'塌');
        RAWKEY_ASSERT(harness.preedit() == "他");
        harness.key("Return");
        RAWKEY_ASSERT(harness.last_commit() == "他");
        harness.detach();
    }
}
