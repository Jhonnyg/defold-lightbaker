#ifndef LIGHTBAKER_COMMONSRC_LIGHTBAKER_DDF_IMPORT_H
#define LIGHTBAKER_COMMONSRC_LIGHTBAKER_DDF_IMPORT_H

// Defold's native DDF generator flattens extension-owned generated headers to
// the extension build root, while protoc preserves the project-relative import
// path in generated #include directives. This forwarding header bridges those
// two layouts for probevolume_ddf.cpp in Extender builds.
// Angle brackets intentionally skip this forwarding header's own directory.
// Extender places build/lightbaker before upload/ on the include path, so this
// resolves to the generated DDF header instead of recursively including us.
#include <lightbaker_ddf.h>

#endif
