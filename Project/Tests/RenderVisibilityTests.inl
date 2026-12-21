#pragma once
#include "Graphics/Renderer/RenderVisibility.h"

namespace NexusEngine::Tests {
    template <typename Check>
    void RunRenderVisibilityTests(Check require) {
        const auto box = [](std::array<double, 3> min, std::array<double, 3> max) {
            return RenderBounds{min, max};
        };
        const RenderFrustum identity(Matrix4x4::Identity());
        const auto center = box({-.5, -.5, .1}, {.5, .5, .9});
        require(!identity.IsOutside(center), "D3D identity clip volume rejected interior geometry.");
        require(identity.IsOutside(box({-2, -.1, .1}, {-1.1, .1, .2})), "D3D left clip plane failed.");
        require(identity.IsOutside(box({1.1, -.1, .1}, {2, .1, .2})), "D3D right clip plane failed.");
        require(identity.IsOutside(box({-.1, -2, .1}, {.1, -1.1, .2})), "D3D bottom clip plane failed.");
        require(identity.IsOutside(box({-.1, 1.1, .1}, {.1, 2, .2})), "D3D top clip plane failed.");
        require(identity.IsOutside(box({-.1, -.1, -.2}, {.1, .1, -.1})), "D3D near plane incorrectly allowed negative Z.");
        require(identity.IsOutside(box({-.1, -.1, 1.1}, {.1, .1, 1.3})), "D3D far clip plane failed.");
        require(!identity.IsOutside(box({1.0, 0, .4}, {1.1, .1, .6})), "Exactly touching the frustum must remain visible.");
        require(!identity.IsOutside({}), "Missing metadata must not drop render items.");
        Matrix4x4 invalid;
        invalid.elements.fill(0);
        require(!RenderFrustum(invalid).IsOutside(center), "Degenerate frustum must not drop render items.");

        // Scene transform uses row vectors, including negative scale and affine shear.
        auto transform = MakeTranslationMatrix({1, 0, .3f});
        transform.At(0, 0) = -2.f;
        transform.At(1, 0) = 3.f;
        transform.At(1, 1) = .25f;
        const auto transformed = box({-1,-1,0},{1,1,1}).ToWorld(transform);
        require(transformed.IsValid() && transformed.min[0] <= -4 && transformed.max[0] >= 6 &&
            transformed.min[1] <= -.25 && transformed.max[1] >= .25, "Transformed bounds contracted under reflection/shear.");
        transform.At(2, 3) = .1f;
        require(!center.ToWorld(transform).IsValid(), "Projective object transform must fail open.");

        const auto longBounds = box({4,-.2,.1},{20,.2,.3});
        require(ClassifyRenderBounds(longBounds, identity, {0,0,0}, false, 5) == RenderRejectReason::Visible,
            "Distance must use the nearest bounds point, not the center.");
        require(ClassifyRenderBounds(longBounds, identity, {0,0,0}, false, 3) == RenderRejectReason::Distance,
            "Opt-in distance limit did not reject the outlying object.");
        require(ClassifyRenderBounds(longBounds, identity, {0,0,0}, false, 0) == RenderRejectReason::Visible,
            "The unlimited default must not reject distant geometry.");
        const auto perspective = MakePerspectiveFovMatrix(1.f, 1.f, .1f, 100.f);
        require(!RenderFrustum(perspective).IsOutside(box({-.1,-.1,1},{.1,.1,2})), "Positive-Z perspective test failed.");
        require(RenderFrustum(perspective).IsOutside(box({-.1,-.1,-2},{.1,.1,-1})), "Object behind perspective camera passed.");

        // A directional light can see the caster even when the camera cannot see it.
        const auto offCameraCaster = box({2.8, -.2, .2}, {3.2, .2, .7});
        require(identity.IsOutside(offCameraCaster), "Fixture must actually be camera-culled.");
        const RenderFrustum light(MakeTranslationMatrix({-3,0,0}));
        require(!light.IsOutside(offCameraCaster), "A camera reject must not suppress an in-range light-space caster.");
        require(light.IsOutside(center), "Out-of-light-volume caster survived the light test.");
    }
}
