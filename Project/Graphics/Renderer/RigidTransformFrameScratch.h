#pragma once

#include "Foundation/Math/Matrix4x4.h"

namespace NexusEngine::RigidTransformFrameScratch {

// Scratch belongs to one synchronous Render() call and one view. A slot belongs
// to one flattened live object+node, with one sampled node pose and object world.
// Material, projection, camera/light visibility, deformation and GPU resources
// are deliberately not cached. Skinned mesh world is NOT this rigid matrix.
struct Node {
    Matrix4x4 world;
    std::optional<Matrix4x4> inverse;
    bool hasWorld = false;
    bool hasInverseResult = false;

    [[nodiscard]] const Matrix4x4& World(const Matrix4x4& local, const Matrix4x4& instance) noexcept {
        if (!hasWorld) {
            world = Multiply(local, instance);
            hasWorld = true;
        }
        return world;
    }
    [[nodiscard]] const std::optional<Matrix4x4>& Inverse(const Matrix4x4& local,
        const Matrix4x4& instance) noexcept {
        if (!hasInverseResult) {
            inverse = TryInverse(World(local,instance));
            hasInverseResult = true; // nullopt is also authoritative.
        }
        return inverse;
    }
};

} // namespace NexusEngine::RigidTransformTrial
