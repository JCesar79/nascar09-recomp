// nascar09 - Automatic, zero-dependency NVIDIA DRS profile registration via nvapi64.dll.
//
// Creates a local "NASCAR 09" driver profile and binds "nascar09.exe" to it
// idempotently so NVIDIA Overlay / FrameView / ShadowPlay recognize the game
// without requiring manual Control Panel or Profile Inspector setup.

#pragma once

#include <cstdint>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#endif

namespace n09 {

enum class NvDrsStatus : int {
  kNotApplicable = 0,
  kNotNvidia,
  kAlreadyRegistered,
  kRegistered,
  kFailed,
};

struct NvDrsRegisterResult {
  NvDrsStatus status = NvDrsStatus::kNotApplicable;
  int nvapi_status = 0;
  const char* detail = "not applicable";
};

#ifdef _WIN32

namespace detail {

constexpr uint32_t kNvApiUnicodeStringMax = 2048u;

struct NvDrsProfileV1 {
  uint32_t version;
  uint16_t profileName[kNvApiUnicodeStringMax];
  uint32_t gpuSupport;
  uint32_t isPredefined;
  uint32_t numOfApps;
  uint32_t numOfSettings;
};
static_assert(sizeof(NvDrsProfileV1) == 4116);

struct NvDrsApplicationV1 {
  uint32_t version;
  uint32_t isPredefined;
  uint16_t appName[kNvApiUnicodeStringMax];
  uint16_t userFriendlyName[kNvApiUnicodeStringMax];
  uint16_t launcher[kNvApiUnicodeStringMax];
};
static_assert(sizeof(NvDrsApplicationV1) == 12296);

inline void CopyWideToNvU16(uint16_t (&dst)[kNvApiUnicodeStringMax], const wchar_t* src) noexcept {
  if (!src) {
    dst[0] = 0;
    return;
  }
  size_t i = 0;
  while (i + 1 < kNvApiUnicodeStringMax && src[i] != L'\0') {
    dst[i] = static_cast<uint16_t>(src[i]);
    ++i;
  }
  dst[i] = 0;
}

template <typename Fn>
inline bool ResolveNvApi(void* (__cdecl* query)(uint32_t), uint32_t id, Fn& out) noexcept {
  void* ptr = query(id);
  if (!ptr) {
    out = nullptr;
    return false;
  }
  out = reinterpret_cast<Fn>(ptr);
  return true;
}

}  // namespace detail

inline NvDrsRegisterResult EnsureNvidiaDrsProfile(
    const wchar_t* profile_name = L"NASCAR 09",
    const wchar_t* app_exe = L"nascar09.exe",
    const wchar_t* friendly_name = L"NASCAR 09") noexcept {
  using QueryInterfaceFn = void*(__cdecl*)(uint32_t);
  using InitFn = int(__cdecl*)();
  using UnloadFn = int(__cdecl*)();
  using CreateSessionFn = int(__cdecl*)(void**);
  using DestroySessionFn = int(__cdecl*)(void*);
  using LoadSettingsFn = int(__cdecl*)(void*);
  using SaveSettingsFn = int(__cdecl*)(void*);
  using CreateProfileFn = int(__cdecl*)(void*, detail::NvDrsProfileV1*, void**);
  using FindProfileByNameFn = int(__cdecl*)(void*, const uint16_t*, void**);
  using CreateAppFn = int(__cdecl*)(void*, void*, detail::NvDrsApplicationV1*);
  using FindAppByNameFn = int(__cdecl*)(void*, const uint16_t*, void**, detail::NvDrsApplicationV1*);

  HMODULE nvapi = LoadLibraryW(L"nvapi64.dll");
  if (!nvapi) {
    return {NvDrsStatus::kNotNvidia, 0, "nvapi64.dll not present"};
  }
  struct LibGuard {
    HMODULE mod;
    ~LibGuard() noexcept {
      if (mod) FreeLibrary(mod);
    }
  } lib_guard{nvapi};

  auto query = reinterpret_cast<QueryInterfaceFn>(GetProcAddress(nvapi, "nvapi_QueryInterface"));
  if (!query) {
    return {NvDrsStatus::kFailed, -1, "missing nvapi_QueryInterface"};
  }

  InitFn fn_init = nullptr;
  UnloadFn fn_unload = nullptr;
  CreateSessionFn fn_create_session = nullptr;
  DestroySessionFn fn_destroy_session = nullptr;
  LoadSettingsFn fn_load = nullptr;
  SaveSettingsFn fn_save = nullptr;
  CreateProfileFn fn_create_profile = nullptr;
  FindProfileByNameFn fn_find_profile = nullptr;
  CreateAppFn fn_create_app = nullptr;
  FindAppByNameFn fn_find_app = nullptr;

  if (!detail::ResolveNvApi(query, 0x0150E828u, fn_init) ||
      !detail::ResolveNvApi(query, 0xD22BDD7Eu, fn_unload) ||
      !detail::ResolveNvApi(query, 0x0694D52Eu, fn_create_session) ||
      !detail::ResolveNvApi(query, 0xDAD9CFF8u, fn_destroy_session) ||
      !detail::ResolveNvApi(query, 0x375DBD6Bu, fn_load) ||
      !detail::ResolveNvApi(query, 0xFCBC7E14u, fn_save) ||
      !detail::ResolveNvApi(query, 0xCC176068u, fn_create_profile) ||
      !detail::ResolveNvApi(query, 0x7E4A9A0Bu, fn_find_profile) ||
      !detail::ResolveNvApi(query, 0x4347A9DEu, fn_create_app) ||
      !detail::ResolveNvApi(query, 0xEEE566B2u, fn_find_app)) {
    return {NvDrsStatus::kFailed, -1, "missing NVAPI DRS entry point"};
  }

  int rc = fn_init();
  if (rc != 0) {
    return {NvDrsStatus::kNotNvidia, rc, "NvAPI_Initialize failed"};
  }
  struct InitGuard {
    UnloadFn fn;
    ~InitGuard() noexcept {
      if (fn) (void)fn();
    }
  } init_guard{fn_unload};

  void* session = nullptr;
  rc = fn_create_session(&session);
  if (rc != 0 || !session) {
    return {NvDrsStatus::kFailed, rc, "NvAPI_DRS_CreateSession failed"};
  }
  struct SessionGuard {
    DestroySessionFn fn;
    void* sess;
    ~SessionGuard() noexcept {
      if (fn && sess) (void)fn(sess);
    }
  } session_guard{fn_destroy_session, session};

  rc = fn_load(session);
  if (rc != 0) {
    return {NvDrsStatus::kFailed, rc, "NvAPI_DRS_LoadSettings failed"};
  }

  uint16_t exe_u16[detail::kNvApiUnicodeStringMax]{};
  detail::CopyWideToNvU16(exe_u16, app_exe);

  detail::NvDrsApplicationV1 existing_app{};
  existing_app.version = static_cast<uint32_t>(sizeof(existing_app)) | (1u << 16);
  void* profile = nullptr;
  rc = fn_find_app(session, exe_u16, &profile, &existing_app);
  if (rc == 0) {
    return {NvDrsStatus::kAlreadyRegistered, 0, "already registered"};
  }

  uint16_t profile_u16[detail::kNvApiUnicodeStringMax]{};
  detail::CopyWideToNvU16(profile_u16, profile_name);
  rc = fn_find_profile(session, profile_u16, &profile);
  if (rc != 0 || !profile) {
    detail::NvDrsProfileV1 new_prof{};
    new_prof.version = static_cast<uint32_t>(sizeof(new_prof)) | (1u << 16);
    detail::CopyWideToNvU16(new_prof.profileName, profile_name);
    new_prof.gpuSupport = 0x3u;  // GeForce + Quadro
    new_prof.isPredefined = 0u;
    rc = fn_create_profile(session, &new_prof, &profile);
    if (rc != 0 || !profile) {
      return {NvDrsStatus::kFailed, rc, "NvAPI_DRS_CreateProfile failed"};
    }
  }

  detail::NvDrsApplicationV1 new_app{};
  new_app.version = static_cast<uint32_t>(sizeof(new_app)) | (1u << 16);
  new_app.isPredefined = 0u;
  detail::CopyWideToNvU16(new_app.appName, app_exe);
  detail::CopyWideToNvU16(new_app.userFriendlyName, friendly_name);
  // Keep launcher empty so both direct and launcher launches match.
  rc = fn_create_app(session, profile, &new_app);
  if (rc != 0) {
    return {NvDrsStatus::kFailed, rc, "NvAPI_DRS_CreateApplication failed"};
  }

  rc = fn_save(session);
  if (rc != 0) {
    return {NvDrsStatus::kFailed, rc, "NvAPI_DRS_SaveSettings failed"};
  }

  return {NvDrsStatus::kRegistered, 0, "registered"};
}

#else

inline NvDrsRegisterResult EnsureNvidiaDrsProfile(
    const wchar_t* = L"NASCAR 09",
    const wchar_t* = L"nascar09.exe",
    const wchar_t* = L"NASCAR 09") noexcept {
  return {NvDrsStatus::kNotApplicable, 0, "non-Windows platform"};
}

#endif

}  // namespace n09
