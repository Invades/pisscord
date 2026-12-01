#include <phoenix/api.h>

#include "platform/platform.h"

unsigned int PHOENIX_CALL phoenix_get_abi_version(void)
{
    return PHOENIX_ABI_VERSION;
}

phoenix_status PHOENIX_CALL phoenix_initialize(void)
{
    return phoenix::platform::initialize();
}

phoenix_status PHOENIX_CALL phoenix_initialize_attached(void)
{
    phoenix::platform::set_live_attach(true);
    return phoenix::platform::initialize();
}

void PHOENIX_CALL phoenix_shutdown(void)
{
    phoenix::platform::shutdown();
}
