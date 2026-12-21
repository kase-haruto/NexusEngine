#include "DisplaySettings.h"

#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>

namespace NexusEngine {
    namespace {
        std::string ReadDisplayValue(const std::filesystem::path& configDirectory, std::string_view name) {
            std::ifstream file(configDirectory / "Display.settings");
            std::string result;
            std::string line;
            while (std::getline(file, line)) {
                std::istringstream stream(line);
                std::string key;
                if (stream >> key && key == name) {
                    // 最後の設定を採用し、値の後に余分な文字があれば無効とする。
                    std::string value;
                    result.clear();
                    if (stream >> std::quoted(value) && (stream >> std::ws).eof()) {
                        result = value;
                    }
                }
            }
            return result;
        }
    }

    uint8_t LoadBackBufferCount(const std::filesystem::path& configDirectory) {
        return ReadDisplayValue(configDirectory, "backBufferCount") == "3" ? 3 : 2;
    }

    bool LoadDisplayVSync(const std::filesystem::path& configDirectory) {
        return ReadDisplayValue(configDirectory, "enableVSync") != "false";
    }
}
