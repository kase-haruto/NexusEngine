#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

#include "Foundation/Math/Matrix4x4.h"

namespace NexusEngine {
    // Empty denotes missing or uncertain geometry. All visibility tests fail open in that case.
    struct RenderBounds {
        static constexpr double invalid = std::numeric_limits<double>::infinity();
        std::array<double, 3> min {invalid, invalid, invalid};
        std::array<double, 3> max {-invalid, -invalid, -invalid};

        [[nodiscard]] bool IsValid() const noexcept {
            for (size_t i = 0; i < min.size(); ++i)
                if (!std::isfinite(min[i]) || !std::isfinite(max[i]) || min[i] > max[i]) return false;
            return true;
        }

        void Include(const std::array<double, 3>& p) noexcept {
            for (size_t i = 0; i < min.size(); ++i) {
                min[i] = (std::min)(min[i], p[i]);
                max[i] = (std::max)(max[i], p[i]);
            }
        }

        void Include(const RenderBounds& bounds) noexcept {
            Include(bounds.min);
            Include(bounds.max);
        }

        [[nodiscard]] RenderBounds ToWorld(const Matrix4x4& world) const noexcept {
            if (!IsValid() || world.At(0,3) != 0 || world.At(1,3) != 0 ||
                world.At(2,3) != 0 || world.At(3,3) != 1) return {};
            RenderBounds transformed;
            for (size_t column = 0; column < min.size(); ++column) {
                double lower = world.At(3, column), upper = lower, magnitude = std::abs(lower);
                for (size_t row = 0; row < min.size(); ++row) {
                    const double a = min[row] * world.At(row, column), b = max[row] * world.At(row, column);
                    if (!std::isfinite(a) || !std::isfinite(b)) return {};
                    lower += (std::min)(a, b);
                    upper += (std::max)(a, b);
                    magnitude += (std::max)(std::abs(a), std::abs(b));
                }
                // GPU positions use float matrix products; account for cancellation around the edge.
                const double margin = (std::max)(0.00001, 16.0 * std::numeric_limits<float>::epsilon() * magnitude);
                transformed.min[column] = lower - margin;
                transformed.max[column] = upper + margin;
            }
            return transformed;
        }
    };

    class RenderFrustum {
    public:
        explicit RenderFrustum(const Matrix4x4& viewProjection) noexcept {
            // Row vectors, D3D clip region: -w <= x,y <= w and 0 <= z <= w.
            for (size_t i = 0; i < 4; ++i) {
                const double w = viewProjection.At(i, 3), x = viewProjection.At(i, 0);
                const double y = viewProjection.At(i, 1), z = viewProjection.At(i, 2);
                planes_[0][i] = w + x; planes_[1][i] = w - x;
                planes_[2][i] = w + y; planes_[3][i] = w - y;
                planes_[4][i] = z;     planes_[5][i] = w - z;
            }
            valid_ = true;
            for (const auto& plane : planes_) {
                const double normal = std::hypot(plane[0], plane[1], plane[2]);
                if (!std::isfinite(plane[3]) || !std::isfinite(normal) || normal == 0) {
                    valid_ = false;
                    break;
                }
            }
        }

        [[nodiscard]] bool IsOutside(const RenderBounds& b) const noexcept {
            if (!valid_ || !b.IsValid()) return false;
            for (const auto& plane : planes_) {
                double distance = plane[3], magnitude = std::abs(plane[3]);
                for (size_t i = 0; i < 3; ++i) {
                    const double term = plane[i] * (plane[i] >= 0 ? b.max[i] : b.min[i]);
                    distance += term;
                    magnitude += std::abs(term);
                }
                const double margin = 16.0 * std::numeric_limits<float>::epsilon() * magnitude;
                if (distance < -margin) return true;
            }
            return false;
        }

    private:
        std::array<std::array<double, 4>, 6> planes_{};
        bool valid_ = false;
    };

    enum class RenderRejectReason : uint8_t { Visible, Frustum, Distance };

    [[nodiscard]] inline RenderRejectReason ClassifyRenderBounds(const RenderBounds& bounds,
        const RenderFrustum& frustum, const std::array<float, 3>& camera, bool cullFrustum,
        float maxDistance = 0) noexcept {
        if (!bounds.IsValid()) return RenderRejectReason::Visible;
        if (std::isfinite(maxDistance) && maxDistance > 0) {
            double closestSquared = 0;
            for (size_t i = 0; i < 3; ++i) {
                if (!std::isfinite(camera[i])) return RenderRejectReason::Visible;
                const double delta = (std::max)({0.0, bounds.min[i] - camera[i], camera[i] - bounds.max[i]});
                closestSquared += delta * delta;
            }
            if (closestSquared > double(maxDistance) * maxDistance) return RenderRejectReason::Distance;
        }
        if (cullFrustum && frustum.IsOutside(bounds)) return RenderRejectReason::Frustum;
        return RenderRejectReason::Visible;
    }

    struct RenderVisibilitySettings {
        bool frustum = true;
        bool showBounds = false;
        float maxDistance = 0; // No finite default. Distance only affects the camera's visible surface.
    };

    struct RenderVisibilityStatistics {
        uint64_t candidates = 0, visible = 0, submitted = 0;
        uint64_t frustumRejected = 0, distanceRejected = 0, withoutBounds = 0;
        uint64_t drawCommands = 0, meshDispatches = 0, submittedTriangles = 0;
    };
}
