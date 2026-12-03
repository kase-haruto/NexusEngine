#pragma once

#include "Runtime/Level/Level.h"

namespace NexusEngine {
    /** \brief 単一ルートの保存と復元を担当する。Asset IDは既存のsidecarで管理する。 */
    class PrefabSerializer final {
    public:
        /** \brief rootとその子孫を保存する。元のWorldは変更しない。 */
        [[nodiscard]] static Result<void> Save(const std::filesystem::path& path, Level& source,
            Entity root, bool replace = false);
        /** \brief 独立した編集Levelを単一ルートとして保存する。 */
        [[nodiscard]] static Result<void> SaveDocument(const std::filesystem::path& path, Level& level, bool replace);
        /** \brief Prefabを検証して独立したLevelへ読み込む。失敗時は元のLevelを保持する。 */
        [[nodiscard]] static Result<void> Load(const std::filesystem::path& path, Level& destination);
    };

    /** \brief Project Assets内のPrefabを指す永続参照。 */
    struct PrefabReference {
        std::string assetId; //< asset:// UUID
    };

    /** \brief 生成するルートのローカル配置。未指定時はアセットの値を保持する。 */
    struct PrefabPlacement {
        Entity parent; //< 生成先Levelの親。無効値はシーンルート
        std::optional<TransformComponent> transform; //< 指定時はTRSのみを使用
        std::optional<Vector3> translation; //< 指定時は位置だけを上書きする
    };
}
