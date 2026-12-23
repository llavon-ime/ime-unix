#include "host/engine.hpp"
#include "input/mixed_lexicon.hpp"

#include <algorithm>
#include <random>
#include <utility>
#include <vector>

#include "context/memory_context.hpp"
#include "context/sample_adoption.hpp"
#include "debug/context_log.hpp"
#include "engine/pending_model_preview.hpp"
#include "host/render_state.hpp"
#include "input/input_processor.hpp"
#include "input/keypad.hpp"
#include "input/mixed_input_decoder.hpp"
#include "text/utf.hpp"
#include "util/env.hpp"

namespace llavon::ime {

bool Engine::has_pending_composition() const {
    for (const auto& [id, session] : sessions_) {
        (void)id;
        if (!session->empty()) return true;
    }
    return false;
}

namespace {

// How much recently committed text the memory probe may use to locate the
// caret. Long enough to be unique, short enough to survive scrolling.
constexpr std::size_t kMemoryCommitHistoryUnits = 32;

// Messages that have left the field (a chat client clears it on send) keep
// feeding the model. On posts newer than the model, accuracy rises with up to
// about 200 units of earlier messages and then levels off.
constexpr std::size_t kSentHistoryUnits = 200;
// ime-core keeps a sliding window of at most 320 tokens and cuts it back to
// about 128 when it overflows. History plus the field stays below that, so the
// injected messages are not cut away again on the next prediction.
constexpr std::size_t kInjectedContextUnits = 300;

// True when the client itself gives the caret context, so the memory probe has
// nothing to add and must not write anything.
bool client_reports_text(Host& host, ContextId context) {
    const auto surrounding = host.surrounding_text(context);
    return surrounding.valid && surrounding.cursor > 0;
}

// The probe searches for the text the client is displaying at the caret.
// Earlier segments of the composition can be drawn in the same buffer, so
// search only the segment being typed: its raw reading while incomplete or
// its rendered candidate once visible. They are removed from the context
// after the memory location has been confirmed.
std::u16string probe_anchor(const InputSession& session) {
    if (!session.pending_token.empty()) {
        auto text = InputProcessor::pending_rendered_text(session);
        session.apply_output_width(text);
        return text;
    }
    const auto& segments = session.buffer.segments();
    for (auto it = segments.rbegin(); it != segments.rend(); ++it) {
        if (it->empty()) continue;
        auto text = it->complete() && it->visible_candidate() ? it->rendered_text() : it->reading();
        session.apply_output_width(text);
        return text;
    }
    return {};
}

std::u16string probe_preedit_prefix(const InputSession& session) {
    if (!session.pending_token.empty()) {
        auto prefix = session.buffer.rendered_composition();
        session.apply_output_width(prefix);
        return prefix;
    }
    const auto& segments = session.buffer.segments();
    const auto last = std::ranges::find_if(segments.rbegin(), segments.rend(),
                                           [](const auto& segment) { return !segment.empty(); });
    if (last == segments.rend()) return {};
    std::u16string prefix;
    for (auto it = segments.begin(); it != last.base() - 1; ++it) {
        prefix += it->rendered_text();
    }
    session.apply_output_width(prefix);
    return prefix;
}

// True when the composition on screen is only rendered candidates: there is
// no raw reading to look for. Searching for the rendered characters would
// match copies of the same sentence elsewhere in memory, so discovery waits
// for the next reading; a location that is already confirmed can still be
// tracked with them.
bool probe_anchor_is_rendered_only(const InputSession& session) {
    if (!session.pending_token.empty()) return false;
    const auto& segments = session.buffer.segments();
    for (auto it = segments.rbegin(); it != segments.rend(); ++it) {
        if (it->empty()) continue;
        return it->complete() && it->visible_candidate();
    }
    return false;
}

// The memory probe helper is resolved like the installed service: an
// environment override first, then the path compiled in from CMake.
std::filesystem::path memory_helper_path() {
    if (const char* override = env_with_legacy("LLAVON_IME_MEMSCAN_PATH", "IME_FCITX5_MEMSCAN_PATH");
        override != nullptr && override[0] != '\0') {
        return override;
    }
#ifdef LLAVON_IME_INSTALLED_MEMSCAN_PATH
    return LLAVON_IME_INSTALLED_MEMSCAN_PATH;
#else
    return {};
#endif
}

}  // namespace

Engine::Engine(EngineOptions options, Host& host)
    : options_(std::move(options)),
      host_(host),
      fallback_(options_.table_path),
      decoder_([this](std::u16string_view reading) { return fallback_.lookup(reading); },
               [this](std::u16string_view word) { return fallback_.latin_frequency(word); },
               [](std::u16string_view word, bool prefix) { return MixedLexicon::instance().english_score(word, prefix); },
               [](std::u16string_view history, char32_t ch) { return MixedLexicon::instance().chinese_score(history, ch); }),
      phrase_overrides_(options_.phrase_overrides_path),
      processor_(fallback_, decoder_, phrase_overrides_),
      transport_(options_.transport),
      config_(options_.config),
      on_training_commit_(options_.on_training_commit),
      on_training_discard_(options_.on_training_discard),
      correction_window_(options_.commit_correction_window),
      sent_message_window_(options_.sent_message_context_window) {
    processor_.set_state_observer([this](InputStateKind previous, InputStateKind next) {
        if (previous == InputStateKind::Empty && next == InputStateKind::Inputting) {
            // Samples published from here on may contain this composition's
            // preedit; earlier ones cannot.
            if (accessibility_context_) {
                accessibility_composition_base_ = accessibility_context_->sequence();
            }
        } else if (next == InputStateKind::Empty) {
            accessibility_composition_base_ = 0;
            // A completed/cancelled preedit no longer identifies the same
            // client memory. In-flight scans must not publish it afterwards.
            // The document itself did not move backwards, so the published
            // context may still be extended.
            if (memory_context_) memory_context_->invalidate(true);
        }
    });
    apply_context_sources();
    transport_.set_pronoun_variant_preference(config_.prefer_non_pronoun_variants);
    // Hosts like the native macOS app have no explicit init hook; load the
    // phrase overrides here so every host sees the same settings file.
    (void)phrase_overrides_.load();
    // The tokenizer table is large; read it once here instead of on a keystroke.
    (void)model_readings();
}

std::filesystem::path Engine::tables_dir() const {
    return options_.transport.tables_dir.empty() ? options_.table_path.parent_path() : options_.transport.tables_dir;
}

const ModelReadings& Engine::model_readings() {
    const auto table = tables_dir() / "tokenizer-v2.json";
    if (!model_readings_loaded_ || table != model_readings_table_) {
        model_readings_ = load_model_readings(table);
        model_readings_table_ = table;
        model_readings_loaded_ = true;
    }
    return model_readings_;
}

Engine::~Engine() {
    alive_.reset();
    pending_models_.clear();
    // Transport callbacks hold a weak lifetime token; drain them while the
    // engine is still alive.
    transport_.stop();
}

void Engine::attach(ContextId context) {
    (void)find_or_create(context);
}

void Engine::detach(ContextId context) {
    const auto it = sessions_.find(context);
    if (it == sessions_.end()) return;
    if (memory_probe_context_ == context) memory_commit_history_.clear();
    if (memory_probe_context_ == context && memory_context_) memory_context_->invalidate();
    close_prediction_session(*it->second);
    pending_models_.erase(context);
    sessions_.erase(it);
    context_lifetimes_.erase(context);
    if (recent_commit_ && recent_commit_->context == context) recent_commit_.reset();
    sent_history_.erase(context);
    if (memory_probe_context_ == context) memory_probe_context_ = 0;
}

bool Engine::has_context(ContextId context) const {
    return sessions_.find(context) != sessions_.end();
}

bool Engine::handle_language_switch_key(ContextId context, const InputKey& key) {
    if (!config_.shift_toggles_language) return false;
    if (!key.is_plain_shift_key() || host_.is_sensitive(context)) {
        if (auto* session = find(context)) session->pending_shift_tap = 0;
        return false;
    }

    auto& session = find_or_create(context);
    if (!key.release) {
        // Pressing both Shift keys counts as a chord, just like Shift+letter.
        if (session.pending_shift_tap == 0) {
            session.pending_shift_tap = key.sym;
            session.shift_pressed_at = std::chrono::steady_clock::now();
        } else if (session.pending_shift_tap != key.sym) {
            session.pending_shift_tap = 0;
        }
    } else if (std::exchange(session.pending_shift_tap, 0) == key.sym) {
        const auto timeout = host_.modifier_only_key_timeout();
        if (timeout.count() >= 0 && std::chrono::steady_clock::now() - session.shift_pressed_at > timeout) {
            return true;
        }
        session.english_mode = !session.english_mode;
        // Keep visible text as when leaving a field. Discard an unfinished
        // reading and leave the separate width setting alone.
        reset(context, InputResetReason::LanguageSwitch, false);
    }
    return true;
}

bool Engine::key_event(ContextId context, const InputKey& key) {
    if (handle_language_switch_key(context, key) || key.release) return false;
    auto& session = find_or_create(context);
    if (session.english_mode && host_.is_sensitive(context)) return false;
    // An immediate Backspace withdraws the commit the user is correcting; any
    // other key means the correction window is over.
    if (key.sym == keysym::BackSpace) withdraw_recent_commit(context);
    else recent_commit_.reset();
    const auto normalized_key = normalize_key(key);
    const bool shift_space = normalized_key.is_shift_space();
    const bool width_toggle = config_.shift_space_toggles_width && normalized_key.is_plain_shift_space();
    const bool submit = !session.symbol_menu.active() &&
        ((is_return_keysym(static_cast<std::uint32_t>(normalized_key.sym)) && !normalized_key.has_shortcut_modifier() &&
          !session.choosing_candidate() && !session.buffer.marked_range()) ||
         (shift_space && !config_.shift_space_toggles_width));
    if (session.deferred_commit && submit) return true;
    if (!width_toggle) session.deferred_commit.reset();
    if (config_.smart_english && !session.english_mode) resync_context(context, session);
    if (submit && !InputProcessor::composition_empty(session) &&
        (session.prediction.pending || !pending_model_idle(context))) {
        session.deferred_commit = key;
        return true;
    }
    const auto effect = processor_.process(key, session, config_);
    apply_effect(context, session, effect);
    if (!effect.handled) {
        // The application receives this key, so the caret may have moved away
        // from the text the memory probe would locate; a paste or undo may
        // also have changed the context, so probe again.
        memory_commit_history_.clear();
        if (memory_context_) memory_context_->invalidate();
        if (should_probe_memory(context, session)) {
            memory_context_->refresh();
        }
    }
    return effect.handled;
}

void Engine::select_candidate(ContextId context, int index) {
    auto* session = find(context);
    if (session == nullptr) return;
    session->deferred_commit.reset();
    apply_effect(context, *session, processor_.select_candidate(*session, config_, index));
}

void Engine::turn_candidate_page(ContextId context, int delta) {
    auto* session = find(context);
    if (session == nullptr) return;
    apply_effect(context, *session, processor_.turn_candidate_page(*session, config_, delta));
}

void Engine::select_symbol(ContextId context, int index, std::uint64_t epoch) {
    auto* session = find(context);
    if (session == nullptr) return;
    session->deferred_commit.reset();
    apply_effect(context, *session, processor_.select_symbol(*session, config_, index, epoch));
}

void Engine::activate(ContextId context) {
    memory_commit_history_.clear();
    if (memory_context_) memory_context_->invalidate();
    memory_probe_context_ = context;
    if (accessibility_context_) {
        accessibility_context_->set_active(true);
        accessibility_base_sequence_ = accessibility_context_->sequence();
        accessibility_context_->refresh();
    }
    if (memory_context_) {
        memory_context_->set_active(true);
        memory_base_sequence_ = memory_context_->sequence();
        // Reset the client's soft-dirty baseline now, while nothing is being
        // typed, so the first composition is found by a changed-pages scan
        // instead of waiting for a full one.
        memory_context_->prime();
    }
    host_.update_ui(context);
}

void Engine::deactivate(ContextId context, bool client_committed) {
    if (memory_probe_context_ == context) memory_commit_history_.clear();
    if (memory_context_) memory_context_->invalidate();
    if (memory_probe_context_ == context) memory_probe_context_ = 0;
    if (accessibility_context_) {
        accessibility_context_->set_active(false);
        accessibility_base_sequence_ = accessibility_context_->sequence();
    }
    if (memory_context_) {
        memory_context_->set_active(false);
        memory_base_sequence_ = memory_context_->sequence();
    }
    reset(context, client_committed ? InputResetReason::ClientCommitted : InputResetReason::Deactivate, true);
}

void Engine::reset(ContextId context, InputResetReason reason, bool clear_context) {
    auto* session = find(context);
    if (session == nullptr) return;
    session->deferred_commit.reset();
    session->pending_shift_tap = 0;
    pending_models_.erase(context);
    if (memory_context_) memory_context_->invalidate();
    if (recent_commit_ && recent_commit_->context == context) recent_commit_.reset();
    if (reason == InputResetReason::FocusOut) {
        if (memory_probe_context_ == context) {
            memory_commit_history_.clear();
            memory_probe_context_ = 0;
        }
        if (accessibility_context_) {
            accessibility_context_->set_active(false);
            accessibility_base_sequence_ = accessibility_context_->sequence();
        }
        if (memory_context_) {
            memory_context_->set_active(false);
            memory_base_sequence_ = memory_context_->sequence();
        }
    }
    const auto effect = processor_.reset(*session, config_, reason, clear_context);
    apply_effect(context, *session, effect);
}

RenderState Engine::render_state(ContextId context) {
    auto* session = find(context);
    if (session == nullptr) return {};
    processor_.sync_state(*session, config_);
    return build_render_state(*session, config_, decoder_);
}

void Engine::set_config(Config config, bool settle_sessions) {
    for (auto& [context, session] : sessions_) {
        session->deferred_commit.reset();
        if (!config.shift_space_toggles_width) session->full_width = false;
        if (!config.shift_toggles_language) {
            session->english_mode = false;
            session->pending_shift_tap = 0;
        }
    }
    config_ = std::move(config);
    transport_.set_pronoun_variant_preference(config_.prefer_non_pronoun_variants);
    pending_models_.clear();
    apply_context_sources();
    if (!settle_sessions) return;
    for (auto& [context, session] : sessions_) {
        processor_.prepare_for_config_change(*session);
        close_prediction_session(*session);
    }
}

void Engine::set_transport_options(ServiceTransportOptions options) {
    pending_models_.clear();
    options_.transport = options;
    transport_.reconfigure(std::move(options));
    // The previous service process staged its commits; it cannot withdraw them.
    recent_commit_.reset();
    // Prediction sessions belonged to the service process that just went away.
    // Late responses are ignored and each context opens a fresh session on
    // the next prediction.
    for (auto& [context, session] : sessions_) {
        session->deferred_commit.reset();
        session->prediction.invalidate();
        session->prediction.session_id = {};
    }
}

void Engine::reload_phrase_overrides() {
    (void)phrase_overrides_.load();
}

void Engine::restart_prediction_service(bool preserve_model_path) {
    set_transport_options(service_options_from_config(config_, options_.transport, preserve_model_path));
}

void Engine::clear_context_text(ContextId context) {
    pending_models_.erase(context);
    auto* session = find(context);
    if (session != nullptr) {
        session->deferred_commit.reset();
        session->context_text.clear();
        session->context_source = ContextSource::None;
    }
    if (memory_probe_context_ == context && memory_context_) memory_context_->invalidate();
}

std::u16string Engine::context_text(ContextId context) const {
    const auto it = sessions_.find(context);
    return it == sessions_.end() ? std::u16string{} : it->second->context_text;
}

AccessibilityContextState Engine::accessibility_state() const {
    if (accessibility_context_ == nullptr) return AccessibilityContextState{};
    return accessibility_context_->availability();
}

AccessibilityContextState Engine::memory_context_state() const {
    if (memory_context_ == nullptr) return AccessibilityContextState{};
    return memory_context_->availability();
}

std::size_t Engine::memory_probe_count() const {
    return memory_context_ ? memory_context_->probe_count() : 0;
}

InferenceStatusSnapshot Engine::inference_status() const {
    return transport_.inference_status();
}

void Engine::refresh_inference_status() {
    if (!transport_.connected()) return;
    bool expected = false;
    if (!runtime_info_in_flight_.compare_exchange_strong(expected, true)) return;
    const std::weak_ptr<bool> alive = alive_;
    transport_.runtime_info([this, alive](protocol::Message) {
        if (!alive.expired()) runtime_info_in_flight_.store(false);
    });
}

InputSession* Engine::find(ContextId context) {
    const auto it = sessions_.find(context);
    return it == sessions_.end() ? nullptr : it->second.get();
}

InputSession& Engine::find_or_create(ContextId context) {
    auto it = sessions_.find(context);
    if (it == sessions_.end()) {
        it = sessions_.emplace(context, std::make_unique<InputSession>()).first;
        context_lifetimes_.emplace(context, std::make_shared<bool>(true));
        std::random_device random;
        for (auto& byte : it->second->training_source_id) byte = static_cast<std::uint8_t>(random());
    }
    return *it->second;
}

void Engine::apply_effect(ContextId context, InputSession& session, const InputEffect& effect) {
    if (!effect.commit.empty()) {
        // Capture the context before the host inserts the committed text.
        // The prediction path already strips client preedit when sampling it.
        const auto training_context = session.context_text;
        const auto accessibility_sequence = accessibility_context_ ? accessibility_context_->sequence() : 0;
        // The engine hands every qualifying commit to the transport; the
        // service only stores them once the personalization manager has set a
        // password and enabled encrypted collection.
        const bool allow_training = effect.training_sample && !host_.is_sensitive(context);
        if (!effect.committed_by_client) host_.commit(context, effect.commit);
        if (!host_.is_sensitive(context)) remember_sent_message(context, effect.commit);
        // The committed text lands in the client's document; clients that do
        // not draw the composition itself (Konsole, VTE) can still be located
        // through it on the next composition. Keep a bounded tail.
        memory_commit_history_ += effect.commit;
        if (memory_commit_history_.size() > kMemoryCommitHistoryUnits) {
            memory_commit_history_.erase(0, memory_commit_history_.size() -
                                                kMemoryCommitHistoryUnits);
        }
        // Committed text changes the document, so a location confirmed for the
        // previous caret position no longer describes the text before the
        // caret. The text before the caret only grew, though, so the published
        // context may be extended but not replaced by a shorter one.
        if (memory_context_) memory_context_->invalidate(true);
        if (allow_training) {
            try {
                protocol::RecordCommitRequest request;
                std::random_device random;
                for (auto& byte : request.event_id) byte = static_cast<std::uint8_t>(random());
                request.source_id = session.training_source_id;
                if (on_training_commit_) {
                    on_training_commit_(*effect.training_sample, training_context);
                } else {
                    request.context = utf16_tail(training_context, 4096);
                    request.answer = effect.training_sample->answer;
                    for (const auto& entry : effect.training_sample->entries) {
                        request.entries.push_back(
                            {entry.reading, entry.character, entry.manually_selected, entry.literal});
                    }
                    transport_.record_commit(request);
                }
                // An immediate Backspace may still withdraw this commit.
                remember_recent_commit(context, request.event_id,
                                       utf16_tail(training_context + effect.commit, 256), accessibility_sequence);
            } catch (...) {
                // Recording must never prevent a successful text commit.
            }
        }
    }
    if (effect.redraw) host_.update_ui(context);
    // Incomplete Bopomofo readings redraw without requesting a prediction.
    // Those intermediate states are precisely what lets the memory probe
    // validate the same location across natural preedit changes.
    if (effect.redraw && !InputProcessor::composition_empty(session) &&
        should_probe_memory(context, session)) {
        memory_context_->refresh();
    }
    // Memory probing observes the client's natural preedit; publish the new
    // preedit before the prediction path schedules its memory scan.
    if (effect.request_prediction) request_prediction(context, session);
    update_pending_model(context);
}

bool Engine::pending_model_idle(ContextId context) const {
    const auto it = pending_models_.find(context);
    return it == pending_models_.end() || it->second->idle();
}

void Engine::finish_deferred_commit(ContextId context) {
    auto* session = find(context);
    if (!session || !session->deferred_commit || session->prediction.pending || !pending_model_idle(context)) return;
    const auto key = *session->deferred_commit;
    session->deferred_commit.reset();
    apply_effect(context, *session, processor_.process(key, *session, config_));
}

std::uint64_t Engine::pending_model_requests(ContextId context) const {
    const auto it = pending_models_.find(context);
    return it == pending_models_.end() ? 0 : it->second->requests();
}

void Engine::update_pending_model(ContextId context) {
    auto* session = find(context);
    if (!session) return;
    if (!config_.smart_english || !config_.smart_model_preview) {
        pending_models_.erase(context);
        return;
    }
    auto it = pending_models_.find(context);
    if (it == pending_models_.end()) {
        const bool boundary_candidate = session->choosing_candidate() && session->candidate_view.cursor == 0 &&
            session->candidate_view.page_size(config_.candidate_page_size, session->displayed_candidates.size()) >=
                (session->mixed_decision.preview_path == 0 ? 3 : 4) &&
            std::ranges::any_of(session->mixed_decision.result.paths, [](const auto& path) { return path.boundary_alternative; });
        if (session->pending_token.empty() || !session->mixed_decision.active() ||
            (!boundary_candidate && (session->mixed_decision.preview_path == 0 || session->choosing_candidate()))) return;
        PendingModelPreview::Client client;
        client.session = [this, context] { return find(context); };
        client.config = [this]() -> const Config& { return config_; };
        client.context = [this, context] {
            auto* current = find(context);
            if (!current) return std::u16string{};
            resync_context(context, *current);
            return current->context_text;
        };
        client.sensitive = [this, context] { return host_.is_sensitive(context); };
        client.post = [this](auto body) { host_.post(std::move(body)); };
        client.redraw = [this, context] { host_.update_ui(context); };
        const std::weak_ptr<bool> alive = alive_;
        const std::weak_ptr<bool> context_alive = context_lifetimes_.at(context);
        client.settled = [this, alive, context_alive, context] {
            if (!alive.expired() && !context_alive.expired()) finish_deferred_commit(context);
        };
        it = pending_models_.emplace(context, std::make_unique<PendingModelPreview>(
            std::move(client), fallback_, transport_, model_readings())).first;
    }
    it->second->on_input();
}

void Engine::remember_sent_message(ContextId context, std::u16string_view committed) {
    if (committed.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    const auto program = host_.program(context);
    auto& history = sent_history_[context];
    if (history.program != program || now - history.recorded_at > sent_message_window_) {
        history = SentHistory{};
        history.program = program;
    }
    history.draft.emplace_back(committed);
    history.recorded_at = now;
    // A field that never empties (a document) would otherwise grow without
    // bound; only the tail can ever become history.
    std::size_t units = 0;
    for (const auto& commit : history.draft) units += commit.size();
    while (units > kSentHistoryUnits && history.draft.size() > 1) {
        units -= history.draft.front().size();
        history.draft.erase(history.draft.begin());
    }
}

void Engine::inject_sent_history(ContextId context, InputSession& session, std::size_t limit) {
    const auto it = sent_history_.find(context);
    if (it == sent_history_.end()) return;
    auto& history = it->second;
    if (history.program != host_.program(context) ||
        std::chrono::steady_clock::now() - history.recorded_at > sent_message_window_) {
        sent_history_.erase(it);
        return;
    }
    // No source sees text in front of the caret: what was committed has left
    // the field (a chat client cleared it on send), or nothing can tell. Either
    // way it is a finished message now.
    if (session.context_text.empty() && !history.draft.empty()) {
        for (const auto& commit : history.draft) history.sent.append(commit);
        // The reply starts a new line. Without the break the model reads it as
        // the message's continuation, which is what lets an unrelated earlier
        // message pull the reply off course.
        history.sent.push_back(u'\n');
        history.draft.clear();
        if (history.sent.size() > kSentHistoryUnits) history.sent = utf16_tail(history.sent, kSentHistoryUnits);
    }
    if (history.sent.empty()) return;

    // The field's own text always wins; history only fills what is left.
    const std::size_t budget = std::min(limit, kInjectedContextUnits);
    const std::size_t field = session.context_text.size();
    if (field + 1 >= budget) return;
    auto text = utf16_tail(history.sent, std::min(kSentHistoryUnits, budget - field));
    if (text.empty()) return;
    text.append(session.context_text);
    session.context_text = std::move(text);
    if (session.context_source == ContextSource::None) session.context_source = ContextSource::SentMessage;
    log_context("sent-history", session.context_text);
}

void Engine::remember_recent_commit(ContextId context, const protocol::SessionId& event_id,
                                    std::u16string_view committed_tail, std::uint64_t accessibility_sequence) {
    recent_commit_ = RecentCommit{context, event_id, std::chrono::steady_clock::now(),
                                  std::u16string(committed_tail), accessibility_sequence};
}

void Engine::withdraw_recent_commit(ContextId context) {
    if (!recent_commit_) return;
    const auto pending = *recent_commit_;
    recent_commit_.reset();
    if (pending.context != context) return;
    if (std::chrono::steady_clock::now() - pending.recorded_at > correction_window_) return;
    // A composition that is not empty takes this Backspace itself; only an
    // empty buffer means the host is deleting the committed text.
    const auto* session = find(context);
    if (session == nullptr || !session->buffer.empty()) return;
    // Only withdraw if the application's text is still exactly what the IME
    // committed. A same-context edit by another path must leave the record.
    const auto surrounding = host_.surrounding_text(context);
    if (surrounding.valid && !surrounding.text.empty()) {
        if (surrounding.cursor != surrounding.anchor || surrounding.cursor > surrounding.text.size() ||
            utf16_tail(std::u16string_view(surrounding.text).substr(0, surrounding.cursor), 256) !=
                pending.committed_tail) return;
    } else {
        if (surrounding.valid && (surrounding.cursor != 0 || surrounding.anchor != 0)) return;
        // Some Linux clients provide no usable surrounding text. Only trust a
        // fresh AT-SPI sample published after the commit, never a stale one.
        const auto sample = accessibility_context_ ? accessibility_context_->latest() : std::nullopt;
        if (!sample || !sample->usable || sample->sequence <= pending.accessibility_sequence ||
            utf16_tail(sample->text, 256) != pending.committed_tail) return;
    }
    if (on_training_discard_) on_training_discard_(pending.event_id);
    else transport_.discard_commit(pending.event_id);
    // The user is correcting what was just committed, so it must not stand in
    // as context for the replacement.
    if (const auto it = sent_history_.find(context); it != sent_history_.end()) {
        auto& history = it->second;
        if (!history.draft.empty()) {
            history.draft.pop_back();
        } else if (!history.sent.empty()) {
            // Already a finished message: drop that whole last line.
            history.sent.pop_back();
            const auto line = history.sent.rfind(u'\n');
            history.sent.erase(line == std::u16string::npos ? 0 : line + 1);
        }
    }
}

bool Engine::should_probe_memory(ContextId context, const InputSession& session) const {
    if (!memory_context_ || client_reports_text(host_, context)) return false;
    if (accessibility_context_) {
        const auto sample = accessibility_context_->latest();
        if (sample) {
            const auto context_text = adopt_context_sample(session, *sample,
                                                           accessibility_base_sequence_,
                                                           accessibility_composition_base_);
            if (context_text && !context_text->empty()) return false;
        }
    }
    return true;
}

void Engine::request_prediction(ContextId context, InputSession& session) {
    processor_.apply_phrase_override(session);
    // A naturally changing composition is the probe signal. The worker keeps
    // only the newest pending state when typing outruns the memory scan.
    if (should_probe_memory(context, session)) {
        memory_context_->refresh();
    }
    resync_context(context, session);
    if (!session.prediction.begin(session.buffer.completed_segment_indices(), session.buffer.raw_composition(),
                                  session.buffer.revision())) {
        return;
    }
    const auto generation = session.prediction.generation;
    if (!session.prediction.session_open()) {
        open_prediction_session(context, generation);
    } else {
        send_prediction(context, session, generation);
    }
}

void Engine::open_prediction_session(ContextId context, std::uint64_t generation) {
    const std::weak_ptr<bool> alive = alive_;
    const std::weak_ptr<bool> context_alive = context_lifetimes_.at(context);
    transport_.open_session([this, alive, context_alive, context, generation](protocol::Message response) mutable {
        if (alive.expired()) return;
        host_.post([this, alive, context_alive, context, generation, posted_response = std::move(response)]() mutable {
            if (alive.expired()) return;
            auto* session = find(context);
            if (context_alive.expired() || session == nullptr ||
                session->prediction.generation != generation || !session->prediction.pending ||
                session->prediction.session_open()) {
                // The service may have opened the object after it was detached
                // or reset. Release that orphan without assigning it to a new
                // input context that happens to reuse the same host handle.
                if (const auto* opened = std::get_if<protocol::OpenSessionResponse>(&posted_response)) {
                    transport_.close_session(opened->session_id, {});
                }
                return;
            }
            if (const auto* opened = std::get_if<protocol::OpenSessionResponse>(&posted_response)) {
                session->prediction.session_id = opened->session_id;
                send_prediction(context, *session, generation);
                return;
            }
            // The backend never opened a session: every requested segment
            // keeps its fallback candidates.
            const auto fallback_indices = session->prediction.segment_indices;
            const bool dirty = session->prediction.finish();
            for (const auto index : fallback_indices) {
                processor_.apply_fallback_candidates(*session, index, true);
            }
            processor_.apply_phrase_override(*session);
            if (dirty) request_prediction(context, *session);
            host_.update_ui(context);
            finish_deferred_commit(context);
        });
    });
}

void Engine::send_prediction(ContextId context, InputSession& session, std::uint64_t generation) {
    if (session.prediction.generation != generation || !session.prediction.pending ||
        !session.prediction.session_open()) {
        return;
    }
    resync_context(context, session);
    auto request = build_predict_request(context, session);
    request.request_id = session.prediction.next_request_id++;
    request.buffer_revision = session.prediction.revision;
    session.prediction.inflight_request_id = request.request_id;
    session.prediction.inflight_revision = request.buffer_revision;
    const std::weak_ptr<bool> alive = alive_;
    const std::weak_ptr<bool> context_alive = context_lifetimes_.at(context);
    transport_.predict(
        request.session_id, request.request_id, request.buffer_revision, std::move(request.context),
        std::move(request.padding), [this, alive, context_alive, context, generation](protocol::Message response) mutable {
            if (alive.expired()) return;
            host_.post([this, alive, context_alive, context, generation, posted_response = std::move(response)]() mutable {
                if (alive.expired() || context_alive.expired()) return;
                handle_prediction_response(context, generation, std::move(posted_response));
            });
        });
}

void Engine::handle_prediction_response(ContextId context, std::uint64_t generation,
                                        protocol::Message response) {
    auto* session = find(context);
    if (session == nullptr) return;
    if (session->prediction.generation != generation || !session->prediction.pending) return;

    bool accepted = false;
    if (const auto* prediction = std::get_if<protocol::Prediction>(&response)) {
        accepted = session->prediction.correlates(*prediction);
        if (accepted && session->prediction.matches_composition(
                            *prediction, session->buffer.raw_composition(), session->buffer.revision())) {
            processor_.apply_prediction(*session, config_, *prediction);
        }
        // A correlated but stale response must not revert already-refined
        // characters to fallback. Editing initializes changed readings itself;
        // dirty bookkeeping schedules a prediction for the latest buffer.
    } else if (const auto* error = std::get_if<protocol::Error>(&response)) {
        accepted = session->prediction.correlates(*error);
        if (accepted) {
            if (error->code == protocol::ErrorCode::UnknownSession) {
                session->prediction.session_id = {};
            }
            for (const auto index : session->prediction.segment_indices) {
                processor_.apply_fallback_candidates(*session, index, true);
            }
        }
    }
    if (!accepted) return;

    processor_.apply_phrase_override(*session);

    const bool dirty = session->prediction.finish();
    if (dirty) request_prediction(context, *session);
    update_pending_model(context);
    host_.update_ui(context);
    finish_deferred_commit(context);
}

void Engine::close_prediction_session(InputSession& session) {
    if (!session.prediction.session_open()) return;
    transport_.close_session(session.prediction.session_id, {});
    session.prediction.session_id = {};
}

void Engine::resync_context(ContextId context, InputSession& session) {
    // The field's context is read fresh from the current source for every
    // prediction; only messages that have left the field are carried over.
    session.context_text.clear();
    session.context_source = ContextSource::None;
    if (host_.is_sensitive(context)) return;

    const std::size_t limit = kPredictionContextLength;
    read_field_context(context, session, limit);
    inject_sent_history(context, session, limit);
}

void Engine::read_field_context(ContextId context, InputSession& session, std::size_t limit) {
    // Some clients report an empty (but valid) document, notably Electron,
    // Chromium and terminals. An empty client prefix must not shadow the
    // accessibility sample, which may still hold the focused widget's text.
    bool client_empty = false;
    const auto surrounding = host_.surrounding_text(context);
    if (surrounding.valid) {
        const std::size_t cursor = std::min(surrounding.cursor, surrounding.anchor);
        const std::size_t bounded = std::min(cursor, surrounding.text.size());
        auto text = utf16_tail(std::u16string_view(surrounding.text).substr(0, bounded), limit);
        if (surrounding.may_include_preedit && !text.empty() && !InputProcessor::composition_empty(session)) {
            // Some clients include the composition itself in the surrounding
            // text; it is not document context and must not reach the model.
            if (const auto stripped = strip_accessibility_preedit(session, text)) text = *stripped;
        }
        if (!text.empty()) {
            session.context_text = std::move(text);
            session.context_source = ContextSource::Client;
            log_context("client-surrounding", session.context_text);
            return;
        }
        if (!surrounding.text.empty()) {
            // The client knows a document but not the text in front of the
            // caret (some report only the preedit). The other sources may
            // still know it, so keep going instead of returning no context.
            log_context("client-surrounding-empty-prefix", {});
        } else {
            client_empty = true;
        }
    }

    if (accessibility_context_) {
        const auto sample = accessibility_context_->latest();
        const auto text = sample ? adopt_context_sample(session, *sample, accessibility_base_sequence_,
                                                        accessibility_composition_base_)
                                 : std::nullopt;
        if (text) {
            session.context_text = utf16_tail(*text, limit);
            session.context_source = ContextSource::Accessibility;
            log_context("accessibility", session.context_text);
            return;
        }
        if (sample && sample->usable && sample->sequence > accessibility_base_sequence_) {
            log_context("accessibility-preedit-mismatch", sample->text);
        } else {
            log_context("accessibility-unusable", {});
        }
    }

    // Last resort: the probe sample comes from the application's memory and is
    // only used when no other source produced context.
    if (memory_context_) {
        const auto sample = memory_context_->latest();
        if (sample && sample->usable && sample->sequence > memory_base_sequence_) {
            // The scanner returns text *before* the matched anchor; for a
            // committed-text match the provider adds only that committed
            // anchor. This is already document context, unlike an AT-SPI
            // sample which may include the live preedit. Stripping a suffix
            // here erases real commits when the next preedit spells the same
            // word (and can even strip a short, unrelated text suffix).
            if (!sample->text.empty()) {
                session.context_text = utf16_tail(sample->text, limit);
                session.context_source = ContextSource::Memory;
                log_context("memory-probe", session.context_text);
                return;
            }
        }
        log_context("memory-probe-unusable", {});
    }

    if (client_empty) {
        log_context("client-surrounding-empty", {});
        return;
    }
    log_context("context-fallback", {});
}

std::optional<std::u16string> Engine::adopt_context_sample(const InputSession& session,
                                                            const AccessibilityContextSample& sample,
                                                            std::uint64_t base_sequence,
                                                            std::uint64_t composition_base,
                                                            bool strip_preedit) const {
    if (!sample.usable || sample.sequence <= base_sequence) return std::nullopt;
    if (!strip_preedit) return sample.text;
    // A sample published before this composition started cannot contain its
    // preedit; anything newer may, so it is only adopted after the composing
    // text is stripped from its tail.
    const bool predates_composition = composition_base != 0 && sample.sequence <= composition_base;
    const bool may_contain_preedit =
        !InputProcessor::composition_empty(session) && !predates_composition;
    if (!may_contain_preedit) return sample.text;
    return strip_accessibility_preedit(session, sample.text);
}

std::optional<std::u16string> Engine::strip_accessibility_preedit(const InputSession& session,
                                                                  const std::u16string& sample) const {
    std::vector<std::pair<std::u16string, std::u16string>> storage;
    for (const auto& segment : session.buffer.segments()) {
        if (segment.empty()) continue;
        storage.emplace_back(segment.rendered_text(), segment.reading());
    }
    if (!session.pending_token.empty()) {
        storage.emplace_back(InputProcessor::pending_rendered_text(session), session.pending_token.raw);
    }

    std::vector<PreeditSegmentState> states;
    states.reserve(storage.size());
    for (auto& [rendered, reading] : storage) {
        session.apply_output_width(rendered);
        states.push_back({rendered, reading});
    }
    return strip_preedit_suffix(sample, states);
}

protocol::PredictRequest Engine::build_predict_request(ContextId context, const InputSession& session) const {
    protocol::PredictRequest request;
    request.session_id = session.prediction.session_id;
    request.buffer_revision = session.buffer.revision();
    for (const auto& segment : session.buffer.segments()) {
        if (!segment.complete()) continue;

        protocol::PaddingEntry entry;
        entry = protocol::PaddingEntry(segment.reading());
        if (segment.manually_chosen && segment.selected_candidate() != 0) {
            entry = protocol::PaddingEntry(segment.selected_candidate());
        }
        request.padding.push_back(std::move(entry));
    }

    if (host_.is_sensitive(context)) return request;

    const std::size_t reserved_tokens = 2 + request.padding.size() * 2;
    const std::size_t context_limit =
        kPredictionContextLength > reserved_tokens ? kPredictionContextLength - reserved_tokens : 0;
    request.context = utf16_tail(session.context_text, context_limit);
    log_context("model", request.context);
    return request;
}

void Engine::apply_context_sources() {
    const std::size_t limit = kPredictionContextLength;
    if (!options_.enable_accessibility) {
        if (accessibility_context_) {
            accessibility_context_->stop();
            accessibility_context_.reset();
        }
        accessibility_max_code_units_ = 0;
        accessibility_base_sequence_ = 0;
    } else if (!accessibility_context_) {
        accessibility_context_ = create_accessibility_context_provider(limit);
        accessibility_base_sequence_ = 0;
        accessibility_max_code_units_ = limit;
        (void)accessibility_context_->start();
    } else {
        if (accessibility_max_code_units_ != limit) {
            // A configuration change must not rebuild the backend: tearing down
            // and re-initialising libatspi in one process crashes the input
            // method, so only the sampling bound is updated.
            accessibility_context_->set_max_code_units(limit);
            accessibility_max_code_units_ = limit;
        }
        (void)accessibility_context_->start();
    }

    // Memory probe: created only when the host supports it and the setting is
    // on; unlike AT-SPI it can be torn down and recreated freely.
    const bool memory_enabled = options_.enable_memory_context && config_.memory_context;
    if (!memory_enabled) {
        if (memory_context_) {
            memory_context_->stop();
            memory_context_.reset();
        }
        memory_base_sequence_ = 0;
    } else if (!memory_context_) {
        MemoryProbeCallbacks callbacks;
        callbacks.preedit = [this] {
            if (memory_probe_context_ == 0) return std::string{};
            const auto* session = find(memory_probe_context_);
            if (session == nullptr) return std::string{};
            if (probe_anchor_is_rendered_only(*session)) {
                // No raw reading on screen: without a location being tracked
                // or already confirmed there is nothing safe to search for.
                const bool usable = memory_context_ && memory_context_->latest() &&
                                    memory_context_->latest()->usable;
                if (!usable && !(memory_context_ && memory_context_->tracking())) {
                    return std::string{};
                }
            }
            const auto preedit = probe_anchor(*session);
            if (preedit.empty()) return std::string{};
            try {
                return u16_to_utf8(preedit);
            } catch (const std::exception&) {
                return std::string{};
            }
        };
        callbacks.preedit_prefix = [this] {
            if (memory_probe_context_ == 0) return std::string{};
            const auto* session = find(memory_probe_context_);
            if (session == nullptr) return std::string{};
            try {
                return u16_to_utf8(probe_preedit_prefix(*session));
            } catch (const std::exception&) {
                return std::string{};
            }
        };
        callbacks.commit_history = [this] {
            if (memory_probe_context_ == 0) return std::string{};
            if (memory_commit_history_.empty()) return std::string{};
            try {
                return u16_to_utf8(memory_commit_history_);
            } catch (const std::exception&) {
                return std::string{};
            }
        };
        callbacks.processes = [this] {
            if (memory_probe_context_ == 0) return std::vector<int>{};
            return host_.probe_processes(memory_probe_context_);
        };
        callbacks.focused_process = [this] {
            return memory_probe_context_ ? host_.focused_probe_process(memory_probe_context_) : 0;
        };
        callbacks.program = [this] {
            if (memory_probe_context_ == 0) return std::string{};
            return host_.program(memory_probe_context_);
        };
        callbacks.sensitive = [this] {
            if (memory_probe_context_ == 0) return true;
            return host_.is_sensitive(memory_probe_context_);
        };
        // A confirmation can arrive after the prediction for the same
        // composition was already sent. Re-request it so the fresh context is
        // actually used; an in-flight request is repeated with it.
        const std::weak_ptr<bool> alive = alive_;
        callbacks.published = [this, alive] {
            host_.post([this, alive] {
                if (alive.expired()) return;
                const ContextId context = memory_probe_context_;
                if (context == 0) return;
                auto* session = find(context);
                if (session == nullptr || InputProcessor::composition_empty(*session)) return;
                request_prediction(context, *session);
            });
        };
        memory_context_ =
            std::make_unique<MemoryContextProvider>(limit, std::move(callbacks), memory_helper_path());
        memory_base_sequence_ = 0;
        (void)memory_context_->start();
    } else {
        memory_context_->set_max_code_units(limit);
        (void)memory_context_->start();
    }
}

}  // namespace llavon::ime
