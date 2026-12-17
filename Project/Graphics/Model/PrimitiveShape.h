#pragma once
#include <cstdint>

namespace NexusEngine {
// Asset preserves the existing model-file path. Built-in shapes use unit dimensions.
// 保存済み :primitive/<ID> とレベルの互換性を保つ固定値。再採番しない。
enum class PrimitiveShape : uint32_t { Asset = 0, Cube = 1, Sphere = 2, Plane = 3, Cylinder = 4, Cone = 5, Stairs = 6, Ramp = 7, Tube = 8, DoorFrame = 9, WindowFrame = 10 };
[[nodiscard]] constexpr bool IsValidPrimitiveShape(PrimitiveShape shape) noexcept {
    return shape >= PrimitiveShape::Asset && shape <= PrimitiveShape::WindowFrame;
}
}
