#include "apq.h"
#include <stdio.h>
#include <sys/stat.h>

char *checkout(const char *base) {
  const char *home = getenv("HOME");
  if (!home || *home != '/') errx(1, "HOME must be an absolute path");
  auto_str cache = format("%s/.cache/apq", home);
  auto_str path = format("%s/%s", cache, base);
  struct stat st;
  if (lstat(path, &st) == 0) {
    auto_str dir = format("%s/.git", path);
    if (!S_ISDIR(st.st_mode) || lstat(dir, &st) || !S_ISDIR(st.st_mode)) {
      warnx("Invalid cache directory: %s", path);
      return NULL;
    }
    if (run(COMMAND("git", "-C", path, "pull", "--ff-only", "-q"), INHERIT, NULL))
      return NULL;
  } else {
    auto_str url = format("https://aur.archlinux.org/%s.git", base);
    if (run(COMMAND("mkdir", "-p", "--", cache), INHERIT, NULL) ||
        run(COMMAND("git", "clone", "-q", "--", url, path), INHERIT, NULL))
      return NULL;
  }
  return strdup(path);
}

bool git_package(const char *name) {
  size_t n = strlen(name);
  return n > 4 && !strcmp(name + n - 4, "-git");
}

// Follow makepkg's HEAD and #branch= forms. Tags and commits are pinned.
static char *git_ref(const char *source) {
  const char *fragment = strchr(source, '#');
  if (!fragment) return format("HEAD");
  if (strncmp(fragment, "#branch=", 8)) return NULL;
  char *ref = format("refs/heads/%s", fragment + 8);
  ref[strcspn(ref, "?")] = '\0';
  return ref;
}

json_t *git_revisions(json_t *sources) {
  json_auto_t *revs = json_object();
  size_t i;
  json_t *value;
  json_array_foreach(sources, i, value) {
    const char *source = json_string_value(value);
    auto_str copy = format("%s", source);
    char *url = strstr(copy, "::");
    url = url ? url + 2 : copy;
    if (!strncmp(url, "git+", 4)) url += 4;
    else if (strncmp(url, "git://", 6)) continue;

    auto_str ref = git_ref(source);
    if (!ref) continue;
    url[strcspn(url, "#?")] = '\0';
    auto_str result = NULL;
    if (run(COMMAND("git", "ls-remote", "--exit-code", "--", url, ref), CAPTURE, &result))
      return NULL;
    size_t n = strspn(result, "0123456789abcdef");
    if ((n != 40 && n != 64) || result[n] != '\t') return NULL;
    result[strcspn(result, "\n")] = '\0';
    if (strcmp(result + n + 1, ref)) return NULL;
    result[n] = '\0';
    json_object_set_new(revs, source, json_string(result));
  }
  return json_incref(revs);
}

// makepkg can continue with a cached mirror after a failed fetch. Never mark
// a new revision as installed when the mirror still points at an old commit.
static bool mirror_matches(const char *path, const char *source, const char *revision) {
  auto_str spec = format("%s", source);
  auto_str ref = git_ref(source);
  if (!ref) return false;
  char *alias = strstr(spec, "::");
  char *name = spec;
  if (alias) *alias = '\0';
  else {
    spec[strcspn(spec, "#?")] = '\0';
    size_t len = strlen(spec);
    if (len && spec[len - 1] == '/') spec[len - 1] = '\0';
    name = strrchr(spec, '/');
    if (!name) return false;
    char *suffix = strstr(++name, ".git");
    if (suffix) *suffix = '\0';
  }
  if (!*name || strchr(name, '/') || !strcmp(name, "..")) return false;
  auto_str dir = format("%s/%s", path, name);
  if (access(dir, F_OK)) return true; // makepkg may use a custom SRCDEST.
  auto_str hash = NULL;
  if (run(COMMAND("git", "--git-dir", dir, "rev-parse", "--verify", ref), CAPTURE, &hash))
    return false;
  hash[strcspn(hash, "\n")] = '\0';
  return !strcmp(hash, revision);
}

int save_revisions(const char *path, json_t *names, json_t *revisions) {
  const char *source;
  json_t *revision;
  json_object_foreach(revisions, source, revision) {
    if (!mirror_matches(path, source, json_string_value(revision))) {
      warnx("Cached Git source differs from the upstream revision");
      return 1;
    }
  }
  auto_str file = format("%s/.git/apq-revisions.json", path);
  json_auto_t *state = json_load_file(file, 0, NULL);
  if (!json_is_object(state)) {
    json_decref(state);
    state = json_object();
  }
  const char *name;
  json_t *unused;
  json_object_foreach(names, name, unused) json_object_set(state, name, revisions);

  auto_str tmp = format("%s.XXXXXX", file);
  int fd = mkstemp(tmp);
  if (fd < 0) return 1;
  int failed = json_dumpfd(state, fd, JSON_COMPACT);
  if (close(fd) || failed || rename(tmp, file)) {
    unlink(tmp);
    return 1;
  }
  return 0;
}
