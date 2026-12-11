#pragma once

#include <filesystem>
#include <nlohmann/json.hpp>
#include <cstddef>
#include <string>

namespace llavon::ime {

// Code units of prior text sent with a prediction. Not a setting: like the
// Windows service, the model runs with its own training length (4096 for v2).
inline constexpr std::size_t kPredictionContextLength = 4096;

struct Config {
    std::string model_path;
    std::string inference_provider = "auto";
    int thread_count = 1;
    // Where the model runs: "gpu" puts every layer on the GPU, "cpu" none.
    // Replaces the gpu_layers count; files that still have only that key use
    // this default.
    std::string inference_device = "gpu";
    int idle_timeout_seconds = 1800;
    std::string keyboard_layout = "standard";
    std::string selection_keys = "1234567890";
    int selection_key_count = 10;
    int candidate_page_size = 10;
    std::string candidate_layout = "not_set";
    // Tab in the candidate list: expand the whole page (default) or move to
    // the next candidate.
    std::string candidate_tab_action = "expand";
    bool space_selects_candidate = true;
    // Space after complete characters types a space into the composition
    // instead of opening or choosing candidates (Down still opens them).
    // Space still completes an unfinished reading as the first tone.
    bool space_inputs_space = false;
    bool shift_space_toggles_width = false;
    bool shift_toggles_language = false;
    std::string select_phrase = "before_cursor";
    bool move_cursor_after_selection = false;
    bool esc_clears_entire_buffer = false;
    // macOS Zhuyin style: Escape commits the composition as shown. Takes
    // precedence over esc_clears_entire_buffer; an open list closes first.
    bool esc_commits_composition = false;
    // macOS Zhuyin style: a tone key typed right after a completed character
    // rewrites that character's tone instead of starting a new reading.
    bool tone_key_overwrites_previous = false;
    // macOS Zhuyin style: a completed reading without characters stays in the
    // composition (tone included) for editing instead of being discarded.
    bool keep_invalid_reading = false;
    // macOS Zhuyin style: Shift+BackSpace removes only the tone of the
    // character before the caret, turning it back into an editable reading.
    bool shift_backspace_removes_tone = false;
    // Punctuation key bindings: chewing, apple, or microsoft.
    std::string punctuation_style = "chewing";
    // CapsLock on still inputs bopomofo (MS IME style).
    bool caps_lock_inputs_bopomofo = true;
    std::string shift_letter_keys = "directly_output_uppercase";
    // Smart Chinese-English keeps reversible raw keys while the decoder ranks
    // English and 注音 interpretations for the current preview.
    bool smart_english = false;
    // Like the Windows option 關閉 她 / 它 / 牠: put the best model candidate
    // other than these three first; the rest keep the model's order.
    bool prefer_non_pronoun_variants = false;
    // Internal test/probe control, not a persisted user setting. Production
    // smart English automatically refines complete readings without waiting
    // for punctuation; old JSON/INI preview toggles are ignored by the schema.
    bool smart_model_preview = true;
    // Last-resort context source: probe the focused application's memory for a
    // token the engine inserts at the caret. Needs an external helper with
    // CAP_SYS_PTRACE (or kernel.yama.ptrace_scope=0).
    bool memory_context = false;
};

Config default_config();
Config load_config();
// The model installed with the input method, or empty when it is absent.
std::string installed_model_path();
// The model to load for a configured path: the installed one when the path is
// empty, or names a file no longer present in the installed model's directory
// (the default of an earlier release). Any other path is kept as configured.
std::string effective_model_path(std::string configured, const std::string& installed);
nlohmann::json to_json(const Config& cfg);
Config config_from_json(const nlohmann::json& json);
std::filesystem::path config_path();
std::filesystem::path legacy_config_path();
std::filesystem::path phrase_overrides_path();
std::filesystem::path runtime_dir();
std::filesystem::path socket_path();
std::filesystem::path pid_path();

}  // namespace llavon::ime
