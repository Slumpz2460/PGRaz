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

extern "C" void __android_log_print(int prio, const char *tag, const char *fmt, ...)
    __attribute__((weak));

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
  if (b.meta.class_get_method_from_name) {
    auto lookup = reinterpret_cast<void *(*)(void *, const char *, int)>(b.meta.class_get_method_from_name);
    void *method = lookup(klass, name, argc);
    if (method) return method;
  }
  if (!b.meta.class_get_methods || !b.meta.method_get_param_count || !b.meta.method_get_name) return nullptr;
  auto get_methods = reinterpret_cast<void *(*)(void *, void **)>(b.meta.class_get_methods);
  auto param_count = reinterpret_cast<uint32_t (*)(void *)>(b.meta.method_get_param_count);
  auto get_name = reinterpret_cast<const char *(*)(void *)>(b.meta.method_get_name);
  auto debug_info = reinterpret_cast<bool (*)(void *, void *)>(b.meta.debug_get_method_info);
  void *iter = nullptr;
  while (void *candidate = get_methods(klass, &iter)) {
    if (param_count(candidate) != static_cast<uint32_t>(argc)) continue;
    const char *candidate_name = get_name(candidate);
    if (name && candidate_name && std::strcmp(candidate_name, name) == 0) return candidate;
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
                    rva::CombatChallengeRpcService::kOpenTeamLeaderVNextCombatSession)) {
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
    void *npc_field = b.meta.class_get_field_from_name
        ? reinterpret_cast<void *(*)(void *, const char *)>(b.meta.class_get_field_from_name)(
              klass, "NpcTemplateId") : nullptr;
    if (npc_field && b.meta.field_get_offset &&
        reinterpret_cast<size_t (*)(void *)>(b.meta.field_get_offset)(npc_field) !=
            off::StartTeamLeaderBattleProto::kNpcTemplateId) {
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
    void *npc_field = b.meta.class_get_field_from_name
        ? reinterpret_cast<void *(*)(void *, const char *)>(b.meta.class_get_field_from_name)(
              klass, "NpcTemplateId") : nullptr;
    if (npc_field && b.meta.field_get_offset &&
        reinterpret_cast<size_t (*)(void *)>(b.meta.field_get_offset)(npc_field) !=
            off::CompleteTeamLeaderBattleProto::kNpcTemplateId) {
      continue;
    }
    if (npc_field) return klass;
  }
  return nullptr;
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
  void *field = b.meta.class_get_field_from_name
      ? reinterpret_cast<void *(*)(void *, const char *)>(b.meta.class_get_field_from_name)(
            klass, "NpcTemplateId") : nullptr;
  const bool field_ok = field && b.meta.field_get_offset &&
      reinterpret_cast<size_t (*)(void *)>(b.meta.field_get_offset)(field) == npc_offset;
  if (field_ok && b.runtime.field_set_value) {
    auto set_value = reinterpret_cast<void (*)(void *, void *, void *)>(b.runtime.field_set_value);
    set_value(obj, field, npc_string);
  } else {
    // Verified proto layout: NpcTemplateId is a reference field at this exact offset.
    *reinterpret_cast<void **>(reinterpret_cast<char *>(obj) + npc_offset) = npc_string;
  }
  root_free(b, holder);
  return obj;
}

bool read_result_code(const PgrBootBinding &b, void *out_proto, size_t offset, int *code) noexcept {
  if (code) *code = -1;
  if (!out_proto || !code) return false;
  void *klass = class_of(b, out_proto);
  if (!klass) return false;
  void *field = b.meta.class_get_field_from_name
      ? reinterpret_cast<void *(*)(void *, const char *)>(b.meta.class_get_field_from_name)(klass, "Result")
      : nullptr;
  const bool field_ok = field && b.meta.field_get_offset &&
      reinterpret_cast<size_t (*)(void *)>(b.meta.field_get_offset)(field) == offset;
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
  void *m_complete = nullptr;
  void *m_npc_complete = nullptr;
  void *cls_start = nullptr;
  void *cls_complete = nullptr;
  bool p_fields_ready = false;
  void *p_complete = nullptr;
  void *p_error = nullptr;
  void *p_value = nullptr;
};

OwnerState g_state;

void publish_result(OwnerState &s, int start_result, int complete_result, int local_error,
                    const char *error) noexcept {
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
  result.started_ms = s.started_ms;
  result.finished_ms = clock_ms();
  {
    std::lock_guard<std::mutex> lock(g_mailbox_mu);
    g_latest = result;
  }
  g_busy.store(false);
  if (local_error != kLocalOk && __android_log_print) {
    __android_log_print(4, kTag, "op=NpcTrainError NpcTemplateId=%s local_error=%d error=%s",
                        s.npc, local_error, error ? error : "");
  }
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
  std::lock_guard<std::mutex> lock(g_mailbox_mu);
  g_request.pending = false;
  g_latest.active = 0;
  g_busy.store(false);
}

bool resolve_services(OwnerState &s) noexcept {
  if (s.h_rpc && s.rpc_obj) return true;
  if (!s.md || !s.boot.handle) return false;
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
      if (!open) continue;
      s.h_rpc = root_new(s.boot, obj);
      if (!s.h_rpc) return false;
      s.rpc_obj = obj;
      s.rpc_class = klass;
      s.m_open = open;
      s.m_complete = find_method(s.boot, klass, "CompleteTeamLeaderVNextCombatSession", 1,
                                 rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSession);
      return true;
    }
  }
  // Fall back to the business service (ICombatChallengeService): keep CompleteNpcBattle as
  // reference and search its fields for the concrete RPC service instance.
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
          s.h_biz = root_new(s.boot, obj);
          if (s.h_biz) {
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
      if (!open) continue;
      s.h_rpc = root_new(s.boot, child);
      if (!s.h_rpc) return false;
      s.rpc_obj = child;
      s.rpc_class = child_class;
      s.m_open = open;
      s.m_complete = find_method(s.boot, child_class, "CompleteTeamLeaderVNextCombatSession", 1,
                                 rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSession);
      return true;
    }
  }
  return false;
}

bool ensure_business_service(OwnerState &s) noexcept {
  if (s.biz_obj && s.m_npc_complete) return true;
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
    auto field_lookup = reinterpret_cast<void *(*)(void *, const char *)>(
        s.boot.meta.class_get_field_from_name);
    s.p_complete = field_lookup(klass, "completeCalled");
    s.p_error = field_lookup(klass, "errorCalled");
    s.p_value = field_lookup(klass, "completedValue");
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
  if (s.boot.meta.field_get_type && s.boot.meta.class_from_type && s.boot.meta.class_is_valuetype) {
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
  void *service = root_get(s.boot, s.h_rpc);
  if (!service) {
    publish_result(s, -1, -1, kLocalService, "CombatChallengeRpcService instance lost");
    return;
  }
  void *request = build_proto(s.boot, s.cls_start, s.npc,
                              off::StartTeamLeaderBattleProto::kNpcTemplateId);
  if (!request) {
    publish_result(s, -1, -1, kLocalProto, "StartTeamLeaderBattleProto allocation failed");
    return;
  }
  uintptr_t request_root = root_new(s.boot, request);
  void *args[] = {request};
  bool invoked = false;
  void *promise = invoke_ex(s.boot, s.m_open, service, args, &invoked);
  root_free(s.boot, request_root);
  if (!invoked || !promise) {
    publish_result(s, -1, -1, kLocalInvoke, "OpenTeamLeaderVNextCombatSession invoke failed");
    return;
  }
  s.h_promise = root_new(s.boot, promise);
  if (!s.h_promise) {
    publish_result(s, -1, -1, kLocalPromise, "OpenTeamLeaderVNextCombatSession promise root failed");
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
    s.stage = 3;
    return;
  }
  publish_result(s, code, -1, kLocalOk, "OpenTeamLeaderVNextCombatSession result");
}

void advance_complete(OwnerState &s) noexcept {
  if (!s.m_complete) {
    s.m_complete = find_method(s.boot, s.rpc_class, "CompleteTeamLeaderVNextCombatSession", 1,
                               rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSession);
  }
  if (s.m_complete) {
    if (!s.cls_complete) s.cls_complete = resolve_complete_proto(s.boot);
    if (!s.cls_complete) {
      publish_result(s, 1, -1, kLocalProto, "CompleteTeamLeaderBattleProto unavailable");
      return;
    }
    void *service = root_get(s.boot, s.h_rpc);
    if (!service) {
      publish_result(s, 1, -1, kLocalService, "CombatChallengeRpcService instance lost");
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
    if (!invoked || !promise) {
      publish_result(s, 1, -1, kLocalInvoke, "CompleteTeamLeaderVNextCombatSession invoke failed");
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
  if (!ensure_business_service(s)) {
    publish_result(s, 1, -1, kLocalMethod, "CompleteTeamLeaderVNextCombatSession unavailable");
    return;
  }
  void *service = root_get(s.boot, s.h_biz);
  if (!service || !s.boot.runtime.string_new) {
    publish_result(s, 1, -1, kLocalService, "CombatChallengeService instance lost");
    return;
  }
  auto string_new = reinterpret_cast<void *(*)(const char *)>(s.boot.runtime.string_new);
  void *opponent = string_new(s.npc);
  if (!opponent) {
    publish_result(s, 1, -1, kLocalInvoke, "CompleteNpcBattle opponent string failed");
    return;
  }
  uintptr_t opponent_root = root_new(s.boot, opponent);
  void *args[] = {opponent};
  bool invoked = false;
  void *promise = invoke_ex(s.boot, s.m_npc_complete, service, args, &invoked);
  root_free(s.boot, opponent_root);
  if (!invoked || !promise) {
    publish_result(s, 1, -1, kLocalInvoke, "CompleteNpcBattle invoke failed");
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

}  // namespace

void pgr_team_leader_tick(uint64_t owner_tid, const PgrSharedMetadataOutput *metadata) noexcept {
  if (!g_busy.load()) {
    if (g_stop_requested.load()) g_stop_requested.store(false);
    return;
  }
  OwnerState &s = g_state;
  if (owner_tid) {
    if (s.owner_tid == 0) s.owner_tid = owner_tid;
    else if (s.owner_tid != owner_tid) return;
  }
  if (g_stop_requested.exchange(false)) {
    abort_round(s);
    return;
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
      }
    }
    if (!ready || !metadata) {
      publish_result(s, -1, -1, kLocalRuntime, "runtime bootstrap or metadata unavailable");
      return;
    }
  }
  if (!s.active) return;
  s.md = metadata;
  if (!resolve_services(s)) {
    publish_result(s, -1, -1, kLocalService, "CombatChallengeRpcService unavailable");
    return;
  }
  if (s.stage == 1) advance_start(s);
  else if (s.stage == 2) poll_start(s);
  else if (s.stage == 3) advance_complete(s);
  else if (s.stage == 4) poll_complete(s);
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
  g_stop_requested.store(true);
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
      "\"cooldown_ms\":%d,\"backoff_ms\":%d,\"error\":\"%s\",\"started_ms\":%llu,\"finished_ms\":%llu}",
      static_cast<unsigned long long>(r.seq), r.active, r.done, r.start_result,
      r.complete_result, r.local_error, r.npc, r.completed, r.target, r.cooldown_ms,
      r.backoff_ms, r.error, static_cast<unsigned long long>(r.started_ms),
      static_cast<unsigned long long>(r.finished_ms));
  return written > 0 && static_cast<size_t>(written) < cap;
}
