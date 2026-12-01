#ifndef PHOENIX_API_H
#define PHOENIX_API_H

#if defined(_WIN32)
#if defined(PHOENIX_BUILD)
#define PHOENIX_API __declspec(dllexport)
#else
#define PHOENIX_API __declspec(dllimport)
#endif

#define PHOENIX_CALL __cdecl
#elif defined(__linux__)
#define PHOENIX_API __attribute__((visibility("default")))
#define PHOENIX_CALL
#else
#error Discord Phoenix only supports Windows and Linux.
#endif
#define PHOENIX_ABI_VERSION 1u

#ifdef __cplusplus
extern "C" {
#endif

typedef enum phoenix_status {
    PHOENIX_STATUS_OK = 0,
    PHOENIX_STATUS_INITIALIZATION_IN_PROGRESS = 1,
    PHOENIX_STATUS_UNSUPPORTED_PLATFORM = 2,
    PHOENIX_STATUS_UNSUPPORTED_CLIENT = 3,
    PHOENIX_STATUS_PROFILE_MISMATCH = 4,
    PHOENIX_STATUS_THREAD_QUIESCE_FAILED = 5,
    PHOENIX_STATUS_HOOK_FAILED = 6,
    PHOENIX_STATUS_PATCH_FAILED = PHOENIX_STATUS_HOOK_FAILED
} phoenix_status;

PHOENIX_API unsigned int PHOENIX_CALL phoenix_get_abi_version(void);

PHOENIX_API phoenix_status PHOENIX_CALL phoenix_initialize(void);

PHOENIX_API phoenix_status PHOENIX_CALL phoenix_initialize_attached(void);

PHOENIX_API void PHOENIX_CALL phoenix_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
