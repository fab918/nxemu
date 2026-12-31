// Forced into every file of the companion runtime when it is built with MSVC (CMakeLists.txt, the
// project file): the GCC builtins and attributes upstream/ uses, so upstream/ stays as Peanuts Native
// ships it. clang and gcc builds do not use this folder.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>

#define __attribute__(x)

#define __ATOMIC_RELAXED 0
#define __ATOMIC_CONSUME 1
#define __ATOMIC_ACQUIRE 2
#define __ATOMIC_RELEASE 3
#define __ATOMIC_ACQ_REL 4
#define __ATOMIC_SEQ_CST 5

inline uint16_t __builtin_bswap16(uint16_t v) { return _byteswap_ushort(v); }
inline uint32_t __builtin_bswap32(uint32_t v) { return _byteswap_ulong(v); }
inline uint64_t __builtin_bswap64(uint64_t v) { return _byteswap_uint64(v); }

#ifdef __cplusplus
#include <atomic>

// x64 and arm64 MSVC: every naturally aligned access below goes through std::atomic_ref, which is
// sequentially consistent; the memory order arguments only ever ask for less.
template <typename T>
inline T __atomic_load_n(const T * ptr, int)
{
    return std::atomic_ref<T>(*const_cast<T *>(ptr)).load();
}

template <typename T, typename V>
inline void __atomic_store_n(T * ptr, V value, int)
{
    std::atomic_ref<T>(*ptr).store(static_cast<T>(value));
}

template <typename T, typename V>
inline bool __atomic_compare_exchange_n(T * ptr, T * expected, V desired, bool, int, int)
{
    return std::atomic_ref<T>(*ptr).compare_exchange_strong(*expected, static_cast<T>(desired));
}

extern "C" void nxemu_pnrt_clear_cache(void * begin, void * end);
inline void __builtin___clear_cache(char * begin, char * end)
{
    nxemu_pnrt_clear_cache(begin, end);
}
#endif
