#pragma once

namespace phoenix::hooks
{

inline unsigned char access_allowed(void *, void *) noexcept
{
    return 2;
}

} // namespace phoenix::hooks
