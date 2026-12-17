#pragma once
#include <array>
#include <optional>
#include <string_view>

namespace NexusEngine {
// リンクのない演算入力の定数値。UVなど、評価環境で決まる入力は値を返さない。
struct MaterialOperandDefault {
    int width;
    std::array<float, 3> values;
};
std::optional<MaterialOperandDefault> MaterialGraphDefault(std::string_view type, unsigned slot);
}
