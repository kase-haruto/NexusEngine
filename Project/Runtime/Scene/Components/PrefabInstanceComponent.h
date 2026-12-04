#pragma once
#include "Foundation/Reflection/ReflectionValue.h"
#include "PersistentIdComponent.h"
#include <string>

namespace NexusEngine {
    /** \brief Scene内のPrefab対応を保持する内部Component。 */
    struct PrefabInstanceComponent {
        std::string assetId; //< Asset sidecarの永続UUID
        PersistentId instance; //< 配置ルートのScene内永続ID
        PersistentId localId; //< Prefab内の永続ID
        std::string baseline; //< ルートだけが反映済みアセットの階層とComponent値を保持する
        bool inheritRootTransform = false; //< Variant文書のルートだけは基底TRSを継承する
        /** \brief 保存された関連付けに有効なIDが揃っていることを検証する。 */
        bool IsValid() const;
    };

    template<> struct ReflectionTraits<PrefabInstanceComponent> {
        static constexpr const char* Id = "PrefabInstance";
        template<class Visitor> static void Visit(Visitor&& visitor) {
            visitor("assetId", &PrefabInstanceComponent::assetId);
            visitor("instance", &PrefabInstanceComponent::instance);
            visitor("localId", &PrefabInstanceComponent::localId);
            visitor("baseline", &PrefabInstanceComponent::baseline);
            visitor("inheritRootTransform", &PrefabInstanceComponent::inheritRootTransform);
        }
    };
}
