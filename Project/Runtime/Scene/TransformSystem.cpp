#include "TransformSystem.h"

// c++
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <unordered_set>
#include <vector>
#include <Windows.h>

// engine
#include "Components/HierarchyComponent.h"
#include "Components/TransformComponent.h"
#include "Scene.h"

namespace NexusEngine {
	namespace {
		constexpr int32_t kInvalidEntity = 1;
		constexpr int32_t kHierarchyCycle = 2;

		enum VisitState : uint8_t {
			Unvisited,
			Visiting,
			Resolved
		};

		constexpr size_t kMinCachedTransforms = 128;
		constexpr size_t kMaxCachedTransforms = 65536;
		constexpr size_t kTransformInputSize = 10 * sizeof(float);
		static_assert(sizeof(Vector3) == 3 * sizeof(float) && sizeof(Quaternion) == 4 * sizeof(float));
		static_assert(offsetof(TransformComponent, rotation) == offsetof(TransformComponent, translation) + sizeof(Vector3));
		static_assert(offsetof(TransformComponent, scale) == offsetof(TransformComponent, rotation) + sizeof(Quaternion));

		struct LocalMatrixEntry {
			std::array<unsigned char, kTransformInputSize> input;
			Matrix4x4 matrix;
			bool valid = false;
		};

		LocalMatrixEntry* PrepareLocalMatrixCache(const size_t count) {
			if (count < kMinCachedTransforms || count > kMaxCachedTransforms) {
				return nullptr;
			}
			static const bool enabled = [] {
				wchar_t value[2] = {};
				return GetEnvironmentVariableW(L"NEXUS_TEST_LOCAL_MATRIX_CACHE", value, 2) != 1 || value[0] != L'0';
			}();
			if (!enabled) {
				return nullptr;
			}

			// 順番は検索の手掛かりだけに使う。Scene切替やswap-removeで別Entityが来ても入力全体を照合する。
			thread_local std::vector<LocalMatrixEntry> entries;
			if (entries.size() < count) {
				try {
					entries.resize(count);
				} catch (const std::bad_alloc&) {
					return nullptr;
				}
			}
			return entries.data();
		}

		void UpdateLocalMatrix(TransformComponent& transform, LocalMatrixEntry* const entry) noexcept {
			if (entry == nullptr) {
				transform.localMatrix = MakeAffineMatrix(transform.scale, transform.rotation, transform.translation);
				return;
			}

			// 浮動小数点比較では区別できない符号付きゼロも含めて、TRSの全ビットを比較する。
			const auto* const input = reinterpret_cast<const unsigned char*>(&transform) + offsetof(TransformComponent, translation);
			if (!entry->valid || std::memcmp(entry->input.data(), input, kTransformInputSize) != 0) {
				std::memcpy(entry->input.data(), input, kTransformInputSize);
				entry->matrix = MakeAffineMatrix(transform.scale, transform.rotation, transform.translation);
				entry->valid = true;
			}
			// 公開フィールドへの上書きは毎回正本のTRSから復元する。
			transform.localMatrix = entry->matrix;
		}
	}

	Result<void> TransformSystem::SetParent(Scene& scene, Entity child, Entity parent) const {
		if(child.GetScene() != &scene || parent.GetScene() != &scene || !child.IsAlive() || !parent.IsAlive() ||
		   child.GetId() == parent.GetId() || child.GetComponent<TransformComponent>() == nullptr ||
		   parent.GetComponent<TransformComponent>() == nullptr) {
			return std::unexpected(Error(ErrorCategory::Scene, kInvalidEntity, "Transform parent entities are invalid."));
		}

		// 親からrootまで辿り、childへ戻る関係を設定前に拒否する。
		EntityId ancestor = parent.GetId();
		std::unordered_set<uint32_t> visitedAncestors;
		while(scene.IsAlive(ancestor)) {
			if(ancestor == child.GetId() || !visitedAncestors.insert(ancestor.index).second) {
				return std::unexpected(Error(ErrorCategory::Scene, kHierarchyCycle, "Transform hierarchy cycle was detected."));
			}
			const auto* hierarchy = scene.GetComponent<HierarchyComponent>(ancestor);
			if(hierarchy == nullptr || !hierarchy->parent.IsValid()) {
				break;
			}
			ancestor = hierarchy->parent;
		}

		auto* hierarchy = child.GetComponent<HierarchyComponent>();
		if(hierarchy == nullptr) {
			hierarchy = child.AddComponent<HierarchyComponent>();
			if(hierarchy == nullptr) {
				return std::unexpected(Error(ErrorCategory::Scene, kInvalidEntity, "Failed to add transform hierarchy component."));
			}
		}
		hierarchy->parent = parent.GetId();
		return {};
	}

	bool TransformSystem::ClearParent(Scene& scene, Entity child) const {
		if(child.GetScene() != &scene || !child.IsAlive()) {
			return false;
		}
		if(auto* hierarchy = child.GetComponent<HierarchyComponent>()) {
			hierarchy->parent = {};
		}
		return true;
	}

	Result<void> TransformSystem::Update(Scene& scene) const {
		auto* transforms = scene.FindStorage<TransformComponent>();
		if (transforms == nullptr || transforms->GetSize() == 0) {
			return {};
		}
		auto* hierarchies = scene.FindStorage<HierarchyComponent>();
		const auto indices = transforms->GetEntityIndices();
		auto* const cache = PrepareLocalMatrixCache(indices.size());
		size_t denseIndex = 0;
		if (hierarchies == nullptr || hierarchies->GetSize() == 0) {
			// 親子関係のないSceneは局所行列をそのまま使い、訪問状態と二度目の走査を省く。
			for (const uint32_t index : indices) {
				auto& transform = *transforms->Get(index);
				UpdateLocalMatrix(transform, cache ? &cache[denseIndex] : nullptr);
				++denseIndex;
				transform.worldMatrix = transform.localMatrix;
			}
			return {};
		}

		uint32_t maximumEntityIndex = 0;
		// 反復中に構造変更は行わない。現フレームの保存値を各Storageから読み取る。
		for (const uint32_t index : indices) {
			auto& transform = *transforms->Get(index);
			maximumEntityIndex = (std::max)(maximumEntityIndex, index);
			UpdateLocalMatrix(transform, cache ? &cache[denseIndex] : nullptr);
			++denseIndex;
		}

		// 容量は高水位を保持し、安定したWorldでは毎frameのheap確保を避ける。
		visitStates_.resize(static_cast<std::size_t>(maximumEntityIndex) + 1);
		std::fill(visitStates_.begin(), visitStates_.end(), VisitState::Unvisited);
		bool cycleDetected = false;

		auto resolveWorld = [&](auto&& self, uint32_t index, TransformComponent& transform) -> void {
			auto& visitState = visitStates_[index];
			if(visitState == VisitState::Resolved || cycleDetected) {
				return;
		}
			if(visitState == VisitState::Visiting) {
				cycleDetected = true;
				return;
			}

			visitState = VisitState::Visiting;
			transform.worldMatrix = transform.localMatrix;
			if(auto* hierarchy = hierarchies->Get(index); hierarchy != nullptr && hierarchy->parent.IsValid()) {
				if(!scene.IsAlive(hierarchy->parent)) {
					// 親破棄後の古い参照はrootへ戻し、毎フレーム同じ無効参照を評価しない。
					hierarchy->parent = {};
				} else if(auto* parentTransform = transforms->Get(hierarchy->parent.index)) {
					self(self, hierarchy->parent.index, *parentTransform);
					if(!cycleDetected) {
						transform.worldMatrix = Multiply(transform.localMatrix, parentTransform->worldMatrix);
					}
				} else {
					// Transformを持たないEntityは階層計算上の親にできないため関係を解除する。
					hierarchy->parent = {};
				}
			}
			visitState = VisitState::Resolved;
		};

		for (const uint32_t index : indices) {
			resolveWorld(resolveWorld, index, *transforms->Get(index));
		}
		if(cycleDetected) {
			return std::unexpected(Error(ErrorCategory::Scene, kHierarchyCycle, "Transform hierarchy cycle was detected during update."));
		}
		return {};
	}

} // namespace NexusEngine
