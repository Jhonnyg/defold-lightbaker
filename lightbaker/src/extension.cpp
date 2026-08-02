#define EXTENSION_NAME LightbakerExt
#define LIB_NAME "LightbakerExt"

#include <dmsdk/sdk.h>

static dmExtension::Result InitializeLightbaker(dmExtension::Params* params)
{
    (void)params;
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(EXTENSION_NAME,
                     LIB_NAME,
                     0,
                     0,
                     InitializeLightbaker,
                     0,
                     0,
                     0)
