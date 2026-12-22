#pragma once

#include <cstdint>
#include <filesystem>

namespace NexusEngine {
    /** \brief プロジェクト共通の起動時バックバッファ数を読み込む。 */
    [[nodiscard]] uint8_t LoadBackBufferCount(const std::filesystem::path& configDirectory);
    [[nodiscard]] bool LoadDisplayVSync(const std::filesystem::path& configDirectory);
}
