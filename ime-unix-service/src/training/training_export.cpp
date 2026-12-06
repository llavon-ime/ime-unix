#include "training_export.hpp"

#include "commit_crypto.hpp"
#include "commit_store.hpp"
#include "sqlite.hpp"

#include <nlohmann/json.hpp>
#include <sodium.h>
#include <sqlite3.h>
#include <utf8/cpp20.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <sys/stat.h>

namespace ime::unix_service {
namespace {

using json = nlohmann::ordered_json;  // keep the field order of the Windows export

std::string column(sqlite3_stmt* statement, int index) {
    const auto* value = sqlite3_column_text(statement, index);
    return value == nullptr ? std::string{} : std::string(reinterpret_cast<const char*>(value));
}

// BLAKE2b-256 as lowercase hex, the identity format of the Windows exchange.
std::string digest(std::string_view value) {
    commit_crypto::initialize();
    std::array<unsigned char, crypto_generichash_BYTES> hash{};
    if (crypto_generichash(hash.data(), hash.size(), reinterpret_cast<const unsigned char*>(value.data()),
                           value.size(), nullptr, 0) != 0)
        throw std::runtime_error("training export hash failed");
    return commit_crypto::hex(hash);
}

std::string random_id() {
    commit_crypto::initialize();
    std::array<unsigned char, 32> bytes{};
    randombytes_buf(bytes.data(), bytes.size());
    return commit_crypto::hex(bytes);
}

// One padding entry: a complete reading as syllable + tone (1–5), a literal
// position as the character itself, and anything else verbatim as rawReading.
json padding_entry(const std::string& reading, char32_t character) {
    if (reading.empty()) {
        std::string literal;
        utf8::append(character, literal);
        return {{"literal", literal}};
    }
    auto letters = utf8::utf8to32(reading);
    int tone = 0;
    switch (letters.back()) {
        case U' ': tone = 1; break;
        case U'ˊ': tone = 2; break;
        case U'ˇ': tone = 3; break;
        case U'ˋ': tone = 4; break;
        case U'˙': tone = 5; break;
        default: break;
    }
    if (tone != 0) letters.pop_back();
    if (tone == 0 && !letters.empty() && letters.front() == U'˙') {
        tone = 5;
        letters.erase(letters.begin());
    }
    const bool syllable = tone != 0 && !letters.empty() && letters.size() <= 3 &&
        std::ranges::all_of(letters, [](char32_t letter) { return letter >= U'ㄅ' && letter <= U'ㄩ'; });
    if (!syllable) return {{"rawReading", reading}};
    return {{"syllable", utf8::utf32to8(letters)}, {"tone", tone}};
}

}  // namespace

std::size_t export_training_data(sqlite3* db, const std::string& password, const std::filesystem::path& output) {
    CommitCipher cipher;
    cipher.unlock(db, password);  // throws for a wrong or missing password
    std::string public_key;
    {
        auto protection = sqlite::prepare(db, "SELECT public_key FROM commit_protection WHERE id=1");
        if (sqlite3_step(protection.get()) != SQLITE_ROW) throw std::runtime_error("commit password is not configured");
        public_key = column(protection.get(), 0);
    }
    json records = json::array();
    auto commits = sqlite::prepare(db,
        "SELECT id,context,answer,state,schema_version,committed_at FROM commits ORDER BY rowid");
    auto readings = sqlite::prepare(db,
        "SELECT position,reading,manually_selected FROM readings WHERE commit_id=? ORDER BY position");
    while (sqlite3_step(commits.get()) == SQLITE_ROW) {
        const auto id = column(commits.get(), 0);
        if (sqlite3_column_int(commits.get(), 4) != 2) throw std::runtime_error("unencrypted training record blocked");
        const auto sealed_context = column(commits.get(), 1);
        const auto sealed_answer = column(commits.get(), 2);
        // The version identifies the stored row without revealing its text.
        std::string stored = id + '\n' + sealed_context + '\n' + sealed_answer + '\n' +
            column(commits.get(), 3) + '\n' + column(commits.get(), 5);
        auto context = cipher.open(sealed_context, commit_crypto::field_identity(id, "context"));
        auto answer = cipher.open(sealed_answer, commit_crypto::field_identity(id, "answer"));
        const auto characters = utf8::utf8to32(answer);
        json padding = json::array();
        bool manual = false;
        sqlite3_reset(readings.get());
        sqlite3_bind_text(readings.get(), 1, id.c_str(), -1, SQLITE_TRANSIENT);
        std::size_t index = 0;
        while (sqlite3_step(readings.get()) == SQLITE_ROW) {
            const auto position = sqlite3_column_int(readings.get(), 0);
            const auto sealed_reading = column(readings.get(), 1);
            manual |= sqlite3_column_int(readings.get(), 2) != 0;
            stored += '\n' + sealed_reading + (sqlite3_column_int(readings.get(), 2) != 0 ? "/1" : "/0");
            auto reading = cipher.open(sealed_reading, commit_crypto::reading_identity(id, position));
            if (index >= characters.size() || position != static_cast<int>(index))
                throw std::runtime_error("training record readings do not match its answer");
            padding.push_back(padding_entry(reading, characters[index]));
            sodium_memzero(reading.data(), reading.size());
            ++index;
        }
        if (index != characters.size()) throw std::runtime_error("training record readings do not match its answer");
        records.push_back({{"event_id", id}, {"version", digest(stored)}, {"action", "keep"},
                           {"content", {{"context", context}, {"answer", answer}, {"padding", std::move(padding)},
                                        {"revice", manual}}}});
        sodium_memzero(context.data(), context.size());
        sodium_memzero(answer.data(), answer.size());
    }
    const json document{{"format_version", 1},
                        {"source_id", digest("llavon-ime-training-source/" + public_key)},
                        {"export_id", random_id()},
                        {"records", records}};
    auto text = document.dump(2);
    auto partial = output;
    partial += "." + random_id().substr(0, 16) + ".tmp";
    try {
        {
            std::ofstream file(partial, std::ios::binary | std::ios::trunc);
            // Plaintext: keep it private to the user from the first byte.
            if (!file || ::chmod(partial.c_str(), 0600) != 0) throw std::runtime_error("cannot create the export file");
            file << text << '\n';
            file.close();
            if (!file) throw std::runtime_error("cannot write the export file");
        }
        std::filesystem::rename(partial, output);
    } catch (...) {
        sodium_memzero(text.data(), text.size());
        std::error_code ignored;
        std::filesystem::remove(partial, ignored);
        throw;
    }
    sodium_memzero(text.data(), text.size());
    return records.size();
}

}  // namespace ime::unix_service
