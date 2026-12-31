#pragma once

#include "IEditorPanel.h"
#include "Editor/Services/OutlinerFolders.h"
#include "Editor/Gui/ComponentBrowser/AddComponentWindow.h"
#include "Editor/Gui/Widgets/FlatTreeLines.h"
#include <string>
#include <vector>
#include "Runtime/Scene/EntityId.h"
#include "Runtime/Scene/Components/PersistentIdComponent.h"

namespace NexusEngine {
	class Level;
	class Scene;
    class Entity;
    // コンポーネントから得る表示用分類。複数分類のEntityも保持する。
    enum OutlinerType : uint32_t { OutlinerModel = 1, OutlinerLight = 2, OutlinerCamera = 4,
        OutlinerPhysics = 8, OutlinerPrefab = 16, OutlinerOther = 32 };
    uint32_t ClassifyOutlinerEntity(Entity entity);
    bool MatchesOutlinerFilter(uint32_t types, uint32_t filter, std::string_view name, std::string_view search);

	/*-----------------------------------------------------------------------------------------
	 * OutlinerPanel
	 * - Level内のEntity階層を表示するEditor Panel
	 * - Entityの所有やRuntimeの更新処理は担当しない
	 *---------------------------------------------------------------------------------------*/
	class OutlinerPanel final : public IEditorPanel {
	public:
		//===================================================================*/
		// 				public methods
		//===================================================================*/
		
		/**
		* \brief Guiの表示
		*/
		std::string_view Id() const noexcept override { return "Outliner"; }
		std::string_view TitleKey() const noexcept override { return "panel.outliner"; }
		void Draw(const EditorContext& context) override;
		/** \brief 計測用の階層snapshot再構築回数 */
		size_t HierarchyBuilds() const noexcept { return builds_; }

	private:
		//===================================================================*/
		// 				private methods
		//==================================================================*/
		std::string searchText_; //< 共通SearchBarのUTF-8検索入力
        uint32_t typeFilter_ = 0; //< 0は全種類、複数指定はOR、名前検索とはAND
        PersistentId jumpTarget_; //< 選択へ移動する際の一時的な対象
		struct Row {
			PersistentId id; //< 選択・編集用ID
			EntityId local, parent; //< 現在World内の階層
			std::string name, key; //< 表示名と安定ImGui ID
			std::vector<size_t> children; //< snapshot内の子行index
			bool open = false; //< 展開状態
			struct Component {
				std::string icon, label, type; //< 登録情報の値だけを保持し、Moduleの参照を残さない
			};
			std::vector<Component> components;
            bool prefab = false; //< Prefab instance所属を示す
            uint32_t typeMask = 0;
		};
		struct Visible { size_t row, depth; bool folder = false; };
        OutlinerFolders folders_;
        std::set<std::string> closedFolders_;
        std::filesystem::path folderFile_, folderDialogFile_;
        std::string folderRename_;
        std::array<char, OutlinerFolders::MaxName + 1> folderName_{};
        bool folderReadable_ = true;
		void Rebuild(Level& level, const TypeRegistry& types);
		void RebuildVisible();
		std::vector<Row> rows_; //< 変更時だけ再構築する階層snapshot
		std::vector<size_t> roots_; //< root行
		std::vector<Visible> visible_; //< 展開・検索後のclip対象
        std::vector<UI::FlatTreeLineRow> treeLineRows_; //< visible全体から親と後続兄弟をキャッシュ
		const Scene* scene_ = nullptr; //< cache識別用。dereferenceしない
		size_t revision_ = 0, generation_ = 0, count_ = 0; //< 無効化条件
		bool visibleDirty_ = true; //< 展開・検索の変更
		PersistentId anchor_; //< Shift範囲選択の起点
		size_t builds_ = 0; //< 計測・診断用
		uint64_t typeGeneration_ = 0; //< Metadataの差替えでもアイコンsnapshotを失効する
		AddComponentWindow componentBrowser_; //< Detailsと共通の追加UI・transactionを使う
		PersistentId contextMenuTarget_;
        PersistentId renameTarget_;
		std::array<char, 4096> renameBuffer_{};
		size_t renameGeneration_ = 0; //< Level交換後の同じIDへ名前変更を適用しない
	};

} // namespace NexusEngine
