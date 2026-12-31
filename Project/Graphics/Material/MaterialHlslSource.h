#pragma once

#include "Foundation/Error/Result.h"
#include <filesystem>
#include <string>

namespace NexusEngine {
// Shared path validation for authored Custom HLSL and its editor-open action.
// Empty/oversized bodies can be opened for repair; the compiler validates their contents.
Result<std::filesystem::path> ResolveMaterialHlslSource(const std::filesystem::path& project,
    const std::filesystem::path& engine, const std::string& reference, bool engineScope = false);
}
