#include "platform/platform.h"

namespace phoenix::platform
{

phoenix_status initialize() noexcept
{
    return PHOENIX_STATUS_UNSUPPORTED_PLATFORM;
}

void shutdown() noexcept {}

} // namespace phoenix::platform
