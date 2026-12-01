#include "hooks/inline_hook.h"

#include <dobby.h>

namespace phoenix::hooks
{

bool InlineHook::prepare(void *target, void *replacement) noexcept
{
    if (target_ != nullptr || target == nullptr || replacement == nullptr ||
        target == replacement) {
        return false;
    }
    void *original = nullptr;
    if (DobbyPrepare(target, replacement, &original) != RS_SUCCESS) {
        return false;
    }
    if (original == nullptr) {
        (void)DobbyDestroy(target);
        return false;
    }
    target_ = target;
    return true;
}

bool InlineHook::enable() noexcept
{
    if (target_ == nullptr) {
        return false;
    }
    if (!enabled_) {
        if (DobbyCommit(target_) != RS_SUCCESS) {
            return false;
        }
        enabled_ = true;
    }
    return true;
}

bool InlineHook::remove() noexcept
{
    if (target_ != nullptr && DobbyDestroy(target_) != RS_SUCCESS) {
        return false;
    }
    target_ = nullptr;
    enabled_ = false;
    return true;
}

} // namespace phoenix::hooks
