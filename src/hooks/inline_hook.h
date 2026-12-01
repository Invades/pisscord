#pragma once

namespace phoenix::hooks
{

class InlineHook
{
  public:
    InlineHook() = default;
    InlineHook(const InlineHook &) = delete;
    InlineHook &operator=(const InlineHook &) = delete;

    bool prepare(void *target, void *replacement) noexcept;
    bool enable() noexcept;
    bool remove() noexcept;

    void *target() const noexcept
    {
        return target_;
    }

    static constexpr unsigned int kEntryBytes = 32;

  private:
    void *target_ = nullptr;
    bool enabled_ = false;
};

} // namespace phoenix::hooks
