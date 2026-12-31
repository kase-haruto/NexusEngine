#pragma once
#include <cstddef>
#include <string_view>

namespace NexusEngine {
// Custom HLSLの動的な数値入力でCompilerとEditorが共有する範囲。
constexpr std::size_t MaxCustomHlslInputs = 32;
constexpr int MaxCustomHlslInputId = 1000000;

/** @brief 識別子文法・HLSL予約語・生成helperの引数との衝突を検査する。 */
[[nodiscard]] bool IsCustomHlslInputName(std::string_view name);
}
