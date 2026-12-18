#include "Editor/Services/EditorDebugCommands.h"
#include "Editor/Services/OutlinerFolders.h"

namespace {
void OutlinerAndDebugTests() {
    using namespace NexusEngine;
    ConsoleService console;
    int mode = 2, saves = 0;
    bool disabled = false, grid = true, guides = true, gizmo = true, diagnostics = true;
    bool canSave = false, stats = false, messages = true;
    RegisterEditorDebugCommands(console, mode, disabled, grid, guides, gizmo, diagnostics,
        [&] { ++saves; return canSave; }, &stats, &messages);
    assert(console.Execute("debug stats").text == "stats = off");
    assert(console.Execute("/debug status").text == console.Execute("/debug list").text);
    assert(console.Complete("/") == std::vector<std::string>{"debug"});
    assert(console.Complete("/debug").front() == "debug status");
    assert(console.Complete("/debug ") == console.Complete("/debug"));
    assert((console.Complete("/debug st") == std::vector<std::string>{"debug status", "debug stats"}));
    assert((console.Complete("/debug stats o") == std::vector<std::string>{"debug stats on", "debug stats off"}));
    assert((console.Complete("/debug  colliders  se") == std::vector<std::string>{"debug colliders selected"}));
    assert(console.Complete("/debug status ").empty());
    assert(console.Execute("debug stats on").text == "stats = on" && stats);
    assert(console.Execute("debug stats toggle").text == "stats = off" && !stats);
    assert(console.Execute("debug messages off").text == "messages = off" && !messages);
    assert(console.Execute("debug list").text.find("messages = off") != std::string::npos);
    assert(console.Execute("debug list").text.find("colliders = all") != std::string::npos);
    assert(console.Execute("/debug  colliders  selected ").text == "colliders = selected");
    assert(mode == 1);
    console.Execute("debug colliders off extra");
    assert(mode == 1);
    console.Execute("debug colliders toggle");
    assert(mode == 0);
    console.Execute("debug colliders toggle");
    assert(mode == 2);
    assert(console.Execute("debug grid off").translate && grid && saves == 1);
    assert(console.Execute("debug grid").text == "grid = on" && saves == 1);
    canSave = true;
    assert(console.Execute("debug grid off").text == "grid = off" && !grid && saves == 2);
    console.Execute("debug collider-disabled on");
    console.Execute("debug guides off");
    console.Execute("debug gizmo toggle");
    console.Execute("debug diagnostics off");
    assert(disabled && !guides && !gizmo && !diagnostics);

    const auto uuid = CreateUuid();
    assert(uuid);
    const auto path = std::filesystem::temp_directory_path() / ("NexusFolders-" + *uuid + ".json");
    OutlinerFolders original;
    assert(OutlinerFolders::Read(path, original) && original.names.empty());
    auto edited = original;
    assert(!edited.NameAvailable("  "));
    edited.names = {"地形", "Lighting"};
    edited.membership.emplace("1:4", "地形");
    assert(edited.Save(path, original));
    assert(!original.Save(path, original)); // Do not replace a newer edit.
    OutlinerFolders reopened;
    assert(OutlinerFolders::Read(path, reopened) && reopened == edited);
    reopened.Rename("地形", "床");
    assert(reopened.membership.at("1:4") == "床");
    reopened.Remove("床");
    assert(reopened.membership.empty() && reopened.names.size() == 1 && reopened.names[0] == "Lighting");
    assert(reopened.Save(path, edited));
    assert(WriteFileAtomically(path, "{bad json"));
    assert(!OutlinerFolders::Read(path, reopened) && !reopened.Save(path, edited));
    assert(std::filesystem::remove(path));
}
}
