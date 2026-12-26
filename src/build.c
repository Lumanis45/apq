#include "apq.h"
#include <stdio.h>
#include <sys/utsname.h>

struct build {
  const char *base;
  const struct build *parent;
  json_t *sections;
  json_t *selected;
};

static int process(struct build *build, bool *updated);

// Read the committed metadata without sourcing a PKGBUILD just to check for updates.
// The empty section contains the shared dependencies of the package base.
static int parse_info(struct build *b, char *info, json_t *sources, json_t *files) {
  struct utsname host;
  if (uname(&host)) err(1, "uname");
  json_t *section = NULL;
  char *state;
  for (char *key = strtok_r(info, "\n", &state); key; key = strtok_r(NULL, "\n", &state)) {
    key += strspn(key, " \t");
    char *sep = strstr(key, " = ");
    if (!sep || !sep[3]) continue;
    *sep = '\0';
    char *value = sep + 3;
    char *arch = strchr(key, '_');
    if (arch) {
      *arch++ = '\0';
      if (strcmp(arch, host.machine)) continue;
    }
    if (!strcmp(key, "pkgbase") || !strcmp(key, "pkgname")) {
      if (!valid_name(value)) return 1;
      if (!strcmp(key, "pkgbase")) {
        if (strcmp(value, b->base)) return 1;
        value = "";
      }
      section = json_pack("{s:[],s:[]}", "deps", "provides");
      json_object_set_new(b->sections, value, section);
    } else if (section) {
      if (!strcmp(key, "install")) json_object_set_new(files, value, json_null());
      if (!strcmp(key, "source")) json_array_append_new(sources, json_string(value));
      if (!strcmp(key, "provides"))
        json_array_append_new(json_object_get(section, "provides"), json_string(value));
      if (!strcmp(key, "depends") || !strcmp(key, "makedepends") || !strcmp(key, "checkdepends"))
        json_array_append_new(json_object_get(section, "deps"), json_string(value));
    }
  }
  return !json_object_get(b->sections, "");
}

static int dependency(struct build *b, alpm_depend_t *dep, char *spec, json_t *queue) {
  if (!dep || !valid_name(dep->name)) return 1;
  int status = run(COMMAND("pacman", "-T", "--", spec), QUIET, NULL);
  if (status != 127) return status;

  // Siblings belong in the same pacman transaction, including transitive siblings.
  const char *name = dep->name;
  json_t *section = json_object_get(b->sections, name);
  if (!section) {
    json_object_foreach(b->sections, name, section) {
      if (*name && provides(json_object_get(section, "provides"), dep)) break;
    }
  }
  if (name && section) {
    if (!json_object_get(b->selected, name)) {
      json_object_set_new(b->selected, name, json_false());
      json_array_extend(queue, json_object_get(section, "deps"));
    }
    return 0;
  }

  status = run(COMMAND("pacman", "-Sp", "--noconfirm", "--", spec), QUIET, NULL);
  if (status != 1) return status;
  json_auto_t *pkg = aur_dependency(dep);
  if (!pkg) return 1;
  json_auto_t *selected = json_pack("{s:b}", STRING(pkg, "Name"), 1);
  struct build child = {STRING(pkg, "PackageBase"), b, NULL, selected};
  bool updated = false;
  if (process(&child, &updated)) return 1;
  return run(COMMAND("pacman", "-T", "--", spec), QUIET, NULL);
}

static int resolve_deps(struct build *b) {
  json_auto_t *queue = json_copy(json_object_get(json_object_get(b->sections, ""), "deps"));
  const char *name;
  json_t *unused;
  json_object_foreach(b->selected, name, unused) {
    json_t *section = json_object_get(b->sections, name);
    if (!section) {
      warnx("%s does not produce %s", b->base, name);
      return 1;
    }
    json_array_extend(queue, json_object_get(section, "deps"));
  }
  for (size_t i = 0; i < json_array_size(queue); i++) {
    char *spec = (char *)json_string_value(json_array_get(queue, i));
    alpm_depend_t *dep = alpm_dep_from_string(spec);
    int status = dependency(b, dep, spec, queue);
    if (dep) alpm_dep_free(dep);
    if (status) {
      warnx("Cannot satisfy %s for %s", spec, b->base);
      return 1;
    }
  }
  return 0;
}

static int install_outputs(struct build *b, char *path, char *recipe) {
  auto_str files = NULL;
  if (run(COMMAND("makepkg", "-D", path, "--packagelist", "-p", recipe), CAPTURE, &files))
    return 1;

  // Read actual package names. Prefixes cannot distinguish foo from foo-tools.
  json_auto_t *archives = json_object();
  char *state;
  for (char *file = strtok_r(files, "\n", &state); file; file = strtok_r(NULL, "\n", &state)) {
    if (*file != '/' || access(file, R_OK)) continue;
    auto_str info = NULL;
    if (run(COMMAND("pacman", "-Qp", "--", file), CAPTURE, &info)) return 1;
    info[strcspn(info, " \n")] = '\0';
    if (json_object_get(b->selected, info))
      json_object_set_new(archives, info, json_string(file));
  }

  size_t count = json_object_size(b->selected);
  char *install[] = {"sudo", "pacman", "-U", "--noconfirm"};
  char *asdeps[] = {"sudo", "pacman", "-D", "--asdeps", "--"};
  size_t n = sizeof(install) / sizeof(*install), m = sizeof(asdeps) / sizeof(*asdeps);
  char **cmd = calloc(n + count + 3, sizeof(*cmd));
  char **mark = calloc(m + count + 1, sizeof(*mark));
  if (!cmd || !mark) err(1, "calloc");
  memcpy(cmd, install, sizeof(install));
  memcpy(mark, asdeps, sizeof(asdeps));
  if (b->parent) cmd[n++] = "--asdeps";
  cmd[n++] = "--";
  size_t first = m;
  int status = 1;
  const char *name;
  json_t *requested;
  json_object_foreach(b->selected, name, requested) {
    char *file = (char *)STRING(archives, name);
    if (!file) {
      warnx("No archive for %s", name);
      goto out;
    }
    cmd[n++] = file;
    if (!b->parent && json_is_false(requested) &&
        run(COMMAND("pacman", "-Qq", "--", (char *)name), QUIET, NULL))
      mark[m++] = (char *)name;
  }
  status = run(cmd, INHERIT, NULL);
  if (!status && m > first) status = run(mark, INHERIT, NULL);
out:
  free(cmd);
  free(mark);
  return status;
}

static int compile(struct build *b, char *path, bool vcs) {
  // pkgver() rewrites its build script. Keep the tracked PKGBUILD clean for git pull.
  auto_str copy = NULL;
  char *recipe = "PKGBUILD";
  if (vcs) {
    auto_str original = format("%s/PKGBUILD", path);
    copy = format("%s/.apq-XXXXXX", path);
    int fd = mkstemp(copy);
    if (fd < 0) return 1;
    close(fd);
    if (run(COMMAND("cp", "--", original, copy), INHERIT, NULL)) {
      unlink(copy);
      return 1;
    }
    recipe = strrchr(copy, '/') + 1;
  }

  bool split = json_object_size(b->sections) > 2;
  char *flags = split ? "-scf" : vcs ? "-scif" : "-sci";
  int status = run(COMMAND("makepkg", "-D", path, flags, "--noconfirm", "-p", recipe,
                           b->parent && !split ? "--asdeps" : NULL), INHERIT, NULL);
  if (!status && split) status = install_outputs(b, path, recipe);
  if (copy) unlink(copy);
  return status;
}

static char *package_chain(const struct build *b) {
  const char *name = json_object_iter_key(json_object_iter(b->selected));
  if (!b->parent) return format("%s", name);
  auto_str parent = package_chain(b->parent);
  return format("%s -> %s", parent, name);
}

static int process(struct build *b, bool *updated) {
  for (const struct build *p = b->parent; p; p = p->parent) {
    if (!strcmp(b->base, p->base)) {
      warnx("Dependency cycle involving %s", b->base);
      return 1;
    }
  }
  auto_str path = checkout(b->base);
  if (!path) return 1;
  auto_str info = NULL;
  if (run(COMMAND("git", "-C", path, "show", "HEAD:.SRCINFO"), CAPTURE, &info)) return 1;
  json_auto_t *sources = json_array();
  json_auto_t *sections = json_object();
  json_auto_t *files = json_pack("{s:n}", "PKGBUILD");
  b->sections = sections;
  if (parse_info(b, info, sources, files)) return 1;

  const char *name;
  json_t *force;
  bool vcs = git_package(b->base);
  json_object_foreach(b->selected, name, force) vcs |= git_package(name);
  json_auto_t *revisions = NULL;
  if (vcs) {
    revisions = git_revisions(sources);
    if (!revisions) {
      warnx("Cannot check Git sources for %s", b->base);
      return 1;
    }
    auto_str file = format("%s/.git/apq-revisions.json", path);
    json_auto_t *state = json_load_file(file, 0, NULL);
    void *next;
    json_object_foreach_safe(b->selected, next, name, force) {
      if (json_is_true(force)) continue;
      if (!json_object_size(revisions) || json_equal(json_object_get(state, name), revisions))
        json_object_del(b->selected, name);
      else {
        printf("%s: new or untracked Git revision\n", name);
        json_object_set_new(b->selected, name, json_true());
      }
    }
    if (!json_object_size(b->selected)) return 0;
  }

  *updated = true;
  fflush(stdout);
  auto_str package = package_chain(b);
  auto_str snapshot = NULL;
  if (scan(path, files, package, &snapshot) || resolve_deps(b)) return 1;
  authenticate();
  // Installing dependencies can take hours. Recheck the inputs before makepkg.
  if (scan(path, files, package, &snapshot) || compile(b, path, vcs)) return 1;
  if (vcs && save_revisions(path, b->selected, revisions)) {
    warnx("Could not save Git revisions for %s", b->base);
    return 1;
  }
  return 0;
}

int install(const char *base, json_t *targets, bool *updated) {
  struct build b = {base, NULL, NULL, targets};
  if (!process(&b, updated)) return 0;
  warnx("Failed to install %s", base);
  return 1;
}
