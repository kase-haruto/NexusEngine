#pragma once
#include "GameDebug.h"
#include <array>
#include <cstring>
#include <optional>
#include <string_view>

namespace NexusGame {
enum class DebugLevel : uint32_t { Info, Warning, Error };

class Debug final {
public:
    using Color = std::array<float, 4>;
    explicit Debug(const NexusGameServicesContextV1& context) noexcept : api_(context.api),
        client_(context.abiVersion == 1 && context.structSize == sizeof(context) ? context.client : 0) {}

    NexusGameStatus ViewportText(DebugLevel level, std::string_view text, float duration = 2.f,
        std::optional<Color> color = {}) const noexcept {
        if (text.empty() || text.size() > NEXUS_DEBUG_VIEWPORT_TEXT_LIMIT || text.find('\0') != text.npos)
            return NEXUS_GAME_INVALID_ARGUMENT;
        const NexusDebugRequestV1 request{NEXUS_DEBUG_VIEWPORT_TEXT, static_cast<uint32_t>(level), duration, 0};
        NexusDebugTextV1 options{};
        if (color) {
            options.hasColor = 1;
            for (size_t i = 0; i < 4; ++i) options.color[i] = (*color)[i];
        }
        constexpr size_t prefix = sizeof(request) + sizeof(options);
        std::array<uint8_t, prefix + NEXUS_DEBUG_VIEWPORT_TEXT_LIMIT> bytes;
        std::memcpy(bytes.data(), &request, sizeof(request));
        std::memcpy(bytes.data() + sizeof(request), &options, sizeof(options));
        std::memcpy(bytes.data() + prefix, text.data(), text.size());
        return Invoke(bytes.data(), static_cast<uint32_t>(prefix + text.size()));
    }
    NexusGameStatus ViewportInfo(std::string_view text, float duration = 2.f,
        std::optional<Color> color = {}) const noexcept { return ViewportText(DebugLevel::Info, text, duration, color); }
    NexusGameStatus ViewportWarning(std::string_view text, float duration = 2.f,
        std::optional<Color> color = {}) const noexcept { return ViewportText(DebugLevel::Warning, text, duration, color); }
    NexusGameStatus ViewportError(std::string_view text, float duration = 2.f,
        std::optional<Color> color = {}) const noexcept { return ViewportText(DebugLevel::Error, text, duration, color); }
    NexusGameStatus Clear() const noexcept {
        const NexusDebugRequestV1 request{3, 0, 0.f, 0};
        return Invoke(reinterpret_cast<const uint8_t*>(&request), sizeof(request));
    }
private:
    NexusGameStatus Invoke(const uint8_t* bytes, uint32_t size) const noexcept {
        if (!client_ || !api_.invoke) return NEXUS_GAME_INVALID_HANDLE;
        constexpr char command[] = NEXUS_DEBUG_COMMAND;
        uint32_t written = 0;
        return api_.invoke(client_, {command, sizeof(command) - 1}, NEXUS_DEBUG_PROTOCOL_VERSION,
            {}, {bytes, size}, nullptr, 0, &written);
    }
    NexusGameServicesApiV1 api_{};
    uint64_t client_ = 0;
};
}
