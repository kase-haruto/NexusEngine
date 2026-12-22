#pragma once
#include "Platform/FileSystem/AtomicFile.h"
#include "ThirdParty/nlohmann/json.hpp"
#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace NexusEngine {
struct OutlinerFolders final {
    static constexpr size_t MaxFolders = 256, MaxName = 127, MaxBytes = 1024 * 1024;
    std::vector<std::string> names;
    std::map<std::string, std::string> membership;
    bool operator==(const OutlinerFolders&) const = default;

    static bool ValidName(std::string_view name) {
        return !name.empty() && name.size() <= MaxName &&
            name.find_first_not_of(" \t") != name.npos &&
            name.find_first_of("\r\n\t") == name.npos && name.find("##") == name.npos && name.find('\0') == name.npos;
    }
    bool NameAvailable(std::string_view name) const {
        return ValidName(name) && std::ranges::find(names, name) == names.end();
    }
    void Rename(std::string_view oldName, const std::string& newName) {
        const auto it = std::ranges::find(names, oldName);
        if (it == names.end()) return;
        for (auto& [key, folder] : membership)
            if (folder == oldName) folder = newName;
        *it = newName;
    }
    void Remove(std::string_view name) {
        std::erase_if(membership, [&](const auto& entry) { return entry.second == name; });
        std::erase_if(names, [&](const auto& entry) { return entry == name; });
    }
    static bool Read(const std::filesystem::path& file, OutlinerFolders& result) {
        std::error_code error;
        const bool exists = std::filesystem::exists(NativeFilePath(file), error);
        if (error) return false;
        if (!exists) { result = {}; return true; }
        std::ifstream stream(NativeFilePath(file), std::ios::binary);
        std::string bytes(MaxBytes + 1, '\0');
        if (!stream) return false;
        stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!stream.eof() || stream.bad()) return false;
        bytes.resize(static_cast<size_t>(stream.gcount()));
        using Json = nlohmann::json;
        const auto json = Json::parse(bytes, nullptr, false);
        if (!json.is_object() || !json.contains("version") || json["version"] != 1 ||
            !json.contains("folders") || !json["folders"].is_array() || json["folders"].size() > MaxFolders ||
            !json.contains("membership") || !json["membership"].is_object()) return false;
        OutlinerFolders read;
        std::set<std::string> unique;
        for (const auto& name : json["folders"]) {
            if (!name.is_string()) return false;
            const auto& value = name.get_ref<const std::string&>();
            if (!ValidName(value) || !unique.insert(value).second) return false;
            read.names.push_back(value);
        }
        for (const auto& [key, name] : json["membership"].items()) {
            if (!name.is_string() || key.size() > 41 || key.empty() ||
                !unique.contains(name.get_ref<const std::string&>())) return false;
            read.membership.emplace(key, name.get_ref<const std::string&>());
        }
        result = std::move(read);
        return true;
    }
    bool Save(const std::filesystem::path& file, const OutlinerFolders& previous) const {
        try {
            const auto bytes = nlohmann::json{{"version", 1}, {"folders", names}, {"membership", membership}}.dump(2);
            if (bytes.size() > MaxBytes) return false;
            return static_cast<bool>(WithFileLock(file, [&]() -> Result<void> {
                OutlinerFolders disk;
                if (!Read(file, disk) || disk != previous)
                    return std::unexpected(Error(ErrorCategory::Scene, 90, "Outliner folder file changed or cannot be read."));
                return WriteFileAtomically(file, bytes);
            }));
        } catch (const nlohmann::json::exception&) {
            return false;
        }
    }
};
}

