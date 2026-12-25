/* mb_lsfg_menu.c -- Adds "Lossless Scaling" row under "Low performance mode" in Settings -> Video. */
#include "mb_lsfg.h"

#include <stdint.h>
#include <string.h>
#include <switch.h>

#include "../sd2_config.h"
#include "../sd2_root.h"
#include "../so_util.h"
#include "../util.h"

extern so_module il2cpp_mod;

typedef struct {
  void *(*domain_get)(void);
  const void *(*domain_assembly_open)(void *, const char *);
  const void *(*assembly_get_image)(const void *);
  const void *(*get_corlib)(void);
  void *(*class_from_name)(const void *, const char *, const char *);
  void *(*class_from_type)(const void *);
  const void *(*class_get_type)(void *);
  void *(*type_get_object)(const void *);
  const void *(*class_get_method_from_name)(void *, const char *, int);
  const void *(*class_get_methods)(void *, void **);
  const char *(*method_get_name)(const void *);
  uint32_t (*method_get_param_count)(const void *);
  const void *(*method_get_param)(const void *, uint32_t);
  const void *(*object_get_virtual_method)(void *, const void *);
  void *(*class_get_field_from_name)(void *, const char *);
  void (*field_get_value)(void *, void *, void *);
  void (*field_static_get_value)(void *, void *);
  void (*field_set_value_object)(void *, void *, void *);
  void *(*runtime_invoke)(const void *, void *, void **, void **);
  void *(*object_unbox)(void *);
  void *(*string_new)(const char *);
  int32_t (*string_length)(void *);
  const uint16_t *(*string_chars)(void *);
} ManagedApi;

static ManagedApi api;

static struct {
  void *settings_instance, *video_content, *setting_key, *title_text, *value_text;
  void *settings_nav, *game_nav, *enum_type, *selectable_type;
  const void *get_game_object, *get_transform, *is_active, *child_count, *child_at;
  const void *get_component, *get_component_in_children, *clone, *last_sibling, *destroy;
  const void *set_text, *refresh_nav, *get_nav, *set_nav;
  const void *update_value;
} ui;

static const char lsfg_key[] = "switch_lossless_scaling";
static char last_label[96];
static Jit enum_stub;
static void (*original_update_value)(void *, int, const void *);
static bool resolved;
static bool initialization_failed;

static void *read_field(void *object, void *field) {
  void *result = NULL;
  if (object && field) api.field_get_value(object, field, &result);
  return result;
}

static void *invoke(const void *method, void *object, void **args) {
  void *exception = NULL;
  void *result = api.runtime_invoke(method, object, args, &exception);
  if (exception) {
    static unsigned errors;
    if (errors++ < 4) debugPrintf("[lsfg menu] Unity call raised an exception\n");
    return NULL;
  }
  return result;
}

static int invoke_int(const void *method, void *object) {
  void *boxed = invoke(method, object, NULL);
  return boxed ? *(const int32_t *)api.object_unbox(boxed) : 0;
}

static bool is_active(void *game_object) {
  void *boxed = game_object ? invoke(ui.is_active, game_object, NULL) : NULL;
  return boxed && *(const bool *)api.object_unbox(boxed);
}

static bool key_equals(void *row, const char *expected) {
  void *key = read_field(row, ui.setting_key);
  if (!key || (size_t)api.string_length(key) != strlen(expected)) return false;
  const uint16_t *chars = api.string_chars(key);
  while (*expected && *chars == (unsigned char)*expected) {
    ++chars;
    ++expected;
  }
  return *expected == '\0';
}

static void set_label(void *text, const char *value) {
  if (!text || !value) return;
  void *args[] = {api.string_new(value)};
  const void *setter = api.object_get_virtual_method(text, ui.set_text);
  if (args[0] && setter) invoke(setter, text, args);
}

static void refresh_row_label(void *row, bool force) {
  char buf[96];
  mb_lsfg_format_label(buf, sizeof(buf));
  if (!force && strcmp(buf, last_label) == 0) return;
  strncpy(last_label, buf, sizeof(last_label) - 1);
  last_label[sizeof(last_label) - 1] = '\0';
  set_label(read_field(row, ui.value_text), buf);
}

static void update_value(void *row, int direction, const void *method) {
  if (!key_equals(row, lsfg_key)) {
    original_update_value(row, direction, method);
    return;
  }
  if (direction == 0) return;

  MbLsfgStatus st = mb_lsfg_get_status(NULL, NULL);
  if (st == MB_LSFG_STATUS_NOT_INSTALLED) {
    debugPrintf("[lsfg menu] not installed: put Lossless.dll in %s/lsfg/\n", cp_game_root());
    refresh_row_label(row, true);
    return;
  }
  if (st == MB_LSFG_STATUS_COMPILING || st == MB_LSFG_STATUS_ERROR) {
    refresh_row_label(row, true);
    return;
  }

  int mode = mb_lsfg_get_mode();
  mode = (mode + (direction > 0 ? 1 : MB_LSFG_MODE_COUNT - 1)) % MB_LSFG_MODE_COUNT;
  mb_lsfg_set_mode(mode);
  refresh_row_label(row, true);
  if (sd2_config_save_lsfg(cp_game_root(), mode) != 0)
    debugPrintf("[lsfg menu] failed to persist mode=%d\n", mode);
  else
    debugPrintf("[lsfg menu] selected mode=%d\n", mode);
}

static bool bind_update_value(void) {
  if (original_update_value) return true;
  uintptr_t address = *(const uintptr_t *)ui.update_value;
  /* Verified OpenBonk 0.1.45 EnumSetting::UpdateValue prologue (no PC-relative ops). */
  const uint32_t expected[] = {0xf81e0ffe, 0xa9014ff4, 0x2a0103f4, 0xaa0003f3};
  if (!address || so_find_module_by_addr((void *)address) != &il2cpp_mod ||
      memcmp((const void *)address, expected, sizeof expected) != 0)
    return false;

  typedef struct {
    uint32_t load, branch;
    uintptr_t target;
  } Jump;
  if (R_FAILED(jitCreate(&enum_stub, 0x1000))) return false;
  const Jump resume = {0x58000051, 0xd61f0220, address + sizeof expected};
  uint8_t *code = jitGetRwAddr(&enum_stub);
  memcpy(code, (const void *)address, sizeof expected);
  memcpy(code + sizeof expected, &resume, sizeof resume);
  if (R_FAILED(jitTransitionToExecutable(&enum_stub))) {
    jitClose(&enum_stub);
    return false;
  }

  original_update_value = jitGetRxAddr(&enum_stub);
  const Jump hook = {0x58000051, 0xd61f0220, (uintptr_t)update_value};
  if (so_patch_code((void *)address, &hook, sizeof hook) != 0) {
    original_update_value = NULL;
    jitClose(&enum_stub);
    return false;
  }
  return true;
}

static void *class_in(void *domain, const char *assembly, const char *space, const char *name) {
  const void *loaded = api.domain_assembly_open(domain, assembly);
  void *klass = loaded ? api.class_from_name(api.assembly_get_image(loaded), space, name) : NULL;
  if (!klass) debugPrintf("[lsfg menu] class unavailable: %s (%s)\n", name, assembly);
  return klass;
}

static const void *find_get_component(void *game_object) {
  void *type = api.class_from_name(api.get_corlib(), "System", "Type");
  if (!type) return NULL;
  void *iterator = NULL;
  const void *method;
  while ((method = api.class_get_methods(game_object, &iterator))) {
    if (strcmp(api.method_get_name(method), "GetComponent") == 0 &&
        api.method_get_param_count(method) == 1 &&
        api.class_from_type(api.method_get_param(method, 0)) == type)
      return method;
  }
  return NULL;
}

static bool resolve_menu(void) {
#define LOAD(symbol) do { \
  api.symbol = (void *)so_try_find_addr_rx(&il2cpp_mod, "il2cpp_" #symbol); \
  if (!api.symbol) { debugPrintf("[lsfg menu] missing il2cpp_" #symbol "\n"); return false; } \
} while (0)
  LOAD(domain_get); LOAD(domain_assembly_open); LOAD(assembly_get_image); LOAD(get_corlib);
  LOAD(class_from_name); LOAD(class_from_type); LOAD(class_get_type); LOAD(type_get_object);
  LOAD(class_get_method_from_name); LOAD(class_get_methods); LOAD(method_get_name);
  LOAD(method_get_param_count); LOAD(method_get_param); LOAD(object_get_virtual_method);
  LOAD(class_get_field_from_name);
  LOAD(field_get_value); LOAD(field_static_get_value); LOAD(field_set_value_object);
  LOAD(runtime_invoke); LOAD(object_unbox); LOAD(string_new); LOAD(string_length); LOAD(string_chars);
#undef LOAD
  void *domain = api.domain_get();
  if (!domain) return false;
  void *settings = class_in(domain, "Assembly-CSharp", "", "Settings");
  void *better = class_in(domain, "Assembly-CSharp", "", "BetterSetting");
  void *enumeration = class_in(domain, "Assembly-CSharp", "", "EnumSetting");
  void *nav = class_in(domain, "Assembly-CSharp", "Assets.Scripts.UI.Menu.Windows", "TabsExplicitNavigation");
  void *game_object = class_in(domain, "UnityEngine.CoreModule", "UnityEngine", "GameObject");
  void *component = class_in(domain, "UnityEngine.CoreModule", "UnityEngine", "Component");
  void *transform = class_in(domain, "UnityEngine.CoreModule", "UnityEngine", "Transform");
  void *object = class_in(domain, "UnityEngine.CoreModule", "UnityEngine", "Object");
  void *text = class_in(domain, "Unity.TextMeshPro", "TMPro", "TMP_Text");
  void *selectable = class_in(domain, "UnityEngine.UI", "UnityEngine.UI", "Selectable");
  if (!settings || !better || !enumeration || !nav || !game_object ||
      !component || !transform || !object || !text || !selectable) return false;

#define FIELD(slot, klass, name) do { \
  ui.slot = api.class_get_field_from_name(klass, name); \
  if (!ui.slot) { debugPrintf("[lsfg menu] missing field " name "\n"); return false; } \
} while (0)
#define METHOD(slot, klass, name, count) do { \
  ui.slot = api.class_get_method_from_name(klass, name, count); \
  if (!ui.slot) { debugPrintf("[lsfg menu] missing method " name "\n"); return false; } \
} while (0)
  FIELD(settings_instance, settings, "Instance");
  FIELD(video_content, settings, "videoContent");
  FIELD(settings_nav, settings, "settingsNav");
  FIELD(game_nav, settings, "gameContentNav");
  FIELD(setting_key, better, "_settingName");
  FIELD(title_text, better, "settingName");
  FIELD(value_text, enumeration, "valueText");
  METHOD(get_game_object, component, "get_gameObject", 0);
  METHOD(get_transform, game_object, "get_transform", 0);
  METHOD(is_active, game_object, "get_activeInHierarchy", 0);
  METHOD(child_count, transform, "get_childCount", 0);
  METHOD(child_at, transform, "GetChild", 1);
  METHOD(last_sibling, transform, "SetAsLastSibling", 0);
  METHOD(clone, object, "Internal_CloneSingleWithParent", 3);
  METHOD(destroy, object, "Destroy", 1);
  METHOD(set_text, text, "set_text", 1);
  METHOD(refresh_nav, nav, "Refresh", 0);
  METHOD(get_nav, selectable, "get_navigation", 0);
  METHOD(set_nav, selectable, "set_navigation", 1);
  METHOD(get_component_in_children, game_object, "GetComponentInChildren", 2);
  METHOD(update_value, enumeration, "UpdateValue", 1);
#undef METHOD
#undef FIELD
  ui.enum_type = api.type_get_object(api.class_get_type(enumeration));
  ui.selectable_type = api.type_get_object(api.class_get_type(selectable));
  ui.get_component = find_get_component(game_object);
  return ui.enum_type && ui.selectable_type && ui.get_component;
}

static void *get_child(void *parent, int index) {
  void *args[] = {&index};
  return invoke(ui.child_at, parent, args);
}

static void *get_game_object(void *component) {
  return component ? invoke(ui.get_game_object, component, NULL) : NULL;
}

static void *get_enum_setting(void *game_object) {
  void *args[] = {ui.enum_type};
  return game_object ? invoke(ui.get_component, game_object, args) : NULL;
}

static void *find_selectable(void *game_object) {
  if (!game_object) return NULL;
  void *args[] = {ui.selectable_type};
  void *sel = invoke(ui.get_component, game_object, args);
  if (sel) return sel;
  bool include_inactive = false;
  void *child_args[] = {ui.selectable_type, &include_inactive};
  return invoke(ui.get_component_in_children, game_object, child_args);
}

static void *get_select_on_down(void *sel) {
  void *boxed = sel ? invoke(ui.get_nav, sel, NULL) : NULL;
  if (!boxed) return NULL;
  uint8_t *raw = (uint8_t *)api.object_unbox(boxed);
  return *(void **)(raw + 0x10);
}

static void stitch_vertical_nav(void *prev_obj, void *curr_obj, void *next_obj, bool log_once) {
  void *prev_sel = find_selectable(prev_obj);
  void *curr_sel = find_selectable(curr_obj);
  void *next_sel = find_selectable(next_obj);
  if (!prev_sel || !curr_sel) {
    if (log_once)
      debugPrintf("[lsfg menu] nav skip: prev=%p curr=%p next=%p\n", prev_sel, curr_sel, next_sel);
    return;
  }
  if (get_select_on_down(prev_sel) == curr_sel &&
      (!next_sel || get_select_on_down(curr_sel) == next_sel))
    return;

  void *boxed;
  uint8_t *raw;
  void *args[1];

  boxed = invoke(ui.get_nav, prev_sel, NULL);
  if (boxed) {
    raw = (uint8_t *)api.object_unbox(boxed);
    *(int32_t *)(raw + 0x00) = 4;
    *(void **)(raw + 0x10) = curr_sel;
    args[0] = raw;
    invoke(ui.set_nav, prev_sel, args);
  }
  boxed = invoke(ui.get_nav, curr_sel, NULL);
  if (boxed) {
    raw = (uint8_t *)api.object_unbox(boxed);
    *(int32_t *)(raw + 0x00) = 4;
    *(void **)(raw + 0x08) = prev_sel;
    if (next_sel) *(void **)(raw + 0x10) = next_sel;
    args[0] = raw;
    invoke(ui.set_nav, curr_sel, args);
  }
  if (next_sel) {
    boxed = invoke(ui.get_nav, next_sel, NULL);
    if (boxed) {
      raw = (uint8_t *)api.object_unbox(boxed);
      *(int32_t *)(raw + 0x00) = 4;
      *(void **)(raw + 0x08) = curr_sel;
      args[0] = raw;
      invoke(ui.set_nav, next_sel, args);
    }
  }
}

static void *find_next_selectable_object(void *video, int start_index, int count) {
  for (int i = start_index; i < count; ++i) {
    void *child = get_game_object(get_child(video, i));
    if (is_active(child) && find_selectable(child)) return child;
  }
  return NULL;
}

void mb_lsfg_menu_tick(void) {
  if (initialization_failed) return;
  if (!resolved) {
    resolved = resolve_menu();
    if (!resolved) {
      debugPrintf("[lsfg menu] could not resolve the OpenBonk Settings interface\n");
      debug_log_flush();
      initialization_failed = true;
      return;
    }
  }

  void *settings = NULL;
  api.field_static_get_value(ui.settings_instance, &settings);
  void *video = read_field(settings, ui.video_content);
  if (!is_active(get_game_object(video))) return;

  int count = invoke_int(ui.child_count, video);
  int low_index = -1;
  int lsfg_index = -1;
  void *low_object = NULL;
  void *lsfg_object = NULL;
  void *lsfg_row = NULL;
  for (int i = 0; i < count; ++i) {
    void *child = get_game_object(get_child(video, i));
    void *row = get_enum_setting(child);
    if (key_equals(row, lsfg_key)) {
      lsfg_index = i;
      lsfg_object = child;
      lsfg_row = row;
    } else if (key_equals(row, "low_performance_mode")) {
      low_index = i;
      low_object = child;
    }
  }
  if (lsfg_object) {
    if (lsfg_row) refresh_row_label(lsfg_row, false);
    if (low_object) {
      void *next_object = find_next_selectable_object(video, lsfg_index + 1, count);
      stitch_vertical_nav(low_object, lsfg_object, next_object, false);
    }
    return;
  }
  if (!low_object) return;
  if (!bind_update_value()) {
    debugPrintf("[lsfg menu] could not install the verified selector callback\n");
    debug_log_flush();
    initialization_failed = true;
    return;
  }

  bool world_position_stays = false;
  void *args[] = {low_object, video, &world_position_stays};
  void *clone = invoke(ui.clone, NULL, args);
  if (!clone) return;

  void *row = get_enum_setting(clone);
  void *transform = invoke(ui.get_transform, clone, NULL);
  void *key = api.string_new(lsfg_key);
  if (!row || !transform || !key) {
    void *destroy_args[] = {clone};
    invoke(ui.destroy, NULL, destroy_args);
    return;
  }

  api.field_set_value_object(row, ui.setting_key, key);
  set_label(read_field(row, ui.title_text), "Lossless Scaling");
  refresh_row_label(row, true);

  invoke(ui.last_sibling, transform, NULL);
  for (int i = low_index + 1; i < count; ++i) {
    void *sibling = get_child(video, low_index + 1);
    if (sibling) invoke(ui.last_sibling, sibling, NULL);
  }

  void *settings_nav = read_field(settings, ui.settings_nav);
  void *game_nav = read_field(settings, ui.game_nav);
  if (settings_nav) invoke(ui.refresh_nav, settings_nav, NULL);
  if (game_nav && game_nav != settings_nav) invoke(ui.refresh_nav, game_nav, NULL);

  void *next_object = find_next_selectable_object(video, low_index + 2, count + 1);
  stitch_vertical_nav(low_object, clone, next_object, true);
  debugPrintf("[lsfg menu] inserted Lossless Scaling row after Low performance mode\n");
}
