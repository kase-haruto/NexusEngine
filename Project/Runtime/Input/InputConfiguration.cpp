#include "InputConfiguration.h"
#include "InputAssets.h"
#include <stdexcept>

namespace NexusEngine {
bool InputConfiguration::IsValid() const noexcept {
    return enhanced && InputAssets::IsValid(*enhanced);
}
InputConfiguration InputConfiguration::Defaults() {
    return {std::make_shared<EnhancedInputDefinition>()};
}
Result<InputConfiguration> InputConfiguration::Load(const std::filesystem::path& file, const std::filesystem::path& assets) {
    std::error_code error;
    const bool exists = std::filesystem::exists(file, error);
    if(error) {
        return std::unexpected(Error(ErrorCategory::Resource, 280, "Cannot inspect Input configuration."));
    }
    if(!exists) {
        return Defaults();
    }
    // 旧version 1は読まない。設定は別AssetへのContext参照だけを保存する。
    return InputAssets::LoadProject(file, assets.empty() ? file.parent_path().parent_path() / "Assets" : assets);
}
Result<void> InputConfiguration::Save(const std::filesystem::path& file) const {
    if(!IsValid()) {
        return std::unexpected(Error(ErrorCategory::Resource, 280, "Invalid Input configuration."));
    }
    std::vector<InputContextReference> references;
    for(const auto& context : enhanced->contexts) {
        references.push_back(context.reference);
    }
    return InputAssets::SaveProject(file, references);
}
InputConfigurationRuntime::InputConfigurationRuntime() {
    Configure(InputConfiguration::Defaults());
}
InputConfigurationRuntime::~InputConfigurationRuntime() = default;
void InputConfigurationRuntime::Configure(InputConfiguration map) {
    if(!map.IsValid()) {
        throw std::invalid_argument("Invalid Input configuration.");
    }
    map_ = std::move(map);
    enhanced_ = std::make_unique<EnhancedInputRuntime>(map_.enhanced);
}
void InputConfigurationRuntime::Advance(const InputFrame& input) noexcept {
    enhanced_->Advance(input);
}
bool InputConfigurationRuntime::AddContext(std::string_view context, int32_t priority) noexcept {
    return enhanced_->AddContext(context, priority);
}
bool InputConfigurationRuntime::RemoveContext(std::string_view context) noexcept {
    return enhanced_->RemoveContext(context);
}
void InputConfigurationRuntime::ClearContexts() noexcept {
    enhanced_->ClearContexts();
}
const NexusEnhancedInputFrameV2& InputConfigurationRuntime::EnhancedFrame3D() const noexcept {
    return enhanced_->EnhancedFrame3D();
}
const NexusEnhancedInputFrameV1& InputConfigurationRuntime::EnhancedFrame() const noexcept {
    return enhanced_->EnhancedFrame();
}
const NexusInputActionsFrameV1& InputConfigurationRuntime::Frame() const noexcept {
    return enhanced_->Frame();
}
////////////////////////////
// パネルから診断を開いた時だけ、評価器に次のframeの収集を要求する
////////////////////////////
const InputDebugFrame* InputConfigurationRuntime::RequestDebugFrame() {
    return enhanced_->RequestDebugFrame();
}
const InputConfiguration& InputConfigurationRuntime::Map() const noexcept {
    return map_;
}
}
