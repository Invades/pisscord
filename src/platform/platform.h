#ifndef PHOENIX_PLATFORM_PLATFORM_H
#define PHOENIX_PLATFORM_PLATFORM_H

#include <phoenix/api.h>

namespace phoenix::platform
{

phoenix_status initialize() noexcept;
void set_live_attach(bool enabled) noexcept;
void shutdown() noexcept;

#if defined(_WIN32)
void set_host_image(void *image) noexcept;
#endif

} // namespace phoenix::platform

#endif
