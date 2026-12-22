#pragma once
#include <array>

namespace NexusEngine {
inline constexpr std::array<std::array<float, 4>, 3> kDebugTextColors{{
    {107.f / 255.f, 210.f / 255.f, 1.f, 1.f}, {1.f, 1.f, 0.f, 1.f}, {1.f, 0.f, 0.f, 1.f}
}};
}
