#include "numeric_dataset.hpp"
#include "sqlite.hpp"

#include <ime-core/encoding_tables.hpp>
#include <nlohmann/json.hpp>
#include <utf8/cpp20.h>
#include <sqlite3.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <unordered_set>

namespace ime::unix_service {
namespace {

using json = nlohmann::json;
using llavon::ime::core::EncodingTables;
using llavon::ime::core::PaddingEntry;

// The inference tables and the training checkpoint share one vocabulary:
// ime-core's tokenizer-v2.json is the checkpoint's tokenizer-v7.json under
// another policy label. Training against any other table would silently
// teach the wrong IDs, so every token must match.
constexpr const char* kTablesTokenizer = "tokenizer-v2.json";
constexpr const char* kCheckpointTokenizer = "tokenizer-v7.json";
// Same cut as ime-core's context window and the model's training sampler.
constexpr std::u32string_view kContextBoundaries = U"，。！？；：、,.!?;:\n";
constexpr std::size_t kMaximumContextCharacters = 1024;

json load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot read training table: " + path.string());
    return json::parse(input);
}

struct Tables {
    explicit Tables(const std::filesystem::path& directory) : encoding(directory) {}
    EncodingTables encoding;
    std::int64_t bos = -1, eos = -1, unknown = -1, pad = -1;
};

std::int64_t special_token(const json& tokens, std::string_view text) {
    for (const auto& token : tokens) {
        if (token.value("kind", std::string{}) == "special" && token.value("text", std::string{}) == text)
            return token.at("id").get<std::int64_t>();
    }
    throw std::runtime_error("training vocabulary has no " + std::string(text));
}

}  // namespace

void verify_checkpoint_vocabulary(const std::filesystem::path& tables_dir,
                                  const std::filesystem::path& checkpoint_dir, int vocab_size) {
    const auto tables = load(tables_dir / kTablesTokenizer).at("tokens");
    const auto checkpoint = load(checkpoint_dir / kCheckpointTokenizer).at("tokens");
    if (!tables.is_array() || !checkpoint.is_array() || tables.size() != checkpoint.size() ||
        tables.size() != static_cast<std::size_t>(vocab_size))
        throw std::runtime_error("training vocabulary size differs from model configuration");
    for (std::size_t index = 0; index < tables.size(); ++index) {
        const auto& left = tables[index];
        const auto& right = checkpoint[index];
        if (left.at("id") != right.at("id") || left.at("text") != right.at("text") ||
            left.at("kind") != right.at("kind") || left.value("hex", std::string{}) != right.value("hex", std::string{}))
            throw std::runtime_error("IME token table differs from model vocabulary");
    }
}

namespace {

Tables load_tables(const std::filesystem::path& directory, const std::filesystem::path& checkpoint_dir,
                   int vocab_size) {
    verify_checkpoint_vocabulary(directory, checkpoint_dir, vocab_size);
    Tables tables(directory);
    if (!tables.encoding.tokens_fit_vocabulary(vocab_size))
        throw std::runtime_error("IME tables differ from the training checkpoint vocabulary");
    const auto tokens = load(directory / kTablesTokenizer).at("tokens");
    tables.bos = special_token(tokens, "<BOS>");
    tables.eos = tables.encoding.eos_token_id();
    tables.unknown = special_token(tokens, "<UNK>");
    tables.pad = tables.encoding.pad_token_id();
    return tables;
}

struct Row {
    std::string id, context, answer;
    std::vector<std::pair<std::string, char32_t>> entries;
    bool manually_selected = false;
    int schema_version = 1;
};

std::string column_text(sqlite3_stmt* statement, int column) {
    const auto* value = sqlite3_column_text(statement, column);
    return value == nullptr ? std::string{} : std::string(reinterpret_cast<const char*>(value));
}

std::u16string to_utf16(std::u32string_view text) {
    std::string encoded;
    utf8::utf32to8(text.begin(), text.end(), std::back_inserter(encoded));
    return utf8::utf8to16(encoded);
}

// The answer half of the sequence, built like ime-core's prediction engine:
// one candidate-masked token per reading, the composition's own tokens for
// literal positions (an atomic character, or a byte-level run of characters
// that have none), then <EOS>.
struct Answer {
    std::vector<std::int64_t> tokens;
    std::vector<int> weights;
    json masks = json::array();
};

std::optional<Answer> encode_answer(const Row& row, const std::u32string& answer, const Tables& tables) {
    Answer result;
    const auto literal = [&](std::size_t index) { return row.entries[index].first.empty(); };
    for (std::size_t index = 0; index < row.entries.size();) {
        if (!literal(index)) {
            std::vector<std::int64_t> allowed;
            std::unordered_set<std::int64_t> seen;
            for (const auto& [character, token] :
                 tables.encoding.candidates_for_reading(utf8::utf8to16(row.entries[index].first))) {
                (void)character;
                if (seen.insert(token).second) allowed.push_back(token);
            }
            const auto target = tables.encoding.token_for_character(answer[index]);
            // Inference never predicts a reading without candidates, nor an
            // answer outside them; such a record cannot be taught.
            if (target == tables.unknown || std::ranges::find(allowed, target) == allowed.end()) return std::nullopt;
            result.tokens.push_back(target);
            result.weights.push_back(1);
            result.masks.push_back(allowed);
            ++index;
            continue;
        }
        std::vector<std::int64_t> forced;
        if (const auto token = tables.encoding.token_for_character(answer[index]); token != tables.unknown) {
            forced.push_back(token);
            ++index;
        } else {
            std::u32string run;
            do {
                run.push_back(answer[index++]);
            } while (index < row.entries.size() && literal(index) &&
                     tables.encoding.token_for_character(answer[index]) == tables.unknown);
            forced = tables.encoding.encode_literal(to_utf16(run));
        }
        // Literal positions are context only: no mask and no loss.
        for (const auto token : forced) {
            result.tokens.push_back(token);
            result.weights.push_back(0);
            result.masks.push_back(nullptr);
        }
    }
    result.tokens.push_back(tables.eos);
    result.weights.push_back(0);
    result.masks.push_back(nullptr);
    return result;
}

std::size_t context_start_after_boundary(std::u32string_view context, std::size_t cut) {
    if (cut == 0) return 0;
    // A boundary immediately before the cut also qualifies; a final
    // punctuation mark cannot leave an empty context.
    for (auto index = cut; index < context.size(); ++index) {
        if (kContextBoundaries.find(context[index - 1]) != std::u32string_view::npos) return index;
    }
    return cut;
}

std::optional<json> build_row(const Row& row, const Tables& tables, int max_length) {
    const auto answer = utf8::utf8to32(row.answer);
    if (answer.empty() || answer.size() != row.entries.size()) return std::nullopt;
    std::vector<PaddingEntry> padding;
    padding.reserve(row.entries.size());
    for (std::size_t index = 0; index < row.entries.size(); ++index) {
        const auto& reading = row.entries[index].first;
        if (reading.empty()) padding.push_back({.chosen = true, .chosen_char = answer[index], .bopomofo = {}});
        else padding.push_back({.chosen = false, .chosen_char = 0, .bopomofo = utf8::utf8to16(reading)});
    }
    auto encoded = encode_answer(row, answer, tables);
    // A row whose positions are all literal teaches nothing.
    if (!encoded || std::ranges::find(encoded->weights, 1) == encoded->weights.end()) return std::nullopt;

    std::vector<std::int64_t> prompt;
    try {
        prompt = tables.encoding.tokenize(u"", padding);
    } catch (const std::invalid_argument&) {
        return std::nullopt;  // A reading without a syllable token.
    }
    const auto limit = static_cast<std::size_t>(max_length);
    if (prompt.size() + encoded->tokens.size() > limit) return std::nullopt;

    // Keep as much of the newest context as fits, cut where ime-core would cut.
    auto context = utf8::utf8to32(row.context);
    if (context.size() > kMaximumContextCharacters)
        context.erase(0, context_start_after_boundary(context, context.size() - kMaximumContextCharacters));
    const auto fits = [&](std::size_t start) {
        return tables.encoding.tokenize(to_utf16(std::u32string_view(context).substr(start)), padding).size() +
                   encoded->tokens.size() <= limit;
    };
    if (!fits(0)) {
        std::size_t low = 1, high = context.size();  // fits(high): the empty context fits.
        while (low < high) {
            const auto middle = low + (high - low) / 2;
            if (fits(middle)) high = middle;
            else low = middle + 1;
        }
        auto start = context_start_after_boundary(context, high);
        if (!fits(start)) start = high;
        context.erase(0, start);
    }
    prompt = tables.encoding.tokenize(to_utf16(context), padding);

    std::vector<std::int64_t> tokens = std::move(prompt);
    json masks = json::array();
    for (std::size_t index = 0; index < tokens.size(); ++index) masks.push_back(nullptr);
    std::vector<int> weights(tokens.size(), 0);
    tokens.insert(tokens.end(), encoded->tokens.begin(), encoded->tokens.end());
    weights.insert(weights.end(), encoded->weights.begin(), encoded->weights.end());
    for (auto& mask : encoded->masks) masks.push_back(std::move(mask));
    if (tokens.size() > limit) return std::nullopt;
    std::vector<int> attention(tokens.size(), 1);
    return std::optional<json>{std::in_place,
        json{{"tokens", tokens}, {"labels", tokens}, {"loss_weights", weights},
             {"attention_mask", attention}, {"candidate_masks", masks}}};
}

}  // namespace

NumericDataset write_numeric_dataset(sqlite3* db, const std::filesystem::path& tables_dir,
                                      const std::filesystem::path& model_config,
                                      const std::filesystem::path& output, int max_sequence_length,
                                       const std::unordered_set<std::string>* selected_ids,
                                       const commit_crypto::Decryption* decryption,
                                       bool manual_only, std::int64_t base_run_id) {
    if (base_run_id < 0) throw std::invalid_argument("invalid LoRA base run ID");
    if (base_run_id != 0) {
        const auto base = sqlite::prepare(db, "SELECT 1 FROM lora_runs WHERE id=?");
        sqlite3_bind_int64(base.get(), 1, base_run_id);
        if (sqlite3_step(base.get()) != SQLITE_ROW)
            throw std::invalid_argument("LoRA base run does not exist");
    }
    const auto config = load(model_config);
    NumericDataset result;
    result.vocab_size = config.at("vocab_size").get<int>();
    result.max_sequence_length = config.at("max_position_embeddings").get<int>();
    if (max_sequence_length < 2 || max_sequence_length > result.max_sequence_length)
        throw std::invalid_argument("training sequence length exceeds checkpoint configuration");
    const auto tables = load_tables(tables_dir, model_config.parent_path(), result.vocab_size);
    result.pad_token_id = static_cast<int>(tables.pad);
    auto owned_query = sqlite::prepare(db,
        "WITH RECURSIVE lineage(id,parent_id) AS ("
        "SELECT id,parent_id FROM lora_runs WHERE id=?1 UNION ALL "
        "SELECT parent.id,parent.parent_id FROM lora_runs parent JOIN lineage child ON parent.id=child.parent_id) "
        "SELECT c.id,c.context,c.answer,r.reading,r.position,r.character,r.manually_selected,c.schema_version "
        "FROM commits c JOIN readings r ON r.commit_id=c.id WHERE c.state='pending' "
        "AND NOT EXISTS(SELECT 1 FROM legacy_training_unknown legacy WHERE legacy.commit_id=c.id) "
        "AND NOT EXISTS(SELECT 1 FROM lora_run_commits used JOIN lineage ON lineage.id=used.run_id "
        "WHERE used.commit_id=c.id) ORDER BY c.id,r.position");
    auto* query = owned_query.get();
    sqlite3_bind_int64(query, 1, base_run_id);
    // Only rows sealed after the password was configured are trainable; a
    // password-verified caller must never see a plaintext row slip through.
    const bool decrypt = decryption != nullptr && decryption->configured;
    auto field = [&](const std::string& id, std::string_view name, int column) {
        const auto value = column_text(query, column);
        if (!decrypt) return value;
        return commit_crypto::open(value, commit_crypto::field_identity(id, name),
                                   *decryption->parameters, *decryption->private_key);
    };
    auto partial = output; partial += ".partial";
    if (!output.parent_path().empty()) std::filesystem::create_directories(output.parent_path());
    std::filesystem::remove(partial);
    try {
        std::ofstream file(partial, std::ios::binary | std::ios::trunc);
        if (!file) throw std::runtime_error("cannot create numeric dataset");
        Row row;
        auto flush = [&]() {
            if (row.id.empty()) return;
            // The manual filter mirrors the Windows manager: a record takes
            // part only when a candidate was explicitly selected somewhere in
            // it. Records that only typed literal positions are skipped whole.
            if (manual_only && !row.manually_selected) return;
            if (selected_ids && !selected_ids->contains(row.id)) return;
            if (auto numeric = build_row(row, tables, max_sequence_length)) {
                const int copies = row.manually_selected ? 3 : 1;
                for (int copy = 0; copy < copies; ++copy)
                    file << numeric->dump() << '\n';
                result.samples += static_cast<std::size_t>(copies);
                result.included_ids.push_back(row.id);
            } else {
                ++result.skipped;
                result.skipped_ids.push_back(row.id);
            }
        };
        int status;
        while ((status = sqlite3_step(query)) == SQLITE_ROW) {
            const std::string id = column_text(query, 0);
            if (row.id != id) {
                flush();
                row = Row{};
                row.id = id;
                row.schema_version = sqlite3_column_int(query, 7);
                if (decrypt && row.schema_version != 2)
                    throw std::runtime_error("unencrypted training record blocked");
                if (!decrypt && row.schema_version == 2)
                    throw std::runtime_error("training password required");
                row.context = field(id, "context", 1);
                row.answer = field(id, "answer", 2);
            }
            const auto position = sqlite3_column_int(query, 4);
            const auto reading = decrypt
                ? commit_crypto::open(column_text(query, 3), commit_crypto::reading_identity(id, position),
                                      *decryption->parameters, *decryption->private_key)
                : column_text(query, 3);
            row.entries.emplace_back(reading, static_cast<char32_t>(sqlite3_column_int64(query, 5)));
            row.manually_selected |= sqlite3_column_int(query, 6) != 0;
        }
        if (status != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db));
        flush();
        file.flush();
        // An empty dataset is not an error here: the caller decides whether it
        // wants to report the skipped records or refuse the run.
        if (!file) throw std::runtime_error("cannot write numeric dataset");
        file.close();
        owned_query.reset();
        std::filesystem::rename(partial, output);
    } catch (...) {
        owned_query.reset();
        std::filesystem::remove(partial);
        throw;
    }
    return result;
}

}  // namespace ime::unix_service
