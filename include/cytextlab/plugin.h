#ifndef CYTEXTLAB_PLUGIN_H
#define CYTEXTLAB_PLUGIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#define CYTEXTLAB_PLUGIN_EXPORT __declspec(dllexport)
#define CYTEXTLAB_PLUGIN_CALL __cdecl
#else
#define CYTEXTLAB_PLUGIN_EXPORT
#define CYTEXTLAB_PLUGIN_CALL
#endif

#define CYTEXTLAB_PLUGIN_ABI_V1 1u
#define CYTEXTLAB_PLUGIN_ENTRY_V1 "cytextlab_plugin_v1"

#ifdef __cplusplus
extern "C" {
#endif

/* Borrowed UTF-8 bytes, valid only for the duration of the call. */
typedef struct CyTextLabUtf8V1 {
    const char* data;
    size_t size;
} CyTextLabUtf8V1;

/* Writes bytes into host-owned storage. Returns zero on success. */
typedef int32_t (CYTEXTLAB_PLUGIN_CALL *CyTextLabWriteV1)(void* output, const char* data, size_t size);

/* Write a UTF-8 JSON result and return zero, or write a UTF-8 error and return nonzero.
   Calls to write must be synchronous. No exceptions may cross the ABI. */
typedef int32_t (CYTEXTLAB_PLUGIN_CALL *CyTextLabRunV1)(CyTextLabUtf8V1 text, CyTextLabUtf8V1 locale,
                                                      CyTextLabUtf8V1 options_json, CyTextLabWriteV1 write,
                                                      void* output);

typedef struct CyTextLabToolV1 {
    const char* id;
    const char* name;
    const char* description;
    CyTextLabRunV1 run;
} CyTextLabToolV1;

/* The descriptor, array and NUL-terminated UTF-8 strings must remain valid while the DLL is loaded.
   Entry points and tools can be called concurrently. Use the default platform struct alignment. */
typedef struct CyTextLabPluginV1 {
    uint32_t abi_version;
    const char* id;
    const char* version;
    uint32_t tool_count;
    const CyTextLabToolV1* tools;
} CyTextLabPluginV1;

/* Export a function named cytextlab_plugin_v1 with this signature and C linkage. */
typedef const CyTextLabPluginV1* (CYTEXTLAB_PLUGIN_CALL *CyTextLabEntryV1)(void);

#ifdef __cplusplus
}
#endif

#endif
