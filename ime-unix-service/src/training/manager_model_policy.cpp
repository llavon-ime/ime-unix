#include "manager_model_policy.hpp"
#include "host_model_setting.hpp"

#include <cstdlib>
#include <fstream>
#include <unistd.h>
#include <nlohmann/json.hpp>

namespace ime::unix_service::manager {
namespace fs = std::filesystem;
using json = nlohmann::json;
namespace {
bool has_pinned_trainer_stamp(const fs::path& executable) {
    try {
        return json::parse(std::ifstream(executable.parent_path() / "trainer-release.json")).at("commit")
               == LLAVON_IME_LORA_PINNED_COMMIT;
    } catch (...) { return false; }
}

bool has_trainer_libraries(const fs::path& directory, int depth = 0) {
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(directory, error)) {
        const auto name = entry.path().filename().string();
        if (name.ends_with(".so") || name.find(".so.") != std::string::npos || name.ends_with(".dylib")) return true;
        if (depth < 3 && entry.is_directory() && has_trainer_libraries(entry.path(), depth + 1)) return true;
    }
    return false;
}

bool trainer_usable(const fs::path& executable) {
    return fs::is_regular_file(executable) && has_pinned_trainer_stamp(executable) &&
           has_trainer_libraries(executable.parent_path());
}
}  // namespace

std::string configured_model_path() { return ime::unix_service::configured_model_path(); }

void use_model(const fs::path& path) { ime::unix_service::write_configured_model_path(path.string(), true); }
void use_base_model() { ime::unix_service::write_configured_model_path(std::nullopt, true); }

fs::path trainer_path(const fs::path& state) {
    if (const char* override = std::getenv("LLAVON_IME_LORA_CLI_PATH"); override && *override)
        return fs::absolute(override);
    const auto managed = state / "tools" / "lora" / "llavon-lora";
    const auto system = fs::path(LLAVON_IME_INSTALLED_LORA_TRAINER_PATH);
    if (trainer_usable(managed)) return managed;
    if (trainer_usable(system)) return system;
    return fs::is_regular_file(managed) ? managed : system;
}

bool trainer_ready(const fs::path& executable, const fs::path& state) {
    if (!fs::is_regular_file(executable) || ::access(executable.c_str(), X_OK) != 0) return false;
    const auto managed = state / "tools" / "lora" / "llavon-lora";
    const auto system = fs::path(LLAVON_IME_INSTALLED_LORA_TRAINER_PATH);
    if (executable != managed && executable != system) return true;
    return trainer_usable(executable);
}
}  // namespace ime::unix_service::manager
