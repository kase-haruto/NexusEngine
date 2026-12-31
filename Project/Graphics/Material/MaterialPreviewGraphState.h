#pragma once

#include <cstdint>

namespace NexusEngine {
enum class MaterialPreviewGraphResult { Pending, Ready, Failed };

// A preview draw and its capture frame must both use the exact graph. This state
// is dormant for Main rendering and is independent of GPU resource ownership.
class MaterialPreviewGraphState final {
public:
    void Begin(uint64_t token) noexcept;
    void Reset() noexcept;
    bool Active() const noexcept;
    uint64_t Token() const noexcept;
    void BeginFrame() noexcept;
    void NoteFailure() noexcept;
    void NoteExactDraw() noexcept;
    void EndFrame() noexcept;
    MaterialPreviewGraphResult Warmup(uint64_t token) const noexcept;
    bool ArmCapture(uint64_t token) noexcept;
    MaterialPreviewGraphResult Captured(uint64_t token) const noexcept;
private:
    uint64_t token_ = 0;
    bool drewExact_ = false, failed_ = false, captureArmed_ = false;
    MaterialPreviewGraphResult warmup_ = MaterialPreviewGraphResult::Pending;
    MaterialPreviewGraphResult captured_ = MaterialPreviewGraphResult::Pending;
};
}
