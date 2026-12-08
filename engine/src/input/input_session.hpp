#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "buffer/composition_buffer.hpp"
#include "input/candidate_view.hpp"
#include "input/input_key.hpp"
#include "input/input_state.hpp"
#include "input/mixed_input_decoder.hpp"
#include "input/pending_token.hpp"
#include "input/prediction_state.hpp"
#include "input/punctuation.hpp"
#include "protocol/protocol.hpp"
#include "symbol/symbol_menu.hpp"

namespace llavon::ime {

// Reversible decode state for one pending input. The preview is rendered in
// preedit without destroying the exact raw keys kept by PendingInput.
struct MixedDecisionState {
    MixedDecodeResult result;
    size_t preview_path = 0;
    size_t preview_character = 0;
    uint64_t source_revision = 0;
    // Escape explicitly chose the raw keys of this revision.
    bool raw_chosen = false;

    bool active() const noexcept { return !result.raw.empty(); }
    void clear() {
        result = MixedDecodeResult{};
        preview_path = 0;
        preview_character = 0;
        source_revision = 0;
        raw_chosen = false;
    }
};

struct PendingInputProvenance {
    MixedInputOrigin origin = MixedInputOrigin::Standalone;

    bool follows_chinese() const noexcept {
        return origin == MixedInputOrigin::AfterChineseCommit;
    }
    void clear() noexcept { origin = MixedInputOrigin::Standalone; }
    void establish_after_chinese() noexcept { origin = MixedInputOrigin::AfterChineseCommit; }
};

// Where the last resolved context came from. The memory probe is only worth
// its writes when nothing else produced text.
enum class ContextSource : std::uint8_t { None, Client, Accessibility, Memory, SentMessage };

// Per-input-context editing state. The engine swaps the whole object in and
// out of the active input context, so every field always travels together.
struct InputSession {
    // Identifies this input context across commits, not prediction reconnects.
    protocol::SessionId training_source_id{};
    InputState state;
    CandidateView candidate_view;
    std::vector<std::u16string> displayed_candidates;

    CompositionBuffer buffer;
    SymbolMenuState symbol_menu;
    PendingInput pending_token;
    MixedDecisionState mixed_decision;
    // Direct uppercase output can commit the Chinese composition and the first
    // ASCII character before the rest of the token enters PendingInput. This
    // provenance remains separate from exact raw input and decoder decisions.
    PendingInputProvenance pending_provenance;
    // Text before the caret as read from the current prediction source for the
    // pending request. Never accumulated by this IME.
    std::u16string context_text;
    ContextSource context_source = ContextSource::None;
    PredictionState prediction;
    // Model candidates that arrived for the segment whose candidate list is
    // open. Reordering a list under the user's cursor would make a selection
    // key pick a candidate they never saw, so they wait for the list to close
    // and apply only if the composition is still the one they describe.
    struct HeldCandidates {
        std::size_t segment = 0;
        std::size_t buffer_revision = 0;
        std::vector<char32_t> candidates;
    };
    std::optional<HeldCandidates> held_candidates;
    // An explicit submission waits for both buffer and mixed-preview inference.
    // Any later edit or lifecycle boundary cancels this intent.
    std::optional<InputKey> deferred_commit;
    // Which side the next macOS Zhuyin-style quote is; kept across commits.
    QuoteAlternation quotes;
    bool full_width = false;
    bool english_mode = false;
    char32_t pending_shift_tap = 0;
    std::chrono::steady_clock::time_point shift_pressed_at{};

    // Convert at output so raw keys and the decoder's input stay editable.
    static constexpr char32_t to_full_width(char32_t ch) noexcept {
        if (ch == U' ') return U'\u3000';
        if (ch >= U'!' && ch <= U'~') return ch + 0xfee0;
        return ch;
    }

    void apply_output_width(std::u16string& text) const {
        if (!full_width) return;
        for (auto& ch : text) ch = static_cast<char16_t>(to_full_width(ch));
    }

    void clear_pending_input() {
        pending_token.clear();
        mixed_decision.clear();
        pending_provenance.clear();
    }
    InputStateKind kind() const { return input_state_kind(state); }
    bool empty() const { return kind() == InputStateKind::Empty; }
    bool inputting() const { return kind() == InputStateKind::Inputting; }
    bool choosing_candidate() const { return kind() == InputStateKind::ChoosingCandidate; }
};

}  // namespace llavon::ime
