#include "apq.h"

#define RPC "https://aur.archlinux.org/rpc/v5/"
enum { BATCH = 32 };

// Search results omit Provides. Query info for the candidates before choosing.
static json_t *request(const char *search, const char **names, size_t count) {
  auto_str url = search ? format(RPC "search/%s?by=provides", search) : strdup(RPC "info");
  char *cmd[8 + 2 * BATCH] = {"curl", "-qfsSgG", "--max-time", "30", "--retry", "2", url};
  for (size_t i = 0; i < count; i++) {
    cmd[7 + 2*i] = "--data-urlencode";
    cmd[8 + 2*i] = format("arg[]=%s", names[i]);
  }
  auto_str response = NULL;
  int status = run(cmd, CAPTURE, &response);
  for (size_t i = 0; i < count; i++) free(cmd[8 + 2*i]);
  if (status) {
    warnx("AUR request failed (curl exit %d)", status);
    return NULL;
  }
  json_auto_t *root = json_loads(response, JSON_REJECT_DUPLICATES, NULL);
  const char *type;
  json_t *results;
  int total;
  if (json_unpack(root, "{s:s,s:o,s:i}", "type", &type, "results", &results,
                  "resultcount", &total) || strcmp(type, search ? "search" : "multiinfo") ||
      !json_is_array(results) || json_array_size(results) != (size_t)total) {
    warnx("Invalid AUR response");
    return NULL;
  }
  return json_incref(results);
}

json_t *aur_info(json_t *names) {
  json_auto_t *packages = json_object();
  const char *batch[BATCH];
  void *it = json_object_iter(names);
  while (it) {
    size_t count = 0, bytes = 0;
    while (it && count < BATCH) {
      const char *name = json_object_iter_key(it);
      size_t length = 7 + 3 * strlen(name);
      if (count && bytes + length > 4000) break;
      bytes += length;
      batch[count++] = name;
      it = json_object_iter_next(names, it);
    }
    json_auto_t *results = request(NULL, batch, count);
    if (!results) return NULL;
    size_t i;
    json_t *pkg;
    json_array_foreach(results, i, pkg) {
      const char *name, *base, *version;
      if (json_unpack(pkg, "{s:s,s:s,s:s}", "Name", &name, "PackageBase", &base,
                      "Version", &version) || !valid_name(base) || !*version ||
          !json_object_get(names, name) || json_object_get(packages, name)) {
        warnx("Invalid AUR package data");
        return NULL;
      }
      json_object_set(packages, name, pkg);
    }
  }
  return json_incref(packages);
}

static bool matches(alpm_depend_t *dep, const char *version) {
  if (dep->mod == ALPM_DEP_MOD_ANY) return true;
  if (!version || !*version) return false;
  int cmp = alpm_pkg_vercmp(version, dep->version);
  switch (dep->mod) {
    case ALPM_DEP_MOD_EQ: return cmp == 0;
    case ALPM_DEP_MOD_GE: return cmp >= 0;
    case ALPM_DEP_MOD_LE: return cmp <= 0;
    case ALPM_DEP_MOD_GT: return cmp > 0;
    case ALPM_DEP_MOD_LT: return cmp < 0;
    default: return false;
  }
}

bool provides(json_t *values, alpm_depend_t *dep) {
  size_t i, len = strlen(dep->name);
  json_t *item;
  json_array_foreach(values, i, item) {
    const char *value = json_string_value(item);
    if (!value || strncmp(value, dep->name, len)) continue;
    if (!value[len] && matches(dep, NULL)) return true;
    if (value[len] == '=' && matches(dep, value + len + 1)) return true;
  }
  return false;
}

json_t *aur_dependency(alpm_depend_t *dep) {
  json_auto_t *names = json_object();
  json_object_set_new(names, dep->name, json_null());
  json_auto_t *exact = aur_info(names);
  if (!exact) return NULL;
  json_t *pkg = json_object_get(exact, dep->name);
  if (pkg && matches(dep, STRING(pkg, "Version"))) return json_incref(pkg);

  json_auto_t *results = request(dep->name, NULL, 0);
  if (!results) return NULL;
  json_object_clear(names);
  size_t i;
  json_array_foreach(results, i, pkg) {
    const char *name = STRING(pkg, "Name");
    if (!name || !valid_name(name)) return NULL;
    json_object_set_new(names, name, json_null());
  }
  json_auto_t *candidates = aur_info(names);
  if (!candidates) return NULL;
  const char *name;
  json_t *best = NULL;
  json_int_t votes = 0;
  json_object_foreach(candidates, name, pkg) {
    if (!provides(json_object_get(pkg, "Provides"), dep)) continue;
    json_int_t score = json_integer_value(json_object_get(pkg, "NumVotes"));
    if (!best || score > votes || (score == votes && strcmp(name, STRING(best, "Name")) < 0)) {
      best = pkg;
      votes = score;
    }
  }
  if (best) printf("Using %s for %s\n", STRING(best, "Name"), dep->name);
  return json_incref(best);
}
