#include "EditorSettings.h"
#include "Runtime/Application/DisplaySettings.h"
#include "Runtime/Project/ProjectSerializer.h"
#include "Platform/FileSystem/AtomicFile.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string_view>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace NexusEngine {
namespace {
using Values = std::map<std::string, std::string>;
Values Read(std::istream& file, const bool displayRules = false) {
    Values values;
    std::string line, key, value;
    while(std::getline(file, line)) {
        std::istringstream stream(line);
        if (!(stream >> key)) {
            continue;
        }
        if (displayRules && (key == "backBufferCount" || key == "enableVSync")) {
            // 起動時Readerと同様、最後の行を使い、値の欠落や末尾の余分な文字は既定値扱いにする。
            if (!(stream >> std::quoted(value) && (stream >> std::ws).eof())) {
                value.clear();
            }
            values[key] = value;
        } else if (stream >> std::quoted(value)) {
            values[key] = value;
        }
    }
    return values;
}
Values Read(const std::filesystem::path& path) {
    std::ifstream file(path);
    return Read(file);
}
bool Write(const std::filesystem::path& path, const Values& values) {
    // 同じvolumeへ書いてから置換し、書込み途中の設定を次回起動で読まない。
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if(error) return false;
    auto temp = path; temp += ".tmp";
    std::ofstream file(temp, std::ios::trunc | std::ios::binary);
    for(const auto& [key, value] : values) file << key << ' ' << std::quoted(value) << '\n';
    file.close();
    if(!file) return false;
    return MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
float Number(const Values& values, const char* key, float fallback, float low, float high) {
    auto it = values.find(key);
    if(it == values.end()) return fallback;
    try { float value = std::stof(it->second); return std::isfinite(value) ? std::clamp(value, low, high) : fallback; }
    catch(...) { return fallback; }
}
void String(const Values& values, const char* key, std::string& output) {
    if(auto it = values.find(key); it != values.end()) output = it->second;
}
}
void EditorSettingsStore::Load(const std::filesystem::path& root, const ProjectContext* context) {
    user = User{}; editor = Editor{}; project = Project{};
    projectDirectory_ = context ? context->Config() : root / "Config";
    descriptorFile_ = context ? context->File() : std::filesystem::path{};
    projectId_ = context ? context->Descriptor().projectId : std::string{};
    wchar_t* local = nullptr; size_t count = 0;
    _wdupenv_s(&local, &count, L"LOCALAPPDATA");
    userDirectory_ = (local ? std::filesystem::path(local) : std::filesystem::temp_directory_path()) / L"NexusEngine/Editor";
    std::free(local);
    // 起動時とEditor表示で同じ共有設定Readerを使う。未作成のEditorテスト用Rootでは既定値を維持する。
    if(auto shared = LoadProjectSettings(root, context)) project = std::move(*shared);
    editor.tripleBuffering = LoadBackBufferCount(projectDirectory_) == 3;
    editor.displayVSync = LoadDisplayVSync(projectDirectory_);
    const auto e = Read(projectDirectory_ / "Editor.settings");
    String(e, "giMode", editor.giMode);
    if(const auto it = e.find("rayQualityPreset"); it != e.end())
        editor.rayQualityPreset = EditorRayQuality::Decode(it->second);
    if(editor.giMode != "DDGI" && editor.giMode != "RTGI" && editor.giMode != "Baked") editor.giMode = "Off";
    if(e.contains("grid")) editor.grid = e.at("grid") == "true";
    if(e.contains("gizmo")) editor.gizmo = e.at("gizmo") == "true";
    if(e.contains("viewport")) editor.viewport = e.at("viewport") == "true";
    if(auto it = e.find("experimentalShadowDrawConstantVaReuse"); it != e.end())
        editor.experimentalShadowDrawConstantVaReuse = it->second == "true";
    if(auto it = e.find("experimentalMeshletBindingReuse"); it != e.end())
        editor.experimentalMeshletBindingReuse = it->second == "true";
    if(auto it = e.find("experimentalRetainedRenderPreparation"); it != e.end())
        editor.experimentalRetainedRenderPreparation = it->second == "true";
    const auto u = Read(userDirectory_ / "User.settings");
    auto& terminal = user.terminal;
    terminal.shell = static_cast<TerminalShell>(static_cast<int>(Number(u, "terminal.shell", 0, 0, 3)));
    String(u, "terminal.directory", terminal.directory);
    terminal.font = static_cast<int>(Number(u, "terminal.font", 0, 0, 1));
    terminal.fontSize = Number(u, "terminal.fontSize", 16, 10, 32);
    terminal.lineSpacing = Number(u, "terminal.lineSpacing", 2, 0, 12);
    terminal.cursor = static_cast<int>(Number(u, "terminal.cursor", 0, 0, 3));
    terminal.scrollback = static_cast<int>(Number(u, "terminal.scrollback", 3000, 0, 20000));
    terminal.palette = static_cast<int>(Number(u, "terminal.palette", 0, 0, 1));
    terminal.blink = !u.contains("terminal.blink") || u.at("terminal.blink") == "true";
    terminal.followOutput = !u.contains("terminal.followOutput") || u.at("terminal.followOutput") == "true";
    terminal.showBranch = !u.contains("terminal.showBranch") || u.at("terminal.showBranch") == "true";
    String(u, "language", user.language); String(u, "theme", user.theme);
    String(u, "workspace", user.workspace);
    if(user.workspace != "Lighting" && user.workspace != "Animation") user.workspace = "General";
    if(user.language != "ja") user.language = "en";
    if(user.theme != "Light") user.theme = "Dark";
    user.fontSize = Number(u, "fontSize", 18, 10, 40);
    user.uiScale = Number(u, "uiScale", 1, 0.5f, 3);
    if(u.contains("autoSaveLayout")) user.autoSaveLayout = u.at("autoSaveLayout") == "true";
    for(const auto& [key, value] : u) if(key.starts_with("panel.")) user.panels[key.substr(6)] = value == "true";

    // セクションのIDは拡張機能が定義するため、未登録のIDも個人設定として保持する。
    // 2つの有限な数値だけを受け入れ、設定ファイルが壊れていてもUI座標へ非数を渡さない。
    constexpr std::string_view offsetPrefix = "toolbar.offset.";
    for(const auto& [key, value] : u) {
        if(!key.starts_with(offsetPrefix) || key.size() == offsetPrefix.size()) {
            continue;
        }
        ToolbarOffset offset{};
        std::istringstream stream(value);
        if(!(stream >> offset[0] >> offset[1]) || !IsValidToolbarOffset(offset)) {
            continue;
        }
        stream >> std::ws;
        if(!stream.eof()) {
            continue;
        }
        const auto normalized = ClampToolbarOffset(offset);
        if(normalized != ToolbarOffset{}) {
            user.toolbarOffsets[key.substr(offsetPrefix.size())] = normalized;
        }
    }
    for(size_t index = 0; index < 256; ++index) {
        const auto found = u.find("component.favorite." + std::to_string(index));
        if(found != u.end() && !found->second.empty() && found->second.size() <= 512 &&
            std::ranges::find(user.componentFavorites, found->second) == user.componentFavorites.end()) {
            user.componentFavorites.push_back(found->second);
        }
    }
    for(const auto& [key, value] : u) {
        if (key.starts_with("contentBrowser.") && value.size() <= (key.ends_with(".library") ? 16777216 : 262144)) {
            user.contentBrowser[key.substr(15)] = value;
        }
    }
    user.recentLevels.clear();
    constexpr std::string_view placementPrefix = "toolbar.placement.";
    for(const auto& [key,value] : u) if(key.starts_with(placementPrefix) && key.size() > placementPrefix.size()) {
        ToolbarPlacement placement{};
        std::istringstream stream(value);
        if(!(stream >> placement[0] >> placement[1] >> placement[2]) || !IsValidToolbarPlacement(placement)) continue;
        stream >> std::ws;
        if(stream.eof()) user.toolbarPlacements[key.substr(placementPrefix.size())] = placement;
    }
    for(size_t i = 0; i < 10; ++i) {
        auto it = u.find("recent." + std::to_string(i));
        if(it != u.end() && !it->second.empty()) user.recentLevels.push_back(it->second);
    }
}
bool EditorSettingsStore::SaveUser() const {
    Values values {{"language", user.language}, {"theme", user.theme}, {"workspace", user.workspace}, {"fontSize", std::to_string(user.fontSize)},
        {"uiScale", std::to_string(user.uiScale)}, {"autoSaveLayout", user.autoSaveLayout ? "true" : "false"}};
    const auto& terminal = user.terminal;
    values["terminal.shell"] = std::to_string(static_cast<int>(terminal.shell));
    values["terminal.directory"] = terminal.directory;
    values["terminal.font"] = std::to_string(terminal.font);
    values["terminal.fontSize"] = std::to_string(terminal.fontSize);
    values["terminal.lineSpacing"] = std::to_string(terminal.lineSpacing);
    values["terminal.cursor"] = std::to_string(terminal.cursor);
    values["terminal.scrollback"] = std::to_string(terminal.scrollback);
    values["terminal.palette"] = std::to_string(terminal.palette);
    values["terminal.blink"] = terminal.blink ? "true" : "false";
    values["terminal.followOutput"] = terminal.followOutput ? "true" : "false";
    values["terminal.showBranch"] = terminal.showBranch ? "true" : "false";
    for(size_t index = 0; index < std::min<size_t>(user.componentFavorites.size(), 256); ++index) {
        values["component.favorite." + std::to_string(index)] = user.componentFavorites[index];
    }
    for(const auto& [key, value] : user.contentBrowser) {
        values["contentBrowser." + key] = value;
    }
    for(const auto& [key, open] : user.panels) values["panel." + key] = open ? "true" : "false";
    for(size_t i = 0; i < std::min<size_t>(user.recentLevels.size(), 10); ++i) values["recent." + std::to_string(i)] = user.recentLevels[i];

    // 初期位置と不正値は書き込まない。リセットした項目は次回起動でも初期位置になる。
    for(const auto& [id, offset] : user.toolbarOffsets) {
        if(id.empty() || !IsValidToolbarOffset(offset)) {
            continue;
        }
        const auto normalized = ClampToolbarOffset(offset);
        if(normalized == ToolbarOffset{}) {
            continue;
        }
        values["toolbar.offset." + id] = std::to_string(normalized[0]) + " " + std::to_string(normalized[1]);
    }
    for(const auto& [id,value] : user.toolbarPlacements) if(!id.empty() && IsValidToolbarPlacement(value))
        values["toolbar.placement."+id] = std::to_string(value[0])+" "+std::to_string(value[1])+" "+std::to_string(value[2]);
    return Write(userDirectory_ / "User.settings", values);
}
bool EditorSettingsStore::SaveProject() const {
    if(!descriptorFile_.empty()) {
        // 再読込してから編集項目だけを書き換え、Engine要求等の外部変更を保持する。
        return WithFileLock(descriptorFile_, [&]() -> Result<void> {
            auto descriptor = ProjectSerializer::Load(descriptorFile_);
            if(!descriptor) return std::unexpected(descriptor.error());
            if(descriptor->projectId != projectId_) return std::unexpected(Error(ErrorCategory::FileSystem, 161, "Project identity changed."));
            descriptor->name = project.name; descriptor->paths.assets = project.assetPath; descriptor->startupLevel = project.startupLevel;
            auto resolved = ProjectContext::Resolve(descriptorFile_, *descriptor);
            if(!resolved) return std::unexpected(resolved.error());
            return ProjectSerializer::Save(descriptorFile_, *descriptor);
        }).has_value();
    }
    return Write(projectDirectory_ / "Project.settings", {{"name", project.name}, {"startupLevel", project.startupLevel}, {"assetPath", project.assetPath}});
}
bool EditorSettingsStore::SaveEditor() const {
    Values values{{"grid", editor.grid ? "true" : "false"},
        {"gizmo", editor.gizmo ? "true" : "false"}, {"viewport", editor.viewport ? "true" : "false"}, {"giMode", editor.giMode},
        {"experimentalShadowDrawConstantVaReuse", editor.experimentalShadowDrawConstantVaReuse ? "true" : "false"},
        {"experimentalMeshletBindingReuse", editor.experimentalMeshletBindingReuse ? "true" : "false"},
        {"experimentalRetainedRenderPreparation", editor.experimentalRetainedRenderPreparation ? "true" : "false"}};
    if(auto preset = editor.rayQualityPreset.Encode(); !preset.empty()) values.emplace("rayQualityPreset", std::move(preset));
    return Write(projectDirectory_ / "Editor.settings", values);
}
namespace {
bool SaveDisplaySetting(const std::filesystem::path& directory, const char* key,
    const char* requested, const char* defaultValue) {
    const auto file = directory / "Display.settings";
    return WithFileLock(file, [&]() -> Result<void> {
        // 他の表示設定を保持するため、更新直前に共有ファイルを再読込する。
        std::error_code error;
        const bool exists = std::filesystem::exists(file, error);
        if (error) {
            return std::unexpected(Error(ErrorCategory::FileSystem, 162, "Cannot inspect display settings."));
        }
        Values settings;
        if (exists) {
            std::ifstream input(file);
            if (!input) {
                return std::unexpected(Error(ErrorCategory::FileSystem, 162, "Cannot open display settings."));
            }
            settings = Read(input, true);
            if (input.bad() || !input.eof()) {
                return std::unexpected(Error(ErrorCategory::FileSystem, 162, "Cannot read display settings."));
            }
        }
        const auto current = settings.find(key);
        const std::string_view stored = current == settings.end() ? std::string_view(defaultValue) : current->second;
        if (stored == requested) {
            return {};
        }
        settings.insert_or_assign(key, requested);
        if (!Write(file, settings)) {
            return std::unexpected(Error(ErrorCategory::FileSystem, 162, "Cannot write display settings."));
        }
        return {};
    }).has_value();
}
}
bool EditorSettingsStore::SetTripleBuffering(const bool enabled) {
    if (editor.tripleBuffering == enabled) {
        return true;
    }
    if (!SaveDisplaySetting(projectDirectory_, "backBufferCount", enabled ? "3" : "2", "2")) {
        return false;
    }
    editor.tripleBuffering = enabled;
    return true;
}
bool EditorSettingsStore::SetDisplayVSync(const bool enabled) {
    if (editor.displayVSync == enabled) {
        return true;
    }
    if (!SaveDisplaySetting(projectDirectory_, "enableVSync", enabled ? "true" : "false", "true")) {
        return false;
    }
    editor.displayVSync = enabled;
    return true;
}
const std::filesystem::path &EditorSettingsStore::ProjectDirectory() const noexcept {
    return projectDirectory_;
}

} // namespace NexusEngine
