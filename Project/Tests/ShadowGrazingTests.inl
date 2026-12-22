namespace {
void PerspectiveRayTracedShadowTest() {
    Fixture test(false);
    if (!test.shadows.capabilities.SupportsRayTracing()) {
        std::cout << "SKIP: hardware DXR not supported.\n";
        return;
    }
    Check(test.queue.WaitForIdle());
    test.mesh.Shutdown();
    test.CreateMesh(false, true);
    ShadowSettings settings;
    settings.mode = ShadowMode::RayTracing;
    const auto projection = MakePerspectiveFovMatrix(1.0472f, 2.5f, .1f, 350.f);
    size_t falseShadow = 0;
    const auto receiverWorld = [](float distance) {
        return MakeAffineMatrix({45.f, 60.f, 1.f}, Quaternion::FromEulerRadians({1.27f, 0.f, .08f}),
            {0.f, 0.f, distance});
    };
    for (const auto distance : {55.f, 100.f, 190.f}) {
        const auto world = receiverWorld(distance);
        const std::array<float, 3> front{-world.At(2,0), -world.At(2,1), -world.At(2,2)};
        for (const auto slope : {0.f, 0.996f}) {
            const std::array<float, 3> light{front[0] + slope * world.At(0,0)/45.f,
                front[1] + slope * world.At(0,1)/45.f, front[2] + slope * world.At(0,2)/45.f};
            const auto pixels = test.Frame(settings, 0, world, 160, light, projection);
            Require(test.shadows.GetStatistics().technique == ShadowTechnique::RayTracing,
                "Perspective test fell back to ShadowMap.");
            const auto count = std::count_if(pixels.begin(), pixels.end(), [](float p) { return p < .99f; });
            std::cout << "DXR plane at " << distance << " slope " << slope << ": " << count << " false shadow pixels\n";
            falseShadow += static_cast<size_t>(count);
        }
    }
    // Match the high, translated overview camera of a blockout scene and drive the
    // light with the actual SkyAtmosphere code instead of a hand-pinned sun vector.
    const auto cameraWorld = MakeAffineMatrix(Vector3::One(), Quaternion{.5f, 0.f, 0.f, .8660254f},
        {46.f, 69.f, -36.f});
    const auto view = TryInverse(cameraWorld);
    Require(view.has_value(), "Overview camera was not invertible.");
    const auto editorProjection = MakePerspectiveFovMatrix(1.0472f, 2.5f, .05f, 100000.f);
    const auto viewProjection = Multiply(*view, editorProjection);
    const auto floor = MakeAffineMatrix({58.f, 19.f, 1.f},
        Quaternion::FromEulerRadians({1.5707963f, 0.f, 0.f}), {46.f, 0.f, 0.f});
    AtmosphereSettings sky;
    for (const auto timeOfDay : {6.2f, 7.f, 12.f, 17.f, 17.8f}) {
        sky.timeOfDay = timeOfDay;
        const auto pixels = test.Frame(settings, 0, floor, 160, sky.SunDirection(), viewProjection);
        Require(test.shadows.GetStatistics().technique == ShadowTechnique::RayTracing,
            "Sky perspective test fell back to ShadowMap.");
        const auto count = std::count_if(pixels.begin(), pixels.end(), [](float p) { return p < .99f; });
        std::cout << "DXR sky at " << timeOfDay << ": " << count << " false shadow pixels\n";
        falseShadow += static_cast<size_t>(count);
    }
    Check(test.queue.WaitForIdle());
    test.mesh.Shutdown();
    test.CreateMesh();
    const auto world = receiverWorld(100.f);
    Visibility(test.Frame(settings, 0, world, 160,
        {-world.At(2,0), -world.At(2,1), -world.At(2,2)}, projection));
    test.Validate();
    Require(falseShadow == 0, "An unoccluded plane has spurious perspective DXR shadow pixels.");
}

void ShadowGrazingTests(bool warp)
{
    Fixture test(warp);
    Check(test.queue.WaitForIdle());
    test.mesh.Shutdown();
    test.CreateMesh(false, true);
    ShadowSettings settings;
    settings.mode = ShadowMode::ShadowMap;
    settings.shadowMapExtent = 2;
    settings.shadowMapResolution = 256;

    // 遮蔽物のない平面は、太陽の高度・方位やPCFの位相によらず照らされる。
    // 深度Biasを増やして影を消す修正を防ぐため、既定Biasで実GPUのMaskを検証する。
    for(const auto direction : {std::array<float, 3>{1, 0, -.05f},
        std::array<float, 3>{-1, .3f, -.1f}, std::array<float, 3>{.3f, 1, -.2f}})
    {
        const auto pixels = test.Frame(settings, 0, {}, 64, direction);
        float minimum = 1;
        for(uint32_t y = 0; y < 64; ++y)
        {
            for(uint32_t x = 0; x < 64; ++x)
            {
                minimum = (std::min)(minimum, pixels[y * 64 + x]);
            }
        }
        std::cout << "Grazing shadow minimum visibility: " << minimum << '\n';
        Require(minimum > .99f, "Unoccluded plane has grazing-angle shadow stripes.");
    }

    // 同じ補正でも、実際の遮蔽物による影は残さなければならない。
    Check(test.queue.WaitForIdle());
    test.mesh.Shutdown();
    test.CreateMesh();
    Visibility(test.Frame(settings));
    test.Validate();
    std::cout << "PASS: grazing-angle receiver has no self-shadow stripes; caster shadow retained.\n";
}
}
