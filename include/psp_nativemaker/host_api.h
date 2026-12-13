#ifndef PSP_NATIVEMAKER_HOST_API_H
#define PSP_NATIVEMAKER_HOST_API_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Experimental versioned host/presentation ABI, not the generated-code ABI.
 * A C++ title shim creates an opaque, started session using host_api.hpp.
 * Calls are serialized on one host thread. Buffers are caller-owned. No
 * C++ exceptions, STL objects or raw guest-memory pointers cross this API. */
#define NM_HOST_ABI_V1 UINT32_C(1)
#define NM_HOST_RGBA_BYTES UINT32_C(522240)
#define NM_HOST_AUDIO_RATE UINT32_C(44100)
#define NM_HOST_AUDIO_CHANNELS UINT32_C(2)
typedef struct nm_host_session nm_host_session;
enum { NM_HOST_OK=0, NM_HOST_INVALID_ARGUMENT=-1, NM_HOST_BUFFER_TOO_SMALL=-2, NM_HOST_RUNTIME_ERROR=-3, NM_HOST_NOT_RUNNABLE=-4 };
enum { NM_HOST_COMPLETE=0, NM_HOST_BUDGET=1, NM_HOST_DEADLOCK=2, NM_HOST_FAULT=3 };
typedef struct nm_host_state_v1 {
    uint32_t struct_size;
    uint32_t result;
    uint64_t guest_us;
    uint64_t vblanks;
    uint64_t audio_dropped_frames;
    uint32_t pc;
    uint32_t v0;
} nm_host_state_v1;
typedef struct nm_host_api_v1 {
    uint32_t abi_version;
    uint32_t struct_size;
    void (*destroy)(nm_host_session*);
    int32_t (*run)(nm_host_session*,uint64_t slices);
    int32_t (*state)(nm_host_session*,nm_host_state_v1*);
    int32_t (*set_input)(nm_host_session*,uint32_t buttons,uint8_t x,uint8_t y);
    int32_t (*capture_rgba)(nm_host_session*,uint8_t* buffer,uint32_t capacity_bytes);
    /* capacity is in stereo frames (2 int16_t samples each), not bytes.
     * Partial reads retain unread samples. Zero capacity is invalid. */
    int32_t (*drain_pcm)(nm_host_session*,int16_t* buffer,uint32_t capacity_frames,uint32_t* written_frames);
    /* Returns required bytes including NUL; truncates safely if necessary.
     * Last host error (query immediately after a failed call), or guest stop reason. */
    uint32_t (*last_error)(nm_host_session*,char* buffer,uint32_t capacity_bytes);
} nm_host_api_v1;
/* Exact version and layout size required; NULL on incompatible caller. */
const nm_host_api_v1* nm_get_host_api(uint32_t abi_version,uint32_t struct_size);
#ifdef __cplusplus
}
#endif
#endif
