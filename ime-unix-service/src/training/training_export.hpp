#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

struct sqlite3;

namespace ime::unix_service {

// Writes every stored record, decrypted, as the Windows manager's training
// data exchange JSON (format_version 1): pending, excluded and trained ones
// alike. The password is verified first and never written. The file is
// plaintext and private to the user. Returns the number of records written.
std::size_t export_training_data(sqlite3* db, const std::string& password, const std::filesystem::path& output);

}  // namespace ime::unix_service
