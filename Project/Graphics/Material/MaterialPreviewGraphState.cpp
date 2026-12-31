#include "MaterialPreviewGraphState.h"

namespace NexusEngine {
void MaterialPreviewGraphState::Begin(uint64_t token) noexcept {
    Reset();
    token_ = token;
}

void MaterialPreviewGraphState::Reset() noexcept {
    token_ = 0;
    drewExact_ = false;
    failed_ = false;
    captureArmed_ = false;
    warmup_ = MaterialPreviewGraphResult::Pending;
    captured_ = MaterialPreviewGraphResult::Pending;
}

bool MaterialPreviewGraphState::Active() const noexcept {
    return token_ != 0;
}

uint64_t MaterialPreviewGraphState::Token() const noexcept {
    return token_;
}

void MaterialPreviewGraphState::BeginFrame() noexcept {
    drewExact_ = false;
    failed_ = false;
}

void MaterialPreviewGraphState::NoteFailure() noexcept {
    failed_ = true;
}

void MaterialPreviewGraphState::NoteExactDraw() noexcept {
    drewExact_ = true;
}

void MaterialPreviewGraphState::EndFrame() noexcept {
    if (!Active()) {
        return;
    }
    warmup_ = failed_ ? MaterialPreviewGraphResult::Failed : drewExact_ ?
        MaterialPreviewGraphResult::Ready : MaterialPreviewGraphResult::Pending;
    if (captureArmed_) {
        // Latch the actual capture frame, not the warmup frame or a later camera
        // preview. Missing draw commands also invalidate the readback.
        captured_ = warmup_ == MaterialPreviewGraphResult::Ready ?
            MaterialPreviewGraphResult::Ready : MaterialPreviewGraphResult::Failed;
        captureArmed_ = false;
    }
}

MaterialPreviewGraphResult MaterialPreviewGraphState::Warmup(uint64_t token) const noexcept {
    return token != 0 && token == token_ ? warmup_ : MaterialPreviewGraphResult::Pending;
}

bool MaterialPreviewGraphState::ArmCapture(uint64_t token) noexcept {
    if (Warmup(token) != MaterialPreviewGraphResult::Ready || captureArmed_) {
        return false;
    }
    captured_ = MaterialPreviewGraphResult::Pending;
    captureArmed_ = true;
    return true;
}

MaterialPreviewGraphResult MaterialPreviewGraphState::Captured(uint64_t token) const noexcept {
    return token != 0 && token == token_ ? captured_ : MaterialPreviewGraphResult::Failed;
}
}
