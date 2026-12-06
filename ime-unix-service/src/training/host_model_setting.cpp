#include "host_model_setting.hpp"

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <vector>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <nlohmann/json.hpp>
#include <notify.h>
#endif

namespace ime::unix_service {
namespace fs = std::filesystem;
namespace {
#ifdef __APPLE__
using json = nlohmann::json;
#endif

[[maybe_unused]] std::string trim(std::string text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

}  // namespace

fs::path host_settings_file() {
    const char* home = std::getenv("HOME");
    if (!home || !*home) throw std::runtime_error("HOME is not set");
#ifdef __APPLE__
    const fs::path root = std::getenv("XDG_CONFIG_HOME") ? fs::path(std::getenv("XDG_CONFIG_HOME")) : fs::path(home) / ".config";
    return root / "llavon-ime" / "config.json";
#else
    if (const char* value = std::getenv("LLAVON_IME_CONFIG_PATH"); value && *value) return value;
    const fs::path root = std::getenv("XDG_CONFIG_HOME") ? fs::path(std::getenv("XDG_CONFIG_HOME")) : fs::path(home) / ".config";
    return root / "fcitx5" / "conf" / "llavon-ime.conf";
#endif
}

void write_configured_model_path(const std::optional<std::string>& path, bool notify) {
    const auto config = host_settings_file();
    fs::create_directories(config.parent_path());
    const auto temporary = fs::path(config.string() + ".lora.partial");
#ifdef __APPLE__
    json values = json::object();
    if (fs::is_regular_file(config)) values = json::parse(std::ifstream(config));
    if (!values.is_object()) throw std::runtime_error("invalid input method settings");
    if (path) values["model_path"] = *path;
    else values.erase("model_path");
    { std::ofstream output(temporary, std::ios::trunc); output << values.dump(2) << '\n';
      if (!output) throw std::runtime_error("cannot save input method settings"); }
#else
    std::vector<std::string> lines;
    std::ifstream input(config);
    std::string line;
    while (std::getline(input, line)) {
        if (!line.starts_with("ModelPath=")) lines.push_back(line);
    }
    { std::ofstream output(temporary, std::ios::trunc);
      for (const auto& value : lines) output << value << '\n';
      if (path) {
          std::string escaped;
          for (char ch : *path) {
              if (ch == '\\' || ch == '"') escaped += '\\';
              escaped += ch;
          }
          output << "ModelPath=\"" << escaped << "\"\n";
      }
      if (!output) throw std::runtime_error("cannot save input method settings"); }
#endif
    if (::chmod(temporary.c_str(), 0600) != 0) throw std::runtime_error("cannot protect input method settings");
    fs::rename(temporary, config);
    if (!notify) return;
#ifdef __APPLE__
    (void)::notify_post("org.llavon-ime.lora.model-changed");
#else
    const auto child = ::fork();
    if (child == 0) { ::execlp("fcitx5-remote", "fcitx5-remote", "-r", static_cast<char*>(nullptr)); _exit(127); }
    if (child > 0) { int status; while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {} }
#endif
}

std::string configured_model_path() {
    try {
        std::ifstream input(host_settings_file());
        if (!input) return {};
#ifdef __APPLE__
        return json::parse(input).value("model_path", std::string{});
#else
        std::string line;
        while (std::getline(input, line)) {
            if (!line.starts_with("ModelPath=")) continue;
            auto value = trim(line.substr(std::string("ModelPath=").size()));
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
            std::string unescaped;
            for (std::size_t index = 0; index < value.size(); ++index) {
                if (value[index] == '\\' && index + 1 < value.size()) ++index;
                unescaped += value[index];
            }
            return unescaped;
        }
        return {};
#endif
    } catch (...) { return {}; }
}

bool forget_configured_model_path(const fs::path& model) {
    const auto configured = configured_model_path();
    if (configured.empty()) return false;
    std::error_code error;
    if (fs::path(configured) != model && !fs::equivalent(fs::path(configured), model, error)) return false;
    write_configured_model_path(std::nullopt, false);
    return true;
}

}  // namespace ime::unix_service
