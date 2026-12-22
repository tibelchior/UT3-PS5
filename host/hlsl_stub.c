/* The device HLSL compiler (vkd3d-shader) is not linked in the host bring-up build: the game's own shader cache
 * covers stock content, so only mod/new materials reach here and fail like a shader Windows cannot compile. */
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <stdint.h>
int void_hlsl_compile(const char *source, size_t size, const char *entry, const char *profile, uint32_t flags,
    const char *const *macro_names, const char *const *macro_values, unsigned macro_count,
    const char *const *include_names, const unsigned char *const *include_data, const uint32_t *include_sizes,
    unsigned include_count, void **code, size_t *code_size, char **messages)
{
    (void)source; (void)size; (void)entry; (void)profile; (void)flags; (void)macro_names; (void)macro_values;
    (void)macro_count; (void)include_names; (void)include_data; (void)include_sizes; (void)include_count;
    *code = NULL; *code_size = 0;
    if (messages) *messages = strdup("error X0000: no HLSL compiler in this build\n");
    return 0;
}
