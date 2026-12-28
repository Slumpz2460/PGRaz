#include "team_leader_train.h"

#include "runtime_bootstrap.h"
#include "runtime_metadata.h"
#include "scene_cache.h"
#include "shared_metadata.h"
#include "smart_battle_gen/offsets_pvp_predictor.hpp"
#include "team_leader_train_policy.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <time.h>

// Shared hook engine (serializes Dobby trampoline mutations) and Dobby itself are
// declared weak so host builds of this translation unit stay linkable. On Android
// pgrazor_hook is present in libpgrazor_core and is preferred.
extern "C" int pgrazor_hook(void *address, void *replacement, void **original)
    __attribute__((weak));
extern "C" int DobbyHook(void *address, void *replace_func, void **origin_func)
    __attribute__((weak));
extern "C" void __android_log_print(int prio, const char *tag, const char *fmt, ...)
    __attribute__((weak, format(printf, 3, 4)));

// GBL-style auto-battle loop shared with dailies.cpp (fast taps, Smart charged attacks, shields).
// The battle itself is never completed by an instant-win RPC: the game resolves it in the UI.
struct PgrSharedMetadataOutput;
int pgr_team_leader_auto_battle(uint64_t now_ms, const PgrSharedMetadataOutput *metadata);
int pgr_team_leader_close_result(uint64_t now_ms, const PgrSharedMetadataOutput *metadata);
// Safe UI navigation fallback (dailies.cpp) used when the RPC entry methods are missing.
int pgr_team_leader_ui_entry(uint64_t now_ms, const PgrSharedMetadataOutput *metadata,
                             const char *npc_template_id) __attribute__((weak));
void pgr_team_leader_ui_entry_reset() __attribute__((weak));
void pgr_team_leader_battle_reset() __attribute__((weak));
const char *pgr_team_leader_ui_entry_error() __attribute__((weak));

namespace {

using namespace pgr_shared_meta;
namespace rva = pgr_sbg::rva;
namespace off = pgr_sbg::off;

constexpr const char *kTag = "PGRazorGBL";
constexpr size_t kNpcCap = 64;
constexpr size_t kErrorCap = 96;

// Local bridge error codes (separate from the RPC Result enums).
enum LocalError {
  kLocalOk = 0,
  kLocalRuntime = 1,
  kLocalContainer = 2,
  kLocalService = 3,
  kLocalProto = 4,
  kLocalMethod = 5,
  kLocalInvoke = 6,
  kLocalPromise = 7,
  kLocalResult = 8,
  kLocalStopped = 9,
  kLocalNoServiceInstance = pgr_team_leader::kLocalNoServiceInstance,
  kLocalNullMethodInfo = pgr_team_leader::kLocalNullMethodInfo,
  kLocalEmptyOpponentId = pgr_team_leader::kLocalEmptyOpponentId,
  kLocalEmptyRoster = pgr_team_leader::kLocalEmptyRoster,
  kLocalPromiseNull = pgr_team_leader::kLocalPromiseNull,
};

struct RoundRequest {
  bool pending;
  char npc[kNpcCap];
  int32_t completed;
  int32_t target;
  int32_t cooldown_ms;
  int32_t backoff_ms;
};

struct RoundResult {
  uint64_t seq;
  int32_t active;
  int32_t done;
  int32_t start_result;
  int32_t complete_result;
  int32_t local_error;
  int32_t completed;
  int32_t target;
  int32_t cooldown_ms;
  int32_t backoff_ms;
  char npc[kNpcCap];
  char error[kErrorCap];
  char dispatch[40];
  char recovery[80];
  uint64_t started_ms;
  uint64_t finished_ms;
};

std::mutex g_mailbox_mu;
RoundRequest g_request{};
RoundResult g_latest{};
std::atomic<bool> g_busy{false};
std::atomic<bool> g_stop_requested{false};
std::atomic<uint64_t> g_seq{0};

uint64_t clock_ms() noexcept {
  timespec t{};
  clock_gettime(CLOCK_BOOTTIME, &t);
  return static_cast<uint64_t>(t.tv_sec) * 1000ULL + static_cast<uint64_t>(t.tv_nsec) / 1000000ULL;
}

void copy_text(char *out, size_t cap, const char *text) noexcept {
  if (!out || cap == 0) return;
  size_t i = 0;
  if (text) {
    while (i + 1 < cap && text[i]) {
      out[i] = text[i];
      ++i;
    }
  }
  out[i] = '\0';
}

void log_line(int prio, const char *text) noexcept {
  if (__android_log_print && text) __android_log_print(prio, kTag, "%s", text);
}

// ---------------------------------------------------------------------------
// Dobby capture hooks for the live Team Leader RPC objects.
//
// OpenTeamLeaderVNextCombatSession (0xABCEFC0) and
// CompleteTeamLeaderVNextCombatSession (0xABCF0D0) run on the game thread. Each
// hook forwards to the original trampoline and records:
//   * __this (the live CombatChallengeRpcService*)
//   * the MethodInfo* argument passed by IL2CPP
//   * the observed request proto (roster / proto source)
// CompleteNpcBattle (0xABD3A8C) additionally observes its opponentId string; the raw
// leader enum "9"/"10"/"11" is never stored as an opponentId.
//
// These hooks are separate from the 32 SMART_BATTLE_GEN Dobby hooks, which stay
// unchanged. No heap allocation runs inside any hook.
// ---------------------------------------------------------------------------
using CaptureMethodFn = void *(*)(void *, void *, void *);

struct CaptureSnapshot {
  void *rpc_service = nullptr;
  uintptr_t rpc_root = 0;
  void *open_method = nullptr;
  void *complete_method = nullptr;
  void *open_request = nullptr;
  uintptr_t open_root = 0;
  void *complete_request = nullptr;
  uintptr_t complete_root = 0;
  void *biz_service = nullptr;
  uintptr_t biz_root = 0;
  void *biz_method = nullptr;
  char opponent_id[kNpcCap]{};
  uint32_t open_hits = 0;
  uint32_t complete_hits = 0;
  uint32_t biz_hits = 0;
};

std::mutex g_cap_mu;
CaptureSnapshot g_cap{};
std::atomic<void *> g_cap_gchandle_new{nullptr};
std::atomic<void *> g_cap_gchandle_free{nullptr};
std::atomic<void *> g_orig_open{nullptr};
std::atomic<void *> g_orig_complete{nullptr};
std::atomic<void *> g_orig_biz{nullptr};
std::mutex g_cap_install_mu;
std::atomic<bool> g_cap_ready{false};
std::atomic<uint64_t> g_cap_last_attempt_ms{0};
std::atomic<uint32_t> g_cap_missing_map_logs{0};

void capture_bind_runtime(void *gchandle_new, void *gchandle_free) noexcept {
  if (gchandle_new) g_cap_gchandle_new.store(gchandle_new, std::memory_order_release);
  if (gchandle_free) g_cap_gchandle_free.store(gchandle_free, std::memory_order_release);
}

void capture_bind_runtime_from_snapshot() noexcept {
  if (g_cap_gchandle_new.load(std::memory_order_acquire) &&
      g_cap_gchandle_free.load(std::memory_order_acquire)) {
    return;
  }
  const auto *boot_api = static_cast<const PgrBootApi *>(pgrazor_runtime_bootstrap_api(1));
  if (!boot_api || !boot_api->snapshot) return;
  PgrBootBinding b{};
  if (boot_api->snapshot(&b) == PGR_BOOT_OK) {
    capture_bind_runtime(b.runtime.gchandle_new, b.runtime.gchandle_free);
  }
}

uintptr_t capture_root_locked(void *obj) noexcept {
  if (!obj) return 0;
  auto make_root = reinterpret_cast<uintptr_t (*)(void *, int)>(
      g_cap_gchandle_new.load(std::memory_order_acquire));
  return make_root ? make_root(obj, 0) : 0;
}

void capture_free_locked(uintptr_t handle) noexcept {
  if (!handle) return;
  auto free_root = reinterpret_cast<void (*)(uintptr_t)>(
      g_cap_gchandle_free.load(std::memory_order_acquire));
  if (free_root) free_root(handle);
}

// IL2CPP System.String layout on LP64: Il2CppObject header (klass, monitor) is 16
// bytes, int32 length is at +0x10 and UTF-16 chars start at +0x14. Only bounded
// printable ASCII is accepted so a malformed pointer cannot overrun the buffer.
bool read_managed_string_layout(const void *str, char *out, size_t cap) noexcept {
  if (!out || cap == 0) return false;
  out[0] = '\0';
  if (!str) return false;
  const char *base = static_cast<const char *>(str);
  int32_t len = 0;
  std::memcpy(&len, base + 0x10, sizeof(len));
  if (len <= 0 || len > 128) return false;
  size_t n = 0;
  for (int32_t i = 0; i < len; ++i) {
    uint16_t ch = 0;
    std::memcpy(&ch, base + 0x14 + static_cast<size_t>(i) * sizeof(uint16_t), sizeof(ch));
    if (ch < 0x20 || ch > 0x7e || n + 1 >= cap) return false;
    out[n++] = static_cast<char>(ch);
  }
  out[n] = '\0';
  return n > 0;
}

void capture_store_rooted_locked(void *&slot, uintptr_t &root, void *obj) noexcept {
  if (!obj || obj == slot) return;
  const uintptr_t next_root = capture_root_locked(obj);
  const uintptr_t old_root = root;
  slot = obj;
  root = next_root;
  capture_free_locked(old_root);
}

void capture_store_opponent_locked(const char *value) noexcept {
  if (!value || !value[0] || pgr_team_leader::is_raw_template_id(value)) return;
  copy_text(g_cap.opponent_id, sizeof(g_cap.opponent_id), value);
}

void log_capture_hit(const char *name, uint64_t rva_value, uint32_t hits, void *service,
                     void *method_info, const char *npc, const char *opponent) noexcept {
  if (!__android_log_print) return;
  if (hits != 1 && (hits % 100) != 0) return;
  char line[224];
  std::snprintf(line, sizeof(line),
                "op=NpcTrainCapture name=%s rva=0x%llx hits=%u service=0x%llx "
                "method_info=0x%llx npc=%s opponent_id=%s",
                name, static_cast<unsigned long long>(rva_value), hits,
                static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(service)),
                static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(method_info)),
                npc && npc[0] ? npc : "-", opponent && opponent[0] ? opponent : "-");
  __android_log_print(4, kTag, "%s", line);
}

void *hook_open_team_leader(void *self, void *request, void *method_info) noexcept {
  char npc[kNpcCap]{};
  if (request) {
    const void *npc_ref = nullptr;
    std::memcpy(&npc_ref, static_cast<const char *>(request) + off::StartTeamLeaderBattleProto::kNpcTemplateId,
                sizeof(npc_ref));
    if (!read_managed_string_layout(npc_ref, npc, sizeof(npc))) npc[0] = '\0';
  }
  uint32_t hits = 0;
  {
    std::lock_guard<std::mutex> lock(g_cap_mu);
    capture_store_rooted_locked(g_cap.rpc_service, g_cap.rpc_root, self);
    if (method_info) g_cap.open_method = method_info;
    capture_store_rooted_locked(g_cap.open_request, g_cap.open_root, request);
    hits = ++g_cap.open_hits;
  }
  log_capture_hit("OpenTeamLeaderVNextCombatSession",
                  rva::CombatChallengeRpcService::kOpenTeamLeaderVNextCombatSession, hits, self,
                  method_info, npc, "");
  auto orig = g_orig_open.load(std::memory_order_acquire);
  if (!orig) return nullptr;
  return reinterpret_cast<CaptureMethodFn>(orig)(self, request, method_info);
}

void *hook_complete_team_leader(void *self, void *request, void *method_info) noexcept {
  char npc[kNpcCap]{};
  if (request) {
    const void *npc_ref = nullptr;
    std::memcpy(&npc_ref, static_cast<const char *>(request) + off::CompleteTeamLeaderBattleProto::kNpcTemplateId,
                sizeof(npc_ref));
    if (!read_managed_string_layout(npc_ref, npc, sizeof(npc))) npc[0] = '\0';
  }
  uint32_t hits = 0;
  {
    std::lock_guard<std::mutex> lock(g_cap_mu);
    capture_store_rooted_locked(g_cap.rpc_service, g_cap.rpc_root, self);
    if (method_info) g_cap.complete_method = method_info;
    capture_store_rooted_locked(g_cap.complete_request, g_cap.complete_root, request);
    hits = ++g_cap.complete_hits;
  }
  log_capture_hit("CompleteTeamLeaderVNextCombatSession",
                  rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSession, hits, self,
                  method_info, npc, "");
  auto orig = g_orig_complete.load(std::memory_order_acquire);
  if (!orig) return nullptr;
  return reinterpret_cast<CaptureMethodFn>(orig)(self, request, method_info);
}

void *hook_complete_npc_battle(void *self, void *opponent_string, void *method_info) noexcept {
  char observed[kNpcCap]{};
  char stored[kNpcCap]{};
  if (read_managed_string_layout(opponent_string, observed, sizeof(observed))) {
    const bool raw_enum = pgr_team_leader::is_raw_template_id(observed);
    uint32_t hits = 0;
    {
      std::lock_guard<std::mutex> lock(g_cap_mu);
      if (!raw_enum) capture_store_opponent_locked(observed);
      copy_text(stored, sizeof(stored), g_cap.opponent_id);
      hits = ++g_cap.biz_hits;
      capture_store_rooted_locked(g_cap.biz_service, g_cap.biz_root, self);
      if (method_info) g_cap.biz_method = method_info;
    }
    log_capture_hit("CompleteNpcBattle", rva::CombatChallengeService::kCompleteNpcBattle, hits, self,
                    method_info, raw_enum ? "raw_enum_rejected" : "-", stored);
  } else {
    uint32_t hits = 0;
    {
      std::lock_guard<std::mutex> lock(g_cap_mu);
      hits = ++g_cap.biz_hits;
      capture_store_rooted_locked(g_cap.biz_service, g_cap.biz_root, self);
      if (method_info) g_cap.biz_method = method_info;
      copy_text(stored, sizeof(stored), g_cap.opponent_id);
    }
    log_capture_hit("CompleteNpcBattle", rva::CombatChallengeService::kCompleteNpcBattle, hits, self,
                    method_info, "-", stored);
  }
  auto orig = g_orig_biz.load(std::memory_order_acquire);
  if (!orig) return nullptr;
  return reinterpret_cast<CaptureMethodFn>(orig)(self, opponent_string, method_info);
}

bool resolve_libil2cpp_mapping_local(uintptr_t &base, uintptr_t &end) noexcept {
  FILE *maps = std::fopen("/proc/self/maps", "re");
  if (!maps) return false;
  char line[512];
  uintptr_t lowest = UINTPTR_MAX;
  uintptr_t highest = 0;
  while (std::fgets(line, sizeof(line), maps)) {
    unsigned long long start = 0, finish = 0, offset = 0;
    char perms[8] = {};
    char dev[16] = {};
    unsigned long long inode = 0;
    char path[256] = {};
    const int fields = std::sscanf(line, "%llx-%llx %7s %llx %15s %llu %255[^\n]", &start, &finish,
                                   perms, &offset, dev, &inode, path);
    if (fields < 4 || finish <= start) continue;
    const char *name = path;
    while (*name == ' ' || *name == '\t') ++name;
    if (fields < 7 || !*name) continue;
    const char *slash = std::strrchr(name, '/');
    const char *base_name = slash ? slash + 1 : name;
    if (std::strcmp(base_name, "libil2cpp.so") != 0) continue;
    const uintptr_t s = static_cast<uintptr_t>(start);
    const uintptr_t e = static_cast<uintptr_t>(finish);
    if (s < lowest) lowest = s;
    if (e > highest) highest = e;
  }
  std::fclose(maps);
  if (lowest == UINTPTR_MAX || highest <= lowest) return false;
  base = lowest;
  end = highest;
  return true;
}

void ensure_capture_hooks() noexcept {
  if (g_cap_ready.load(std::memory_order_acquire)) return;
  const uint64_t now = clock_ms();
  const uint64_t last = g_cap_last_attempt_ms.load(std::memory_order_relaxed);
  if (last && now && now - last < 5000ULL) return;
  std::lock_guard<std::mutex> lock(g_cap_install_mu);
  if (g_cap_ready.load(std::memory_order_acquire)) return;
  const uint64_t locked_now = clock_ms();
  const uint64_t locked_last = g_cap_last_attempt_ms.load(std::memory_order_relaxed);
  if (locked_last && locked_now && locked_now - locked_last < 5000ULL) return;
  g_cap_last_attempt_ms.store(locked_now ? locked_now : 1, std::memory_order_relaxed);

  uintptr_t base = 0, end = 0;
  if (!resolve_libil2cpp_mapping_local(base, end)) {
    const uint32_t count = g_cap_missing_map_logs.fetch_add(1, std::memory_order_relaxed) + 1;
    if (count <= 3 || (count % 30) == 0) {
      char line[160];
      std::snprintf(line, sizeof(line),
                    "op=NpcTrainCaptureHook mapping=missing attempt=%u hooks=0x%llx,0x%llx,0x%llx",
                    count,
                    static_cast<unsigned long long>(rva::CombatChallengeRpcService::kOpenTeamLeaderVNextCombatSession),
                    static_cast<unsigned long long>(rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSession),
                    static_cast<unsigned long long>(rva::CombatChallengeService::kCompleteNpcBattle));
      log_line(5, line);
    }
    return;
  }
  const uint64_t size = static_cast<uint64_t>(end - base);
  struct HookSpec {
    const char *name;
    uint64_t rva;
    void *replacement;
    std::atomic<void *> *original;
  };
  HookSpec specs[] = {
      {"OpenTeamLeaderVNextCombatSession",
       rva::CombatChallengeRpcService::kOpenTeamLeaderVNextCombatSession,
       reinterpret_cast<void *>(&hook_open_team_leader), &g_orig_open},
      {"CompleteTeamLeaderVNextCombatSession",
       rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSession,
       reinterpret_cast<void *>(&hook_complete_team_leader), &g_orig_complete},
      {"CompleteNpcBattle", rva::CombatChallengeService::kCompleteNpcBattle,
       reinterpret_cast<void *>(&hook_complete_npc_battle), &g_orig_biz},
  };
  int armed = 0;
  int total = 0;
  int failed_rc = 0;
  for (HookSpec &spec : specs) {
    ++total;
    if (spec.original->load(std::memory_order_acquire)) {
      ++armed;
      continue;
    }
    if (!pgr_sbg::rva_in_module(spec.rva, base, size)) {
      if (failed_rc == 0) failed_rc = -2;
      char line[224];
      std::snprintf(line, sizeof(line),
                    "op=NpcTrainCaptureHook name=%s rva=0x%llx rc=-2 armed=0 reason=out_of_range",
                    spec.name, static_cast<unsigned long long>(spec.rva));
      log_line(5, line);
      continue;
    }
    void *target = reinterpret_cast<void *>(base + static_cast<uintptr_t>(spec.rva));
    void *original = nullptr;
    int rc = -1;
    if (pgrazor_hook) {
      rc = pgrazor_hook(target, spec.replacement, &original);
    } else if (DobbyHook) {
      rc = DobbyHook(target, spec.replacement, &original);
    }
    if (rc == 0 && original) {
      spec.original->store(original, std::memory_order_release);
      ++armed;
      char line[224];
      std::snprintf(line, sizeof(line),
                    "op=NpcTrainCaptureHook name=%s rva=0x%llx rc=0 armed=1 backend=dobby",
                    spec.name, static_cast<unsigned long long>(spec.rva));
      log_line(4, line);
    } else {
      if (failed_rc == 0) failed_rc = rc != 0 ? rc : -1;
      char line[224];
      std::snprintf(line, sizeof(line),
                    "op=NpcTrainCaptureHook name=%s rva=0x%llx rc=%d armed=0 backend=dobby",
                    spec.name, static_cast<unsigned long long>(spec.rva), rc);
      log_line(5, line);
    }
  }
  g_cap_ready.store(armed == total, std::memory_order_release);
  char line[256];
  std::snprintf(line, sizeof(line),
                "op=NpcTrainCaptureHooks armed=%d total=%d rc=%d backend=dobby "
                "open=0x%llx complete=0x%llx npc_complete=0x%llx",
                armed, total, armed == total ? 0 : (failed_rc != 0 ? failed_rc : -1),
                static_cast<unsigned long long>(rva::CombatChallengeRpcService::kOpenTeamLeaderVNextCombatSession),
                static_cast<unsigned long long>(rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSession),
                static_cast<unsigned long long>(rva::CombatChallengeService::kCompleteNpcBattle));
  log_line(4, line);
}

void capture_snapshot(CaptureSnapshot &out) noexcept {
  std::lock_guard<std::mutex> lock(g_cap_mu);
  out = g_cap;
}

// ---------------------------------------------------------------------------
// IL2CPP metadata helpers.
// ---------------------------------------------------------------------------
void *exp_fn(const PgrBootBinding &b, const char *name) noexcept {
  if (!b.handle || !name) return nullptr;
  return dlsym(b.handle, name);
}

void *invoke_ex(const PgrBootBinding &b, void *method, void *obj, void **args, bool *ok) noexcept {
  if (ok) *ok = false;
  if (!method || !b.runtime.runtime_invoke) return nullptr;
  void *exc = nullptr;
  auto call = reinterpret_cast<void *(*)(void *, void *, void **, void **)>(b.runtime.runtime_invoke);
  void *out = call(method, obj, args, &exc);
  if (exc) return nullptr;
  if (ok) *ok = true;
  return out;
}

void *invoke(const PgrBootBinding &b, void *method, void *obj, void **args) noexcept {
  return invoke_ex(b, method, obj, args, nullptr);
}

void *class_of(const PgrBootBinding &b, void *obj) noexcept {
  if (!obj || !b.runtime.object_get_class) return nullptr;
  auto get_class = reinterpret_cast<void *(*)(void *)>(b.runtime.object_get_class);
  return get_class(obj);
}

const char *class_name(const PgrBootBinding &b, void *klass) noexcept {
  if (!klass) return nullptr;
  auto get_name = reinterpret_cast<const char *(*)(void *)>(exp_fn(b, "il2cpp_class_get_name"));
  return get_name ? get_name(klass) : nullptr;
}

uintptr_t root_new(const PgrBootBinding &b, void *obj) noexcept {
  if (!obj || !b.runtime.gchandle_new) return 0;
  auto make_root = reinterpret_cast<uintptr_t (*)(void *, int)>(b.runtime.gchandle_new);
  return make_root(obj, 0);
}

void root_free(const PgrBootBinding &b, uintptr_t handle) noexcept {
  if (handle && b.runtime.gchandle_free) {
    auto free_root = reinterpret_cast<void (*)(uintptr_t)>(b.runtime.gchandle_free);
    free_root(handle);
  }
}

void *root_get(const PgrBootBinding &b, uintptr_t handle) noexcept {
  if (!handle || !b.runtime.gchandle_get_target) return nullptr;
  auto get_target = reinterpret_cast<void *(*)(uintptr_t)>(b.runtime.gchandle_get_target);
  return get_target(handle);
}

void *try_class(const char *ns, const char *name) noexcept {
  if (!ns || !name) return nullptr;
  const auto *api = static_cast<const PgrMetaApi *>(pgrazor_runtime_metadata_api(1));
  if (!api || !api->resolve_class) return nullptr;
  PgrMetaClassQuery query{};
  query.version = 1;
  query.size = sizeof(query);
  query.name_space = ns;
  query.name = name;
  query.canonical_match = PGR_MD_MATCH_EXACT;
  PgrMetaClassResult result{};
  if (api->resolve_class(&query, &result) != PGR_MD_OK) return nullptr;
  return const_cast<void *>(result.klass);
}

void *find_method(const PgrBootBinding &b, void *klass, const char *name, int argc,
                  uint64_t rva_value) noexcept {
  if (!klass) return nullptr;
  if (b.meta.class_get_method_from_name && name) {
    auto lookup = reinterpret_cast<void *(*)(void *, const char *, int)>(b.meta.class_get_method_from_name);
    void *method = lookup(klass, name, argc);
    if (method) return method;
  }
  // Null-safe metadata scan. Some 0.441.2 builds expose class_get_methods but omit
  // method_get_name; the RVA scan must still run rather than dead-ending on null_method_info.
  if (!b.meta.class_get_methods || !b.meta.method_get_param_count) return nullptr;
  auto get_methods = reinterpret_cast<void *(*)(void *, void **)>(b.meta.class_get_methods);
  auto param_count = reinterpret_cast<uint32_t (*)(void *)>(b.meta.method_get_param_count);
  auto get_name = b.meta.method_get_name
      ? reinterpret_cast<const char *(*)(void *)>(b.meta.method_get_name) : nullptr;
  auto debug_info = b.meta.debug_get_method_info
      ? reinterpret_cast<bool (*)(void *, void *)>(b.meta.debug_get_method_info) : nullptr;
  void *iter = nullptr;
  for (int scanned = 0; scanned < 512; ++scanned) {
    void *candidate = get_methods(klass, &iter);
    if (!candidate) break;
    if (param_count(candidate) != static_cast<uint32_t>(argc)) continue;
    if (get_name && name) {
      const char *candidate_name = get_name(candidate);
      if (candidate_name && std::strcmp(candidate_name, name) == 0) return candidate;
    }
    if (rva_value && debug_info && b.module_base) {
      uintptr_t info[4] = {0, 0, 0, 0};
      if (debug_info(candidate, info) &&
          info[0] == reinterpret_cast<uintptr_t>(b.module_base) + static_cast<uintptr_t>(rva_value)) {
        return candidate;
      }
    }
  }
  return nullptr;
}

// Legacy Team Leader/npc battle entry names kept as a fallback when the 0.441.2
// VNext Open method is unavailable or not yet named by the metadata scan.
void *find_legacy_open(const PgrBootBinding &b, void *klass) noexcept {
  static const char *const names[] = {
      "OpenNpcBattle", "StartNpcBattle", "StartTeamLeaderBattle", "OpenTeamLeaderBattle"};
  for (const char *name : names) {
    void *method = find_method(b, klass, name, 1, 0);
    if (method) return method;
  }
  return nullptr;
}

void *field_from_name(const PgrBootBinding &b, void *klass, const char *name) noexcept {
  if (!klass || !name || !b.meta.class_get_field_from_name) return nullptr;
  auto find = reinterpret_cast<void *(*)(void *, const char *)>(b.meta.class_get_field_from_name);
  return find(klass, name);
}

size_t field_offset_of(const PgrBootBinding &b, void *field) noexcept {
  if (!field || !b.meta.field_get_offset) return static_cast<size_t>(-1);
  return reinterpret_cast<size_t (*)(void *)>(b.meta.field_get_offset)(field);
}

void *type_object(const PgrBootBinding &b, void *klass) noexcept {
  if (!klass || !b.meta.class_get_type) return nullptr;
  auto get_type_object = reinterpret_cast<void *(*)(void *)>(exp_fn(b, "il2cpp_type_get_object"));
  auto class_get_type_fn = reinterpret_cast<void *(*)(void *)>(b.meta.class_get_type);
  if (!get_type_object) return nullptr;
  void *type = class_get_type_fn(klass);
  return type ? get_type_object(type) : nullptr;
}

void *resolve_from_container(const PgrBootBinding &b, const PgrSharedMetadataOutput *md,
                             void *contract) noexcept {
  if (!md || !contract) return nullptr;
  void *map_class = const_cast<void *>(md->opt_handles[H_IL_MAP]);
  void *find_method_ptr = const_cast<void *>(md->opt_handles[H_IL_FIND_M]);
  void *container_method = const_cast<void *>(md->opt_handles[H_IL_CONTAINER_M]);
  void *resolve_method = const_cast<void *>(md->opt_handles[H_IL_RESOLVE_M]);
  if (!map_class || !find_method_ptr || !container_method || !resolve_method) return nullptr;
  void *map = pgr_scene_map(map_class, find_method_ptr);
  if (!map) return nullptr;
  void *container = invoke(b, container_method, map, nullptr);
  if (!container) return nullptr;
  void *target = type_object(b, contract);
  if (!target) return nullptr;
  void *args[] = {target};
  return invoke(b, resolve_method, container, args);
}

void *resolve_named(const PgrBootBinding &b, const PgrSharedMetadataOutput *md,
                    const char *ns, const char *name) noexcept {
  void *contract = try_class(ns, name);
  if (!contract) return nullptr;
  return resolve_from_container(b, md, contract);
}

void *find_rpc_field(const PgrBootBinding &b, void *business) noexcept {
  if (!business) return nullptr;
  void *klass = class_of(b, business);
  if (!klass) return nullptr;
  auto get_fields = reinterpret_cast<void *(*)(void *, void **)>(exp_fn(b, "il2cpp_class_get_fields"));
  if (!get_fields || !b.meta.field_get_type || !b.meta.type_get_name || !b.runtime.field_get_value) return nullptr;
  auto field_flags = reinterpret_cast<int (*)(void *)>(b.meta.field_get_flags);
  auto field_type = reinterpret_cast<void *(*)(void *)>(b.meta.field_get_type);
  auto type_name = reinterpret_cast<char *(*)(void *)>(b.meta.type_get_name);
  auto mem_free = reinterpret_cast<void (*)(void *)>(b.meta.mem_free);
  void *iter = nullptr;
  while (void *field = get_fields(klass, &iter)) {
    if (field_flags && (field_flags(field) & 0x10)) continue;
    char *allocated = type_name(field_type(field));
    const bool looks_like_rpc = allocated &&
        (std::strstr(allocated, "CombatChallengeRpcService") != nullptr ||
         std::strstr(allocated, "RpcService") != nullptr);
    if (allocated && mem_free) mem_free(allocated);
    if (!looks_like_rpc) continue;
    void *child = nullptr;
    auto get_value = reinterpret_cast<void (*)(void *, void *, void *)>(b.runtime.field_get_value);
    get_value(business, field, &child);
    if (!child) continue;
    void *child_class = class_of(b, child);
    const char *name = class_name(b, child_class);
    if (!name) continue;
    if (std::strstr(name, "CombatChallengeRpcService") != nullptr ||
        find_method(b, child_class, "OpenTeamLeaderVNextCombatSession", 1,
                    rva::CombatChallengeRpcService::kOpenTeamLeaderVNextCombatSession) ||
        find_legacy_open(b, child_class)) {
      return child;
    }
  }
  return nullptr;
}

void *resolve_start_proto(const PgrBootBinding &b) noexcept {
  static const char *namespaces[] = {
      "Holoholo.Rpc", "Niantic.Holoholo.Combat.Challenge", "Niantic.Holoholo.Combat"};
  for (const char *ns : namespaces) {
    void *klass = try_class(ns, "StartTeamLeaderBattleProto");
    if (!klass) continue;
    void *npc_field = field_from_name(b, klass, "NpcTemplateId");
    if (npc_field && field_offset_of(b, npc_field) != off::StartTeamLeaderBattleProto::kNpcTemplateId) {
      continue;
    }
    if (npc_field) return klass;
  }
  return nullptr;
}

void *resolve_complete_proto(const PgrBootBinding &b) noexcept {
  static const char *namespaces[] = {
      "Holoholo.Rpc", "Niantic.Holoholo.Combat.Challenge", "Niantic.Holoholo.Combat"};
  for (const char *ns : namespaces) {
    void *klass = try_class(ns, "CompleteTeamLeaderBattleProto");
    if (!klass) continue;
    void *npc_field = field_from_name(b, klass, "NpcTemplateId");
    if (npc_field && field_offset_of(b, npc_field) != off::CompleteTeamLeaderBattleProto::kNpcTemplateId) {
      continue;
    }
    if (npc_field) return klass;
  }
  return nullptr;
}

bool set_object_field(const PgrBootBinding &b, void *obj, void *field, void *value) noexcept {
  if (!obj || !field || !value) return false;
  auto set_obj = reinterpret_cast<void (*)(void *, void *, void *)>(
      exp_fn(b, "il2cpp_field_set_value_object"));
  if (set_obj) {
    set_obj(obj, field, value);
    return true;
  }
  if (b.runtime.field_set_value) {
    auto set_value = reinterpret_cast<void (*)(void *, void *, void *)>(b.runtime.field_set_value);
    set_value(obj, field, &value);
    return true;
  }
  return false;
}

void *build_proto(const PgrBootBinding &b, void *klass, const char *npc, size_t npc_offset) noexcept {
  if (!klass || !npc || !b.runtime.object_new || !b.runtime.string_new) return nullptr;
  auto create = reinterpret_cast<void *(*)(void *)>(b.runtime.object_new);
  void *obj = create(klass);
  if (!obj) return nullptr;
  uintptr_t holder = root_new(b, obj);
  void *ctor = find_method(b, klass, ".ctor", 0, 0);
  if (!ctor) {
    root_free(b, holder);
    return nullptr;
  }
  bool ctor_ok = false;
  invoke_ex(b, ctor, obj, nullptr, &ctor_ok);
  if (!ctor_ok) {
    root_free(b, holder);
    return nullptr;
  }
  auto string_new = reinterpret_cast<void *(*)(const char *)>(b.runtime.string_new);
  void *npc_string = string_new(npc);
  if (!npc_string) {
    root_free(b, holder);
    return nullptr;
  }
  void *field = field_from_name(b, klass, "NpcTemplateId");
  const bool field_ok = field && field_offset_of(b, field) == npc_offset;
  if (field_ok && set_object_field(b, obj, field, npc_string)) {
    // Managed reference stored through the GC write barrier.
  } else {
    // Verified proto layout: NpcTemplateId is a reference field at this exact offset.
    std::memcpy(static_cast<char *>(obj) + npc_offset, &npc_string, sizeof(npc_string));
  }
  root_free(b, holder);
  return obj;
}

bool read_result_code(const PgrBootBinding &b, void *out_proto, size_t offset, int *code) noexcept {
  if (code) *code = -1;
  if (!out_proto || !code) return false;
  if (offset < 0x10 || offset > 0x1000) return false;
  void *klass = class_of(b, out_proto);
  if (!klass) return false;
  void *field = field_from_name(b, klass, "Result");
  const bool field_ok = field && field_offset_of(b, field) == offset;
  if (field_ok && b.runtime.field_get_value) {
    int32_t value = 0;
    auto get_value = reinterpret_cast<void (*)(void *, void *, void *)>(b.runtime.field_get_value);
    get_value(out_proto, field, &value);
    *code = value;
    return true;
  }
  // Verified out-proto layout: Result is an int32 at this exact offset.
  *code = *reinterpret_cast<const int32_t *>(reinterpret_cast<const char *>(out_proto) + offset);
  return true;
}

struct OwnerState {
  bool active = false;
  int stage = 0;  // 1 start pending, 2 start wait, 3 complete pending, 4 complete wait
  uint64_t owner_tid = 0;
  uint64_t started_ms = 0;
  char npc[kNpcCap]{};
  int32_t completed = 0;
  int32_t target = 0;
  int32_t cooldown_ms = 0;
  int32_t backoff_ms = 0;
  bool fallback_complete = false;
  uint64_t battle_started_ms = 0;
  uint64_t result_seen_ms = 0;
  PgrBootBinding boot{};
  const PgrSharedMetadataOutput *md = nullptr;
  uintptr_t h_rpc = 0;
  uintptr_t h_biz = 0;
  uintptr_t h_promise = 0;
  void *rpc_obj = nullptr;
  void *rpc_class = nullptr;
  void *biz_obj = nullptr;
  void *biz_class = nullptr;
  void *m_open = nullptr;
  void *m_open_legacy = nullptr;
  void *m_complete = nullptr;
  void *m_npc_complete = nullptr;
  bool legacy_open_used = false;
  void *cls_start = nullptr;
  void *cls_complete = nullptr;
  bool p_fields_ready = false;
  void *p_complete = nullptr;
  void *p_error = nullptr;
  void *p_value = nullptr;
  // Dobby capture state adopted on the owner thread.
  uintptr_t h_cap_service = 0;
  void *cap_service = nullptr;
  void *cap_open_method = nullptr;
  void *cap_complete_method = nullptr;
  uintptr_t h_obs_start = 0;
  void *obs_start = nullptr;
  uintptr_t h_obs_complete = 0;
  void *obs_complete = nullptr;
  bool has_roster = false;
  int32_t roster_count = 0;
  char opponent_id[kNpcCap]{};
  char opponent_source[32]{};
  uint32_t cap_open_hits = 0;
  uint32_t cap_complete_hits = 0;
  uint32_t cap_biz_hits = 0;
  // UI fallback (null_method_info): navigate the Battle hub and leader selection instead of
  // pausing; the GBL-style auto-battle battle loop still resolves the win legitimately.
  bool ui_fallback = false;
  int ui_error_code = 0;
  char ui_reason[kErrorCap]{};
};

OwnerState g_state;

// Clear UI-entry and shared auto-battle state after any terminal round (done, timeout, pause).
// Runs on the owner thread only; weak symbols keep host tests linkable without dailies.cpp.
void clear_training_activity() noexcept {
  if (pgr_team_leader_ui_entry_reset) pgr_team_leader_ui_entry_reset();
  if (pgr_team_leader_battle_reset) pgr_team_leader_battle_reset();
}

const char *dispatch_label(const OwnerState &s) noexcept {
  if (s.legacy_open_used) return s.fallback_complete ? "legacy_open+legacy_complete" : "legacy_open+vnext_complete";
  if (s.fallback_complete) return "vnext_open+legacy_complete";
  if (s.m_open && s.m_complete) return "vnext";
  if (s.m_open && s.m_npc_complete) return "vnext_open+legacy_complete_ready";
  if (s.m_open) return "vnext_open_only";
  if (s.m_open_legacy && s.m_npc_complete) return "legacy_open+legacy_complete_ready";
  if (s.m_open_legacy) return "legacy_open_only";
  if (s.m_npc_complete) return "legacy_complete_only";
  return "unresolved";
}

const char *recovery_diagnostic(int local_error, const char *reason, const char *detail) noexcept {
  if (local_error == kLocalOk) return "none";
  if (detail && detail[0]) {
    const char *ui = pgr_team_leader::ui_recovery_hint(detail);
    if (ui && ui[0]) return ui;
  }
  if (reason && std::strncmp(reason, "ui_", 3) == 0) {
    const char *ui = pgr_team_leader::ui_recovery_hint(reason);
    if (ui && ui[0]) return ui;
  }
  const char *base = pgr_team_leader::local_error_recovery(local_error);
  return (base && base[0]) ? base : "check_log_and_retry";
}

void publish_result(OwnerState &s, int start_result, int complete_result, int local_error,
                    const char *error, const char *recovery_override = nullptr) noexcept {
  if (s.h_promise) {
    root_free(s.boot, s.h_promise);
    s.h_promise = 0;
  }
  s.p_fields_ready = false;
  s.p_complete = s.p_error = s.p_value = nullptr;
  s.active = false;
  s.stage = 0;
  RoundResult result{};
  result.seq = ++g_seq;
  result.active = 0;
  result.done = 1;
  result.start_result = start_result;
  result.complete_result = complete_result;
  result.local_error = local_error;
  result.completed = s.completed;
  result.target = s.target;
  result.cooldown_ms = s.cooldown_ms;
  result.backoff_ms = s.backoff_ms;
  copy_text(result.npc, sizeof(result.npc), s.npc);
  copy_text(result.error, sizeof(result.error), error ? error : "");
  copy_text(result.dispatch, sizeof(result.dispatch), dispatch_label(s));
  const char *recovery = (recovery_override && recovery_override[0])
      ? recovery_override : recovery_diagnostic(local_error, error, nullptr);
  copy_text(result.recovery, sizeof(result.recovery), recovery ? recovery : "check_log_and_retry");
  result.started_ms = s.started_ms;
  result.finished_ms = clock_ms();
  {
    std::lock_guard<std::mutex> lock(g_mailbox_mu);
    g_latest = result;
  }
  clear_training_activity();
  g_busy.store(false);
  if (local_error != kLocalOk && __android_log_print) {
    __android_log_print(4, kTag,
                        "op=NpcTrainError NpcTemplateId=%s local_error=%d error=%s dispatch=%s recovery=%s build=%s",
                        s.npc, local_error, error ? error : "", result.dispatch, result.recovery,
                        pgr_team_leader::kGameBuildLabel);
  }
}

// Safe teardown of every rooted object/method captured for the failed round. Keeps only
// the round bookkeeping (npc/completed/target/ms) so publish_result can still report it.
void teardown_round(OwnerState &s) noexcept {
  if (s.h_promise) {
    root_free(s.boot, s.h_promise);
    s.h_promise = 0;
  }
  if (s.h_rpc) {
    root_free(s.boot, s.h_rpc);
    s.h_rpc = 0;
  }
  if (s.h_biz) {
    root_free(s.boot, s.h_biz);
    s.h_biz = 0;
  }
  if (s.h_obs_start) {
    root_free(s.boot, s.h_obs_start);
    s.h_obs_start = 0;
  }
  if (s.h_obs_complete) {
    root_free(s.boot, s.h_obs_complete);
    s.h_obs_complete = 0;
  }
  s.rpc_obj = nullptr;
  s.rpc_class = nullptr;
  s.m_open = nullptr;
  s.m_open_legacy = nullptr;
  s.m_complete = nullptr;
  s.legacy_open_used = false;
  s.biz_obj = nullptr;
  s.biz_class = nullptr;
  s.m_npc_complete = nullptr;
  s.cls_start = nullptr;
  s.cls_complete = nullptr;
  s.obs_start = nullptr;
  s.obs_complete = nullptr;
  s.cap_open_method = nullptr;
  s.cap_complete_method = nullptr;
  s.p_fields_ready = false;
  s.p_complete = s.p_error = s.p_value = nullptr;
  s.has_roster = false;
  s.roster_count = 0;
  s.opponent_id[0] = '\0';
  s.opponent_source[0] = '\0';
  s.fallback_complete = false;
  s.battle_started_ms = 0;
  s.result_seen_ms = 0;
  s.ui_fallback = false;
  s.ui_error_code = 0;
  s.ui_reason[0] = '\0';
  clear_training_activity();
  s.active = false;
  s.stage = 0;
}

void publish_guard_failure(OwnerState &s, int start_result, int local_error,
                           const char *reason, const char *caller = "tick",
                           const char *key = "", const char *detail = nullptr) noexcept {
  const bool capture_pending = pgr_team_leader::is_capture_pending(local_error);
  const char *recovery = recovery_diagnostic(local_error, reason, detail);
  if (__android_log_print) {
    __android_log_print(4, kTag,
                        "op=NpcTrainGuard NpcTemplateId=%s reason=%s local_error=%d caller=%s key=%s recovery=%s detail=%s build=%s dispatch=%s",
                        s.npc, reason ? reason : "", local_error,
                        caller ? caller : "unknown", key && key[0] ? key : "unknown",
                        recovery ? recovery : "check_log_and_retry",
                        detail && detail[0] ? detail : "none",
                        pgr_team_leader::kGameBuildLabel, dispatch_label(s));
    if (capture_pending) {
      __android_log_print(4, kTag,
                          "op=NpcTrainCapturePending NpcTemplateId=%s reason=%s local_error=%d caller=%s key=%s build=%s status=capture_pending recovery=open_team_leader_battle_once_or_retry dispatch=%s",
                          s.npc, reason ? reason : "", local_error,
                          caller ? caller : "unknown", key && key[0] ? key : "unknown",
                          pgr_team_leader::kGameBuildLabel, dispatch_label(s));
    }
  }
  // Keep the captured RPC service/method roots for null_method_info. Tearing them down here
  // caused every retry to lose the live capture; preserving them lets the next round adopt
  // VNext or legacy methods as soon as the metadata hooks supply them.
  (void)capture_pending;
  publish_result(s, start_result, -1, local_error, reason, recovery);
}

void abort_round(OwnerState &s) noexcept {
  if (s.h_promise) {
    root_free(s.boot, s.h_promise);
    s.h_promise = 0;
  }
  s.p_fields_ready = false;
  s.p_complete = s.p_error = s.p_value = nullptr;
  s.active = false;
  s.stage = 0;
  clear_training_activity();
  std::lock_guard<std::mutex> lock(g_mailbox_mu);
  g_request.pending = false;
  g_latest.active = 0;
  g_busy.store(false);
}

// ---------------------------------------------------------------------------
// Capture adoption + pre-check guard helpers (cold owner thread only).
// ---------------------------------------------------------------------------
bool name_has_token(const char *name, const char *token) noexcept {
  if (!name || !token) return false;
  const size_t n = std::strlen(name);
  const size_t t = std::strlen(token);
  if (t == 0 || n < t) return false;
  for (size_t i = 0; i + t <= n; ++i) {
    size_t j = 0;
    while (j < t) {
      char a = name[i + j];
      char b = token[j];
      if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
      if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
      if (a != b) break;
      ++j;
    }
    if (j == t) return true;
  }
  return false;
}

void set_opponent_id(OwnerState &s, const char *value, const char *source, bool prefixed) noexcept {
  if (!value || !value[0]) return;
  if (pgr_team_leader::is_raw_template_id(value)) return;
  if (s.npc[0] && std::strcmp(value, s.npc) == 0) return;
  if (s.opponent_id[0] && !prefixed) return;
  copy_text(s.opponent_id, sizeof(s.opponent_id), value);
  copy_text(s.opponent_source, sizeof(s.opponent_source), source ? source : "observed");
}

void observe_opponent_fields(OwnerState &s, void *obj, const char *source_prefix) noexcept {
  if (!obj || !s.boot.handle) return;
  void *klass = class_of(s.boot, obj);
  if (!klass) return;
  auto get_fields = reinterpret_cast<void *(*)(void *, void **)>(
      exp_fn(s.boot, "il2cpp_class_get_fields"));
  auto field_name = reinterpret_cast<const char *(*)(void *)>(
      exp_fn(s.boot, "il2cpp_field_get_name"));
  if (!get_fields || !field_name || !s.boot.meta.field_get_flags ||
      !s.boot.runtime.field_get_value) {
    return;
  }
  auto field_flags = reinterpret_cast<int (*)(void *)>(s.boot.meta.field_get_flags);
  auto get_value = reinterpret_cast<void (*)(void *, void *, void *)>(s.boot.runtime.field_get_value);
  void *iter = nullptr;
  while (void *field = get_fields(klass, &iter)) {
    if (field_flags(field) & 0x10) continue;
    const char *name = field_name(field);
    if (!name || !name_has_token(name, "opponent")) continue;
    void *value = nullptr;
    get_value(obj, field, &value);
    char text[kNpcCap]{};
    if (!read_managed_string_layout(value, text, sizeof(text))) continue;
    set_opponent_id(s, text, source_prefix, true);
  }
}

void inspect_observed_roster(OwnerState &s) noexcept {
  s.has_roster = false;
  s.roster_count = 0;
  if (!s.obs_start) return;
  void *src_klass = class_of(s.boot, s.obs_start);
  void *field = field_from_name(s.boot, src_klass, "Roster");
  void *roster = nullptr;
  if (field && field_offset_of(s.boot, field) == off::StartTeamLeaderBattleProto::kRoster &&
      s.boot.runtime.field_get_value) {
    auto get_value = reinterpret_cast<void (*)(void *, void *, void *)>(s.boot.runtime.field_get_value);
    get_value(s.obs_start, field, &roster);
  }
  if (!roster) {
    std::memcpy(&roster, static_cast<const char *>(s.obs_start) + off::StartTeamLeaderBattleProto::kRoster,
                sizeof(roster));
  }
  if (!roster) return;
  int32_t count = -1;
  void *roster_class = class_of(s.boot, roster);
  void *get_count = find_method(s.boot, roster_class, "get_Count", 0, 0);
  if (!get_count) get_count = find_method(s.boot, roster_class, "get_Length", 0, 0);
  if (get_count && s.boot.runtime.object_unbox) {
    bool ok = false;
    void *boxed = invoke_ex(s.boot, get_count, roster, nullptr, &ok);
    if (ok && boxed) {
      auto unbox = reinterpret_cast<void *(*)(void *)>(s.boot.runtime.object_unbox);
      void *raw = unbox(boxed);
      if (raw) std::memcpy(&count, raw, sizeof(count));
    }
  }
  if (count <= 0) {
    // RepeatedField<T> layout fallback: array at +0x10, count at +0x18.
    int32_t raw_count = 0;
    std::memcpy(&raw_count, static_cast<const char *>(roster) + 0x18, sizeof(raw_count));
    if (raw_count > 0 && raw_count <= 64) count = raw_count;
  }
  s.roster_count = count > 0 ? count : 0;
  s.has_roster = s.roster_count > 0;
}

bool copy_observed_roster(OwnerState &s, void *request, void *klass) noexcept {
  if (!s.obs_start || !request || !klass) return false;
  void *roster = nullptr;
  void *src_klass = class_of(s.boot, s.obs_start);
  void *src_field = field_from_name(s.boot, src_klass, "Roster");
  if (src_field && field_offset_of(s.boot, src_field) == off::StartTeamLeaderBattleProto::kRoster &&
      s.boot.runtime.field_get_value) {
    auto get_value = reinterpret_cast<void (*)(void *, void *, void *)>(s.boot.runtime.field_get_value);
    get_value(s.obs_start, src_field, &roster);
  }
  if (!roster) {
    std::memcpy(&roster, static_cast<const char *>(s.obs_start) + off::StartTeamLeaderBattleProto::kRoster,
                sizeof(roster));
  }
  if (!roster) return false;
  void *dst_field = field_from_name(s.boot, klass, "Roster");
  if (dst_field && field_offset_of(s.boot, dst_field) == off::StartTeamLeaderBattleProto::kRoster &&
      set_object_field(s.boot, request, dst_field, roster)) {
    return true;
  }
  std::memcpy(static_cast<char *>(request) + off::StartTeamLeaderBattleProto::kRoster, &roster,
              sizeof(roster));
  return true;
}

void adopt_rpc_service(OwnerState &s, void *service, void *open_method,
                       void *complete_method) noexcept {
  if (!service) return;
  if (s.rpc_obj != service) {
    void *klass = class_of(s.boot, service);
    if (!klass) return;
    uintptr_t handle = root_new(s.boot, service);
    if (!handle) return;
    if (s.h_rpc) root_free(s.boot, s.h_rpc);
    s.h_rpc = handle;
    s.rpc_obj = service;
    s.rpc_class = klass;
    s.m_open = nullptr;
    s.m_open_legacy = nullptr;
    s.m_complete = nullptr;
  }
  if (open_method) s.m_open = open_method;
  if (complete_method) s.m_complete = complete_method;
  if (!s.m_open) {
    s.m_open = find_method(s.boot, s.rpc_class, "OpenTeamLeaderVNextCombatSession", 1,
                           rva::CombatChallengeRpcService::kOpenTeamLeaderVNextCombatSession);
  }
  if (!s.m_open_legacy) s.m_open_legacy = find_legacy_open(s.boot, s.rpc_class);
  if (!s.m_complete) {
    s.m_complete = find_method(s.boot, s.rpc_class, "CompleteTeamLeaderVNextCombatSession", 1,
                               rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSession);
  }
}

void adopt_capture(OwnerState &s) noexcept {
  if (!s.boot.handle) return;
  CaptureSnapshot c{};
  capture_snapshot(c);
  s.cap_open_hits = c.open_hits;
  s.cap_complete_hits = c.complete_hits;
  s.cap_biz_hits = c.biz_hits;
  s.cap_open_method = c.open_method;
  s.cap_complete_method = c.complete_method;

  void *service = c.rpc_root ? root_get(s.boot, c.rpc_root) : nullptr;
  if (!service) service = c.rpc_service;
  if (service) adopt_rpc_service(s, service, c.open_method, c.complete_method);

  void *open_req = c.open_root ? root_get(s.boot, c.open_root) : nullptr;
  if (!open_req) open_req = c.open_request;
  if (open_req && open_req != s.obs_start) {
    uintptr_t handle = root_new(s.boot, open_req);
    if (handle) {
      if (s.h_obs_start) root_free(s.boot, s.h_obs_start);
      s.h_obs_start = handle;
      s.obs_start = open_req;
      inspect_observed_roster(s);
      observe_opponent_fields(s, s.obs_start, "start_proto");
    }
  } else if (open_req && !s.has_roster) {
    inspect_observed_roster(s);
  }

  void *complete_req = c.complete_root ? root_get(s.boot, c.complete_root) : nullptr;
  if (!complete_req) complete_req = c.complete_request;
  if (complete_req && complete_req != s.obs_complete) {
    uintptr_t handle = root_new(s.boot, complete_req);
    if (handle) {
      if (s.h_obs_complete) root_free(s.boot, s.h_obs_complete);
      s.h_obs_complete = handle;
      s.obs_complete = complete_req;
      observe_opponent_fields(s, s.obs_complete, "complete_proto");
    }
  }

  if (!s.opponent_id[0] || std::strncmp(s.opponent_source, "complete_npc", 12) == 0) {
    if (c.opponent_id[0] && !pgr_team_leader::is_raw_template_id(c.opponent_id)) {
      set_opponent_id(s, c.opponent_id, "complete_npc_battle", false);
    }
  }
  if (s.rpc_obj) observe_opponent_fields(s, s.rpc_obj, "rpc_service");

  void *biz = c.biz_root ? root_get(s.boot, c.biz_root) : nullptr;
  if (!biz) biz = c.biz_service;
  if (biz && biz != s.biz_obj) {
    void *klass = class_of(s.boot, biz);
    uintptr_t handle = klass ? root_new(s.boot, biz) : 0;
    if (handle) {
      if (s.h_biz) root_free(s.boot, s.h_biz);
      s.h_biz = handle;
      s.biz_obj = biz;
      s.biz_class = klass;
      s.m_npc_complete = c.biz_method ? c.biz_method
          : find_method(s.boot, klass, "CompleteNpcBattle", 1,
                        rva::CombatChallengeService::kCompleteNpcBattle);
      observe_opponent_fields(s, biz, "biz_service");
    }
  } else if (biz && !s.m_npc_complete && c.biz_method) {
    s.m_npc_complete = c.biz_method;
  }
}

bool opponent_id_valid(const OwnerState &s) noexcept {
  if (!s.opponent_id[0]) return false;
  if (pgr_team_leader::is_raw_template_id(s.opponent_id)) return false;
  if (s.npc[0] && std::strcmp(s.opponent_id, s.npc) == 0) return false;
  return true;
}

bool precheck_round(OwnerState &s, int *local_error, const char **reason,
                    const char **caller = nullptr, const char **key = nullptr) noexcept {
  auto fail = [&](int code) noexcept {
    if (local_error) *local_error = code;
    if (reason) *reason = pgr_team_leader::local_error_reason(code);
    return false;
  };
  void *service = s.h_rpc ? root_get(s.boot, s.h_rpc) : nullptr;
  if (!service || !s.rpc_obj) {
    if (caller) *caller = "precheck_round";
    if (key) *key = "service:ICombatChallengeRpcService";
    return fail(kLocalNoServiceInstance);
  }
  const bool vnext_complete = s.m_complete != nullptr;
  const bool has_open = s.m_open != nullptr || s.m_open_legacy != nullptr;
  const bool has_complete = vnext_complete || s.m_npc_complete != nullptr;
  if (!has_open || !has_complete) {
    if (caller) *caller = "precheck_round";
    if (key) *key = !has_open
        ? "method:OpenTeamLeaderVNextCombatSession|legacy:OpenNpcBattle|StartNpcBattle|StartTeamLeaderBattle"
        : "method:CompleteTeamLeaderVNextCombatSession|method:CompleteNpcBattle";
    return fail(kLocalNullMethodInfo);
  }
  if (!vnext_complete && !opponent_id_valid(s)) {
    if (caller) *caller = "precheck_round";
    if (key) *key = "field:opponentId";
    return fail(kLocalEmptyOpponentId);
  }
  if (!s.has_roster) {
    if (caller) *caller = "precheck_round";
    if (key) *key = "field:StartTeamLeaderBattleProto.Roster";
    return fail(kLocalEmptyRoster);
  }
  return true;
}

// ---------------------------------------------------------------------------
// Service resolution (captured live instance first, container fallback).
// ---------------------------------------------------------------------------
bool resolve_services(OwnerState &s) noexcept {
  if (s.h_rpc && s.rpc_obj && (s.m_open || s.m_open_legacy)) return true;
  if (!s.md || !s.boot.handle) {
    return s.rpc_obj != nullptr && (s.m_open != nullptr || s.m_open_legacy != nullptr);
  }

  // 1. Captured live service from the Dobby hooks.
  if (s.rpc_obj) {
    if (!s.h_rpc) return false;
    void *service = root_get(s.boot, s.h_rpc);
    if (!service) return false;
    adopt_rpc_service(s, service, s.cap_open_method, s.cap_complete_method);
    if (s.m_open || s.m_open_legacy) return true;
  }

  // 2. Scene container lookup (previous path).
  static const char *namespaces[] = {
      "Niantic.Holoholo.Combat.Challenge", "Niantic.Holoholo.Combat"};
  static const char *rpc_names[] = {"ICombatChallengeRpcService", "CombatChallengeRpcService"};
  for (const char *ns : namespaces) {
    for (const char *name : rpc_names) {
      void *obj = resolve_named(s.boot, s.md, ns, name);
      if (!obj) continue;
      void *klass = class_of(s.boot, obj);
      if (!klass) continue;
      void *open = find_method(s.boot, klass, "OpenTeamLeaderVNextCombatSession", 1,
                               rva::CombatChallengeRpcService::kOpenTeamLeaderVNextCombatSession);
      void *open_legacy = open ? nullptr : find_legacy_open(s.boot, klass);
      void *complete = find_method(s.boot, klass, "CompleteTeamLeaderVNextCombatSession", 1,
                                   rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSession);
      if (!open && !open_legacy && !complete) continue;
      uintptr_t handle = root_new(s.boot, obj);
      if (!handle) return false;
      if (s.h_rpc) root_free(s.boot, s.h_rpc);
      s.h_rpc = handle;
      s.rpc_obj = obj;
      s.rpc_class = klass;
      s.m_open = open;
      s.m_open_legacy = open_legacy;
      s.m_complete = complete;
      return s.m_open != nullptr || s.m_open_legacy != nullptr || s.m_complete != nullptr;
    }
  }
  // 3. Business service field scan fallback (CombatChallengeService.CompleteNpcBattle).
  static const char *biz_names[] = {"ICombatChallengeService", "CombatChallengeService"};
  for (const char *ns : namespaces) {
    for (const char *name : biz_names) {
      void *obj = resolve_named(s.boot, s.md, ns, name);
      if (!obj) continue;
      void *klass = class_of(s.boot, obj);
      if (!klass) continue;
      if (!s.biz_obj) {
        void *npc_complete = find_method(s.boot, klass, "CompleteNpcBattle", 1,
                                         rva::CombatChallengeService::kCompleteNpcBattle);
        if (npc_complete) {
          uintptr_t biz_handle = root_new(s.boot, obj);
          if (biz_handle) {
            if (s.h_biz) root_free(s.boot, s.h_biz);
            s.h_biz = biz_handle;
            s.biz_obj = obj;
            s.biz_class = klass;
            s.m_npc_complete = npc_complete;
          }
        }
      }
      void *child = find_rpc_field(s.boot, obj);
      if (!child) continue;
      void *child_class = class_of(s.boot, child);
      if (!child_class) continue;
      void *open = find_method(s.boot, child_class, "OpenTeamLeaderVNextCombatSession", 1,
                               rva::CombatChallengeRpcService::kOpenTeamLeaderVNextCombatSession);
      void *open_legacy = open ? nullptr : find_legacy_open(s.boot, child_class);
      void *complete = find_method(s.boot, child_class, "CompleteTeamLeaderVNextCombatSession", 1,
                                   rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSession);
      if (!open && !open_legacy && !complete) continue;
      uintptr_t handle = root_new(s.boot, child);
      if (!handle) return false;
      if (s.h_rpc) root_free(s.boot, s.h_rpc);
      s.h_rpc = handle;
      s.rpc_obj = child;
      s.rpc_class = child_class;
      s.m_open = open;
      s.m_open_legacy = open_legacy;
      s.m_complete = complete;
      return s.m_open != nullptr || s.m_open_legacy != nullptr || s.m_complete != nullptr;
    }
  }
  return s.rpc_obj != nullptr;
}

bool ensure_business_service(OwnerState &s) noexcept {
  if (s.biz_obj && s.m_npc_complete) return true;
  if (s.biz_obj && !s.m_npc_complete && s.h_biz) {
    s.m_npc_complete = find_method(s.boot, s.biz_class, "CompleteNpcBattle", 1,
                                   rva::CombatChallengeService::kCompleteNpcBattle);
    if (s.m_npc_complete) return true;
  }
  if (!s.md || !s.boot.handle) return false;
  static const char *namespaces[] = {
      "Niantic.Holoholo.Combat.Challenge", "Niantic.Holoholo.Combat"};
  static const char *biz_names[] = {"ICombatChallengeService", "CombatChallengeService"};
  for (const char *ns : namespaces) {
    for (const char *name : biz_names) {
      void *obj = resolve_named(s.boot, s.md, ns, name);
      if (!obj) continue;
      void *klass = class_of(s.boot, obj);
      if (!klass) continue;
      void *npc_complete = find_method(s.boot, klass, "CompleteNpcBattle", 1,
                                       rva::CombatChallengeService::kCompleteNpcBattle);
      if (!npc_complete) continue;
      uintptr_t handle = root_new(s.boot, obj);
      if (!handle) return false;
      if (s.h_biz) root_free(s.boot, s.h_biz);
      s.h_biz = handle;
      s.biz_obj = obj;
      s.biz_class = klass;
      s.m_npc_complete = npc_complete;
      return true;
    }
  }
  return false;
}

int poll_promise(OwnerState &s, void *promise, void **out) noexcept {
  if (out) *out = nullptr;
  if (!promise) return 1;
  if (!s.p_fields_ready) {
    void *klass = class_of(s.boot, promise);
    if (!klass || !s.boot.meta.class_get_field_from_name) return -1;
    void *p_complete = field_from_name(s.boot, klass, "completeCalled");
    void *p_error = field_from_name(s.boot, klass, "errorCalled");
    void *p_value = field_from_name(s.boot, klass, "completedValue");
    s.p_complete = p_complete;
    s.p_error = p_error;
    s.p_value = p_value;
    if (!s.p_complete || !s.p_error) return -1;
    s.p_fields_ready = true;
  }
  if (!s.boot.runtime.field_get_value) return -1;
  auto get_value = reinterpret_cast<void (*)(void *, void *, void *)>(s.boot.runtime.field_get_value);
  bool complete = false;
  bool error = false;
  get_value(promise, s.p_complete, &complete);
  get_value(promise, s.p_error, &error);
  if (error) return 1;
  if (!complete) return 0;
  if (!s.p_value) return -1;
  if (s.boot.meta.class_from_type && s.boot.meta.class_is_valuetype && s.boot.meta.field_get_type) {
    void *field_type = reinterpret_cast<void *(*)(void *)>(s.boot.meta.field_get_type)(s.p_value);
    void *value_class = reinterpret_cast<void *(*)(void *)>(s.boot.meta.class_from_type)(field_type);
    if (value_class && reinterpret_cast<bool (*)(void *)>(s.boot.meta.class_is_valuetype)(value_class)) {
      return -1;  // OutProto is a reference type; a value field means unexpected promise shape.
    }
  }
  void *value = nullptr;
  get_value(promise, s.p_value, &value);
  if (!value) return 1;
  if (out) *out = value;
  return 2;
}

void advance_start(OwnerState &s) noexcept {
  if (!s.cls_start) s.cls_start = resolve_start_proto(s.boot);
  if (!s.cls_start) {
    publish_result(s, -1, -1, kLocalProto, "StartTeamLeaderBattleProto unavailable");
    return;
  }
  void *service = s.h_rpc ? root_get(s.boot, s.h_rpc) : nullptr;
  if (!service || !s.rpc_obj) {
    publish_guard_failure(s, -1, kLocalNoServiceInstance,
                          pgr_team_leader::local_error_reason(kLocalNoServiceInstance),
                          "advance_start", "service:ICombatChallengeRpcService");
    return;
  }
  void *open_method = s.m_open ? s.m_open : s.m_open_legacy;
  if (!open_method) {
    publish_guard_failure(s, -1, kLocalNullMethodInfo,
                          pgr_team_leader::local_error_reason(kLocalNullMethodInfo),
                          "advance_start",
                          "method:OpenTeamLeaderVNextCombatSession|legacy:OpenNpcBattle|StartNpcBattle|StartTeamLeaderBattle");
    return;
  }
  s.legacy_open_used = s.m_open == nullptr;
  void *request = build_proto(s.boot, s.cls_start, s.npc,
                              off::StartTeamLeaderBattleProto::kNpcTemplateId);
  if (!request) {
    publish_result(s, -1, -1, kLocalProto, "StartTeamLeaderBattleProto allocation failed");
    return;
  }
  copy_observed_roster(s, request, s.cls_start);
  uintptr_t request_root = root_new(s.boot, request);
  void *args[] = {request};
  bool invoked = false;
  void *promise = invoke_ex(s.boot, open_method, service, args, &invoked);
  root_free(s.boot, request_root);
  if (!invoked) {
    publish_result(s, -1, -1, kLocalInvoke,
                   s.legacy_open_used ? "legacy OpenNpcBattle invoke failed"
                                      : "OpenTeamLeaderVNextCombatSession invoke failed");
    return;
  }
  if (!promise) {
    publish_guard_failure(s, -1, kLocalPromiseNull,
                          pgr_team_leader::local_error_reason(kLocalPromiseNull));
    return;
  }
  s.h_promise = root_new(s.boot, promise);
  if (!s.h_promise) {
    publish_result(s, -1, -1, kLocalPromise,
                   s.legacy_open_used ? "legacy OpenNpcBattle promise root failed"
                                      : "OpenTeamLeaderVNextCombatSession promise root failed");
    return;
  }
  s.p_fields_ready = false;
  s.p_complete = s.p_error = s.p_value = nullptr;
  s.stage = 2;
}

void poll_start(OwnerState &s) noexcept {
  void *promise = root_get(s.boot, s.h_promise);
  void *response = nullptr;
  const int state = poll_promise(s, promise, &response);
  if (state == 0) return;
  if (state < 0) {
    publish_result(s, -1, -1, kLocalPromise, "promise shape mismatch");
    return;
  }
  if (state == 1) {
    publish_result(s, 7, -1, kLocalOk, "OpenTeamLeaderVNextCombatSession promise error");
    return;
  }
  if (!response) {
    publish_result(s, 7, -1, kLocalOk, "empty StartTeamLeaderBattleOutProto");
    return;
  }
  int code = -1;
  if (!read_result_code(s.boot, response, off::StartTeamLeaderBattleOutProto::kResult, &code)) {
    publish_result(s, -1, -1, kLocalResult, "StartTeamLeaderBattleOutProto.Result unreadable");
    return;
  }
  if (code == 1) {
    if (s.h_promise) {
      root_free(s.boot, s.h_promise);
      s.h_promise = 0;
    }
    s.p_fields_ready = false;
    s.p_complete = s.p_error = s.p_value = nullptr;
    s.battle_started_ms = clock_ms();
    s.result_seen_ms = 0;
    s.stage = 5;
    return;
  }
  publish_result(s, code, -1, kLocalOk, "OpenTeamLeaderVNextCombatSession result");
}

void advance_complete(OwnerState &s) noexcept {
  if (!s.m_complete && s.rpc_class) {
    s.m_complete = find_method(s.boot, s.rpc_class, "CompleteTeamLeaderVNextCombatSession", 1,
                               rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSession);
  }
  if (s.m_complete) {
    if (!s.cls_complete) s.cls_complete = resolve_complete_proto(s.boot);
    if (!s.cls_complete) {
      publish_result(s, 1, -1, kLocalProto, "CompleteTeamLeaderBattleProto unavailable");
      return;
    }
    void *service = s.h_rpc ? root_get(s.boot, s.h_rpc) : nullptr;
    if (!service || !s.rpc_obj) {
      publish_guard_failure(s, 1, kLocalNoServiceInstance,
                            pgr_team_leader::local_error_reason(kLocalNoServiceInstance),
                            "advance_complete", "service:ICombatChallengeRpcService");
      return;
    }
    void *request = build_proto(s.boot, s.cls_complete, s.npc,
                                off::CompleteTeamLeaderBattleProto::kNpcTemplateId);
    if (!request) {
      publish_result(s, 1, -1, kLocalProto, "CompleteTeamLeaderBattleProto allocation failed");
      return;
    }
    uintptr_t request_root = root_new(s.boot, request);
    void *args[] = {request};
    bool invoked = false;
    void *promise = invoke_ex(s.boot, s.m_complete, service, args, &invoked);
    root_free(s.boot, request_root);
    if (!invoked) {
      publish_result(s, 1, -1, kLocalInvoke, "CompleteTeamLeaderVNextCombatSession invoke failed");
      return;
    }
    if (!promise) {
      publish_guard_failure(s, 1, kLocalPromiseNull,
                            pgr_team_leader::local_error_reason(kLocalPromiseNull));
      return;
    }
    s.h_promise = root_new(s.boot, promise);
    if (!s.h_promise) {
      publish_result(s, 1, -1, kLocalPromise, "CompleteTeamLeaderVNextCombatSession promise root failed");
      return;
    }
    s.p_fields_ready = false;
    s.p_complete = s.p_error = s.p_value = nullptr;
    s.fallback_complete = false;
    s.stage = 4;
    return;
  }
  // Fallback/reference: CombatChallengeService.CompleteNpcBattle(string opponentId).
  if (!s.m_npc_complete) {
    publish_guard_failure(s, 1, kLocalNullMethodInfo,
                          pgr_team_leader::local_error_reason(kLocalNullMethodInfo),
                          "advance_complete",
                          "method:CompleteTeamLeaderVNextCombatSession|method:CompleteNpcBattle");
    return;
  }
  if (!ensure_business_service(s) || !s.m_npc_complete || !s.biz_obj || !s.h_biz) {
    publish_guard_failure(s, 1, kLocalNullMethodInfo,
                          pgr_team_leader::local_error_reason(kLocalNullMethodInfo),
                          "advance_complete", "service:CombatChallengeService.CompleteNpcBattle");
    return;
  }
  if (!opponent_id_valid(s)) {
    publish_guard_failure(s, 1, kLocalEmptyOpponentId,
                          pgr_team_leader::local_error_reason(kLocalEmptyOpponentId),
                          "advance_complete", "field:opponentId");
    return;
  }
  void *service = root_get(s.boot, s.h_biz);
  if (!service || !s.boot.runtime.string_new) {
    publish_guard_failure(s, 1, kLocalNoServiceInstance,
                          pgr_team_leader::local_error_reason(kLocalNoServiceInstance),
                          "advance_complete", "service:CombatChallengeService.CompleteNpcBattle");
    return;
  }
  auto string_new = reinterpret_cast<void *(*)(const char *)>(s.boot.runtime.string_new);
  void *opponent = string_new(s.opponent_id);
  if (!opponent) {
    publish_result(s, 1, -1, kLocalInvoke, "CompleteNpcBattle opponent string failed");
    return;
  }
  uintptr_t opponent_root = root_new(s.boot, opponent);
  void *args[] = {opponent};
  bool invoked = false;
  void *promise = invoke_ex(s.boot, s.m_npc_complete, service, args, &invoked);
  root_free(s.boot, opponent_root);
  if (!invoked) {
    publish_result(s, 1, -1, kLocalInvoke, "CompleteNpcBattle invoke failed");
    return;
  }
  if (!promise) {
    publish_guard_failure(s, 1, kLocalPromiseNull,
                          pgr_team_leader::local_error_reason(kLocalPromiseNull));
    return;
  }
  s.h_promise = root_new(s.boot, promise);
  if (!s.h_promise) {
    publish_result(s, 1, -1, kLocalPromise, "CompleteNpcBattle promise root failed");
    return;
  }
  s.p_fields_ready = false;
  s.p_complete = s.p_error = s.p_value = nullptr;
  s.fallback_complete = true;
  s.stage = 4;
}

void poll_complete(OwnerState &s) noexcept {
  void *promise = root_get(s.boot, s.h_promise);
  void *response = nullptr;
  const int state = poll_promise(s, promise, &response);
  if (state == 0) return;
  if (state < 0) {
    publish_result(s, 1, -1, kLocalPromise, "promise shape mismatch");
    return;
  }
  if (state == 1) {
    publish_result(s, 1, 4, kLocalOk, "Complete promise error");
    return;
  }
  if (!response) {
    publish_result(s, 1, 4, kLocalOk, "empty Complete out proto");
    return;
  }
  int code = -1;
  if (!read_result_code(s.boot, response, off::CompleteTeamLeaderBattleOutProto::kResult, &code)) {
    publish_result(s, 1, -1, kLocalResult, "Complete out proto Result unreadable");
    return;
  }
  publish_result(s, 1, code, kLocalOk, "CompleteTeamLeaderVNextCombatSession result");
}

// Stage 5: GBL-style auto-battle. The selected Team Leader battle must finish in the game's
// CombatVNextGuiController; fast taps, Smart charged attacks and shields are driven while it runs.
// Only after the game shows CombatResolveGuiController does the round count as a legitimate win.
void poll_battle(OwnerState &s) noexcept {
  const uint64_t now = clock_ms();
  if (!s.md) {
    publish_result(s, 1, -1, kLocalResult, "auto-battle metadata unavailable");
    return;
  }
  const int state = pgr_team_leader_auto_battle(now, s.md);
  if (state < 0) {
    publish_result(s, 1, -1, kLocalResult, "auto-battle controls unavailable");
    return;
  }
  if (state == 2) {
    if (!s.result_seen_ms) {
      s.result_seen_ms = now;
      if (__android_log_print) {
        __android_log_print(4, kTag,
                            "op=NpcTrainBattle NpcTemplateId=%s stage=result elapsed_ms=%llu build=%s",
                            s.npc, static_cast<unsigned long long>(now - s.battle_started_ms),
                            pgr_team_leader::kGameBuildLabel);
      }
      return;
    }
    if (now - s.result_seen_ms < 1500) return;
    if (!pgr_team_leader_close_result(now, s.md)) return;
    if (__android_log_print) {
      __android_log_print(4, kTag,
                          "op=NpcTrainBattle NpcTemplateId=%s stage=complete legitimate=1 elapsed_ms=%llu build=%s",
                          s.npc, static_cast<unsigned long long>(now - s.battle_started_ms),
                          pgr_team_leader::kGameBuildLabel);
    }
    publish_result(s, 1, 1, kLocalOk, "Team Leader auto-battle completed");
    return;
  }
  if (now - s.battle_started_ms > 420000ULL) {
    publish_result(s, 1, -1, kLocalResult, "Team Leader auto-battle timed out");
    return;
  }
}

// Starts the UI navigation fallback: logs the original RPC guard reason explicitly and
// switches to stage 6 until the game shows the battle or results screen.
void enter_ui_fallback(OwnerState &s, int local_error, const char *reason, const char *caller,
                       const char *key) noexcept {
  s.ui_fallback = true;
  s.ui_error_code = local_error;
  copy_text(s.ui_reason, sizeof(s.ui_reason), reason ? reason : "ui_entry_fallback");
  s.stage = 6;
  s.battle_started_ms = clock_ms();
  s.result_seen_ms = 0;
  if (pgr_team_leader_ui_entry_reset) pgr_team_leader_ui_entry_reset();
  if (__android_log_print) {
    __android_log_print(4, kTag,
                        "op=NpcTrainUiFallback NpcTemplateId=%s stage=start reason=%s local_error=%d "
                        "caller=%s key=%s build=%s dispatch=%s",
                        s.npc, reason ? reason : "", local_error, caller ? caller : "tick",
                        key && key[0] ? key : "ui:ICombatHubSpawner",
                        pgr_team_leader::kGameBuildLabel, dispatch_label(s));
  }
}

// Stage 6: safe UI/entry navigation (Battle hub -> leader -> party -> battle). When the
// battle or results screen is visible, hand over to the GBL-style stage 5 auto-battle loop.
void poll_ui_entry(OwnerState &s) noexcept {
  const uint64_t now = clock_ms();
  if (!s.md || !pgr_team_leader_ui_entry) {
    publish_guard_failure(s, -1, s.ui_error_code ? s.ui_error_code : kLocalNullMethodInfo,
                          s.ui_reason[0] ? s.ui_reason : "ui_entry_unavailable", "ui_entry",
                          "ui:ICombatHubSpawner");
    return;
  }
  const int state = pgr_team_leader_ui_entry(now, s.md, s.npc);
  if (state == 0) {
    if (s.started_ms && now - s.started_ms > 180000ULL) {
      const char *detail = pgr_team_leader_ui_entry_error ? pgr_team_leader_ui_entry_error() : "";
      if (__android_log_print)
        __android_log_print(4, kTag,
                            "op=NpcTrainUiFallback NpcTemplateId=%s stage=timeout local_error=%d "
                            "error=ui_entry_timeout detail=%s build=%s",
                            s.npc, kLocalResult, detail ? detail : "",
                            pgr_team_leader::kGameBuildLabel);
      publish_guard_failure(s, -1, kLocalResult, "ui_entry_timeout", "ui_entry",
                            "ui:CombatVNextGuiController",
                            detail && detail[0] ? detail : "ui_entry_timeout");
    }
    return;
  }
  if (state < 0) {
    const char *detail = pgr_team_leader_ui_entry_error ? pgr_team_leader_ui_entry_error() : "";
    const char *why = state == -2 ? "ui_entry_timeout"
                      : state == -3 ? "ui_leader_unavailable"
                      : state == -4 ? "ui_party_rejected"
                      : state == -5 ? "ui_no_open_league"
                      : state == -6 ? (detail && std::strstr(detail, "ui_hub_spawn")
                              ? "ui_hub_spawner_missing" : "ui_hub_unavailable")
                      : "ui_entry_failed";
    if (__android_log_print)
      __android_log_print(4, kTag,
                          "op=NpcTrainUiFallback NpcTemplateId=%s stage=error reason=%s local_error=%d "
                          "state=%d detail=%s build=%s",
                          s.npc, why, kLocalResult, state, detail ? detail : "",
                          pgr_team_leader::kGameBuildLabel);
    publish_guard_failure(s, -1, kLocalResult, why, "ui_entry", "ui:ICombatHubSpawner",
                          detail && detail[0] ? detail : why);
    return;
  }
  // 1 = battle screen visible, 2 = results screen visible: the GBL-style battle loop takes over.
  if (__android_log_print)
    __android_log_print(4, kTag,
                        "op=NpcTrainUiFallback NpcTemplateId=%s stage=battle_started state=%d "
                        "elapsed_ms=%llu build=%s",
                        s.npc, state, static_cast<unsigned long long>(now - s.started_ms),
                        pgr_team_leader::kGameBuildLabel);
  s.stage = 5;
  s.battle_started_ms = now;
  s.result_seen_ms = 0;
  s.fallback_complete = false;
  poll_battle(s);
}

}  // namespace

void pgr_team_leader_tick(uint64_t owner_tid, const PgrSharedMetadataOutput *metadata) noexcept {
  ensure_capture_hooks();
  capture_bind_runtime_from_snapshot();
  if (g_stop_requested.exchange(false)) {
    // stop_round clears g_busy immediately (so GBL is never blocked by a stopped round)
    // and the owner tick still tears down any active round state here.
    if (g_state.active || g_busy.load()) abort_round(g_state);
    else clear_training_activity();
    return;
  }
  if (!g_busy.load()) return;
  OwnerState &s = g_state;
  if (owner_tid) {
    if (s.owner_tid == 0) s.owner_tid = owner_tid;
    else if (s.owner_tid != owner_tid) return;
  }
  if (!s.active) {
    RoundRequest request{};
    {
      std::lock_guard<std::mutex> lock(g_mailbox_mu);
      if (!g_request.pending) {
        g_busy.store(false);
        return;
      }
      request = g_request;
      g_request.pending = false;
      g_latest.active = 1;
    }
    s.started_ms = clock_ms();
    s.completed = request.completed;
    s.target = request.target;
    s.cooldown_ms = request.cooldown_ms;
    s.backoff_ms = request.backoff_ms;
    copy_text(s.npc, sizeof(s.npc), request.npc);
    s.fallback_complete = false;
    s.legacy_open_used = false;
    s.ui_fallback = false;
    s.ui_error_code = 0;
    s.ui_reason[0] = '\0';
    clear_training_activity();
    s.active = true;
    s.stage = 1;
    s.md = metadata;
    const auto *boot_api = static_cast<const PgrBootApi *>(pgrazor_runtime_bootstrap_api(1));
    bool ready = false;
    if (boot_api && boot_api->snapshot) {
      PgrBootBinding snapshot{};
      if (boot_api->snapshot(&snapshot) == PGR_BOOT_OK) {
        s.boot = snapshot;
        ready = s.boot.handle != nullptr;
        capture_bind_runtime(s.boot.runtime.gchandle_new, s.boot.runtime.gchandle_free);
      }
    }
    if (!ready || !metadata) {
      s.active = false;
      s.stage = 0;
      publish_guard_failure(s, -1, kLocalRuntime, "runtime_unavailable");
      return;
    }
  }
  if (!s.active) return;
  s.md = metadata;
  adopt_capture(s);
  if (!resolve_services(s)) {
    if (pgr_team_leader_ui_entry) {
      if (s.stage != 6)
        enter_ui_fallback(s, kLocalNoServiceInstance,
                          pgr_team_leader::local_error_reason(kLocalNoServiceInstance), "tick",
                          "service:ICombatChallengeRpcService");
      poll_ui_entry(s);
      return;
    }
    publish_guard_failure(s, -1, kLocalNoServiceInstance,
                          pgr_team_leader::local_error_reason(kLocalNoServiceInstance));
    return;
  }
  int guard_error = 0;
  const char *guard_reason = "";
  const char *guard_caller = "tick";
  const char *guard_key = "";
  if (!precheck_round(s, &guard_error, &guard_reason, &guard_caller, &guard_key)) {
    // null_method_info (and missing capture fields) no longer pauses: navigate the Battle
    // hub UI, pick the leader and enter the battle with the GBL/Rocket-style battle loop.
    if (pgr_team_leader_ui_entry &&
        (guard_error == kLocalNullMethodInfo || guard_error == kLocalEmptyOpponentId ||
         guard_error == kLocalEmptyRoster)) {
      if (s.stage != 6)
        enter_ui_fallback(s, guard_error, guard_reason, guard_caller, guard_key);
      poll_ui_entry(s);
      return;
    }
    publish_guard_failure(s, -1, guard_error, guard_reason, guard_caller, guard_key);
    return;
  }
  if (s.stage == 6) {
    poll_ui_entry(s);
    return;
  }
  if (s.stage == 1) advance_start(s);
  else if (s.stage == 2) poll_start(s);
  else if (s.stage == 3) advance_complete(s);
  else if (s.stage == 4) poll_complete(s);
  else if (s.stage == 5) poll_battle(s);
}

bool pgr_team_leader_start_round(const char *npc_template_id, int32_t completed, int32_t target,
                                 int32_t cooldown_ms, int32_t backoff_ms) noexcept {
  if (!npc_template_id || !npc_template_id[0]) return false;
  std::lock_guard<std::mutex> lock(g_mailbox_mu);
  if (g_busy.load() || g_request.pending) return false;
  RoundRequest request{};
  request.pending = true;
  copy_text(request.npc, sizeof(request.npc), npc_template_id);
  request.completed = completed;
  request.target = target;
  request.cooldown_ms = cooldown_ms;
  request.backoff_ms = backoff_ms;
  g_request = request;
  g_latest.active = 1;
  g_latest.completed = completed;
  g_latest.target = target;
  g_latest.cooldown_ms = cooldown_ms;
  g_latest.backoff_ms = backoff_ms;
  copy_text(g_latest.npc, sizeof(g_latest.npc), npc_template_id);
  g_stop_requested.store(false);
  g_busy.store(true);
  return true;
}

void pgr_team_leader_stop_round() noexcept {
  std::lock_guard<std::mutex> lock(g_mailbox_mu);
  g_request.pending = false;
  g_latest.active = 0;
  g_stop_requested.store(true);
  // Always clear the busy flag, even when the owner tick is not running, so a stop,
  // pause or retry exhaustion can never leave team_leader_training_active set.
  g_busy.store(false, std::memory_order_release);
}

bool pgr_team_leader_status_json(char *out, size_t cap) noexcept {
  if (!out || cap == 0) return false;
  RoundResult r{};
  {
    std::lock_guard<std::mutex> lock(g_mailbox_mu);
    r = g_latest;
  }
  const int written = std::snprintf(
      out, cap,
      "{\"seq\":%llu,\"active\":%d,\"done\":%d,\"start_result\":%d,\"complete_result\":%d,"
      "\"local_error\":%d,\"npc_template_id\":\"%s\",\"completed\":%d,\"target\":%d,"
      "\"cooldown_ms\":%d,\"backoff_ms\":%d,\"error\":\"%s\",\"dispatch\":\"%s\","
      "\"recovery\":\"%s\",\"started_ms\":%llu,\"finished_ms\":%llu}",
      static_cast<unsigned long long>(r.seq), r.active, r.done, r.start_result,
      r.complete_result, r.local_error, r.npc, r.completed, r.target, r.cooldown_ms,
      r.backoff_ms, r.error, r.dispatch, r.recovery, static_cast<unsigned long long>(r.started_ms),
      static_cast<unsigned long long>(r.finished_ms));
  return written > 0 && static_cast<size_t>(written) < cap;
}
