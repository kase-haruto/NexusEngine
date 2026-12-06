#pragma once

#include "Runtime/Level/Level.h"
#include <functional>

namespace NexusEngine {
    /** \brief 単一ルートの保存と復元を担当する。Asset IDは既存のsidecarで管理する。 */
    class PrefabSerializer final {
    public:
        /** \brief rootとその子孫を保存する。元のWorldは変更しない。 */
        [[nodiscard]] static Result<void> Save(const std::filesystem::path& path, Level& source,
            Entity root, bool replace = false, bool retainRootLink = false);
        /** \brief 独立した編集Levelを単一ルートとして保存する。 */
        [[nodiscard]] static Result<void> SaveDocument(const std::filesystem::path& path, Level& level, bool replace);
        /** \brief 基底アセットを参照する独立したPrefabを作成する。 */
        [[nodiscard]] static Result<void> SaveVariant(const std::filesystem::path& path, Level& host,
            const std::filesystem::path& assets, const std::filesystem::path& base);
        enum class Update { Refresh, Revert, Apply };
        /** \brief インスタンスの値を元アセットと比較し、指定方向に反映する。 */
        [[nodiscard]] static Result<void> UpdateInstance(const std::filesystem::path& assets, Level& level,
            Entity selected, Update operation, bool* changed = nullptr);
        using AssetStaging = std::function<Result<void>(const std::filesystem::path&, std::string)>;
        /** 候補Sceneを直接更新する。失敗時は呼出元が候補を破棄する。Applyの保存は呼出元が確定する。 */
        [[nodiscard]] static Result<bool> UpdateEditingCandidate(const std::filesystem::path& assets,
            Level& level, Entity selected, Update operation, const AssetStaging& stage);
        /** \brief 作成直後のインスタンスに元アセットの基準値を記録する。 */
        [[nodiscard]] static Result<void> RecordBaseline(Level& level, Entity root);
        /** \brief Prefabを検証して独立したLevelへ読み込む。失敗時は元のLevelを保持する。 */
        [[nodiscard]] static Result<void> Load(const std::filesystem::path& path, Level& destination);
        /** \brief Nested PrefabとVariantの参照を解決し、循環依存を拒否する。 */
        [[nodiscard]] static Result<void> LoadResolved(const std::filesystem::path& path, Level& destination,
            const std::filesystem::path& assets);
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
