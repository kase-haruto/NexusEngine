#pragma once
#include <cstdint>
namespace NexusEngine {
    // Experimental PrimitiveRenderer opaque-loop proof only. Never survives a recording,
    // external pass or renderer call. Identity checks supplement, not replace, caller ownership
    // of graphics root/PSO state. End the run before ANY unrelated native state mutation.
    struct MeshDispatchBindingRun {
        explicit constexpr MeshDispatchBindingRun(bool reuse, bool count=false) noexcept
            : reuse_(reuse), countCommands(count) {}
        [[nodiscard]] constexpr bool CanContinue(const void* context,const void* list,const void* pipeline) const noexcept {
            return reuse_ && context && list && pipeline && context==context_ && list==list_ && pipeline==pipeline_;
        }
        constexpr void EndRun() noexcept { context_=nullptr;list_=nullptr;pipeline_=nullptr; }
        constexpr void Complete(bool dispatched,const void* context,const void* list,const void* pipeline) noexcept {
            if (!reuse_ || !dispatched || !context || !list || !pipeline) { EndRun(); return; }
            context_=context; list_=list; pipeline_=pipeline;
        }
        const bool reuse_;
        const bool countCommands;
        uint32_t rootSets=0, psoSets=0, successfulSubdraws=0, dispatchCalls=0;
    private:
        const void* context_=nullptr;
        const void* list_=nullptr;
        const void* pipeline_=nullptr;
    };
}
