#include "EditorCommandRegistry.h"
namespace NexusEngine {
bool EditorCommandRegistry::Unregister(std::string_view id) noexcept {
    const auto found = commands_.find(id);
    if (found == commands_.end()) {
        return false;
    }
    commands_.erase(found);
    return true;
}
}
