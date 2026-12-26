#define _GNU_SOURCE
#include "apq.h"
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <spawn.h>
#include <stdio.h>
#include <sys/wait.h>

char *format(const char *fmt, ...) {
  va_list args;
  char *s;
  va_start(args, fmt);
  int n = vasprintf(&s, fmt, args);
  va_end(args);
  if (n < 0) err(1, "vasprintf");
  return s;
}

int run(char *argv[], enum output mode, char **text) {
  posix_spawn_file_actions_t actions;
  int pipefd[2], error = posix_spawn_file_actions_init(&actions);
  if (error) errx(1, "spawn: %s", strerror(error));

  if (mode == CAPTURE || mode == CAPTURE_BOTH) {
    if (pipe2(pipefd, O_CLOEXEC)) err(1, "pipe");
    error = posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDOUT_FILENO);
    if (!error && mode == CAPTURE_BOTH)
      error = posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDERR_FILENO);
  } else if (mode == QUIET) {
    error = posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    if (!error)
      error = posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
  }

  pid_t pid;
  if (!error) error = posix_spawnp(&pid, argv[0], &actions, NULL, argv, environ);
  posix_spawn_file_actions_destroy(&actions);
  if (error) errx(1, "%s: %s", argv[0], strerror(error));

  if (mode == CAPTURE || mode == CAPTURE_BOTH) {
    close(pipefd[1]);
    FILE *stream = fdopen(pipefd[0], "r");
    if (!stream) err(1, "fdopen");
    size_t capacity = 0;
    *text = NULL;
    ssize_t n = getdelim(text, &capacity, '\0', stream);
    if (!feof(stream) || ferror(stream)) errx(1, "Invalid output from %s", argv[0]);
    if (n < 0) {
      free(*text);
      *text = strdup("");
      if (!*text) err(1, "strdup");
    }
    fclose(stream);
  }

  int status;
  while (waitpid(pid, &status, 0) < 0)
    if (errno != EINTR) err(1, "waitpid");
  return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static void *keep_alive(void *unused) {
  (void)unused;
  for (;;) {
    sleep(60);
    if (run(COMMAND("sudo", "-n", "-v"), INHERIT, NULL)) {
      warnx("Could not renew sudo credentials");
      return NULL;
    }
  }
}

void authenticate(void) {
  static bool ready;
  if (ready) return;
  // makepkg otherwise defaults to sudo -k, discarding the cached credentials.
  if (setenv("PACMAN_AUTH", "sudo", 0)) err(1, "setenv");
  if (run(COMMAND("sudo", "-v"), INHERIT, NULL)) errx(1, "sudo authentication failed");
  pthread_t thread;
  int error = pthread_create(&thread, NULL, keep_alive, NULL);
  if (error) errx(1, "sudo keep-alive: %s", strerror(error));
  pthread_detach(thread);
  ready = true;
}

bool valid_name(const char *name) {
  const char *allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789@._+-";
  return *name && *name != '-' && *name != '.' && strlen(name) <= NAME_MAX &&
         !name[strspn(name, allowed)];
}

static json_t *package_list(char *list) {
  json_t *names = json_object();
  char *state;
  for (char *line = strtok_r(list, "\n", &state); line; line = strtok_r(NULL, "\n", &state)) {
    char *version = strchr(line, ' ');
    if (!version || !version[1] || strpbrk(version + 1, " \t\r"))
      errx(1, "Invalid pacman output");
    *version++ = '\0';
    if (!valid_name(line) || json_object_get(names, line) ||
        json_object_set_new(names, line, json_string(version)))
      errx(1, "Invalid pacman package entry: %s", line);
  }
  return names;
}

static json_t *foreign_packages(void) {
  char *list;
  // An empty result and a database error both return 1. Only errors print a diagnostic.
  int status = run(COMMAND("pacman", "-Qm"), CAPTURE_BOTH, &list);
  if (status && !(status == 1 && !*list)) errx(1, "pacman -Qm failed: %s", list);
  json_t *names = package_list(list);
  free(list);
  return names;
}

static int remove_packages(json_t *names, json_t *packages) {
  const char *name;
  json_t *version;
  json_object_foreach(names, name, version) {
    if (!json_object_get(packages, name))
      errx(1, "%s not found in AUR. Removal cancelled.", name);
  }

  // Check dependencies and refuse any expansion beyond the exact installed targets.
  char *preview[] = {"pacman", "-Rp", "--print-format", "%n %v", "--"};
  char *remove[] = {"sudo", "pacman", "-R", "--confirm", "--"};
  _Static_assert(sizeof(preview) == sizeof(remove), "Target offsets must match");
  size_t offset = sizeof(preview) / sizeof(*preview);
  char **cmd = calloc(offset + json_object_size(names) + 1, sizeof(*cmd));
  if (!cmd) err(1, "calloc");
  memcpy(cmd, preview, sizeof(preview));
  json_object_foreach(names, name, version) cmd[offset++] = (char *)name;

  auto_str plan = NULL;
  int status = run(cmd, CAPTURE, &plan);
  if (status) {
    fputs(plan, stderr);
  } else {
    json_auto_t *targets = package_list(plan);
    if (!json_equal(names, targets)) {
      warnx("Removal plan differs from requested packages. Removal cancelled.");
      status = 1;
    } else {
      memcpy(cmd, remove, sizeof(remove));
      status = run(cmd, INHERIT, NULL);
    }
  }
  free(cmd);
  return status != 0;
}

int main(int argc, char **argv) {
  bool upgrade = argc == 1 || (argc == 2 && !strcmp(argv[1], "-Syu"));
  bool list = argc == 2 && !strcmp(argv[1], "-Q");
  bool remove = argc >= 3 && !strcmp(argv[1], "-R");
  bool add = argc >= 3 && !strcmp(argv[1], "-S");
  if (!upgrade && !list && !remove && !add)
    errx(1, "Usage: apq [-Syu | -Q | -S <package>... | -R <package>...]");

  json_auto_t *names = (upgrade || list) ? foreign_packages() : json_object();
  if (add || remove) {
    json_auto_t *installed = remove ? foreign_packages() : NULL;
    for (int i = 2; i < argc; i++) {
      if (!valid_name(argv[i])) errx(1, "Invalid package name: %s", argv[i]);
      json_t *version = remove ? json_object_get(installed, argv[i]) : json_null();
      if (!version) errx(1, "%s is not an installed foreign package. Removal cancelled.", argv[i]);
      json_object_set(names, argv[i], version);
    }
  }

  json_auto_t *packages = aur_info(names);
  if (!packages) return 1;
  if (remove) return remove_packages(names, packages);
  if (list) {
    const char *name;
    json_t *version;
    json_object_foreach(names, name, version)
      if (json_object_get(packages, name)) printf("%s %s\n", name, json_string_value(version));
    if (!json_object_size(packages)) puts("No installed packages matched the AUR.");
    return 0;
  }

  if (setenv("GIT_TERMINAL_PROMPT", "0", 1)) err(1, "setenv");
  json_auto_t *groups = json_object();
  int failed = 0;
  const char *name, *base;
  json_t *local, *targets;
  json_object_foreach(names, name, local) {
    json_t *pkg = json_object_get(packages, name);
    if (!pkg) {
      if (!upgrade) {
        warnx("%s not found in AUR", name);
        failed = 1;
      }
      continue;
    }
    base = STRING(pkg, "PackageBase");
    const char *version = STRING(pkg, "Version");
    bool force = !upgrade || alpm_pkg_vercmp(json_string_value(local), version) < 0;
    if (!force && !git_package(name) && !git_package(base)) continue;
    if (upgrade && force) printf("%s: %s -> %s\n", name, json_string_value(local), version);
    if (!json_object_get(groups, base)) json_object_set_new(groups, base, json_object());
    json_object_set_new(json_object_get(groups, base), name, json_boolean(force));
  }

  bool updated = false;
  json_object_foreach(groups, base, targets) {
    fflush(stdout);
    if (install(base, targets, &updated)) failed = 1;
  }
  if (upgrade && !updated && !failed) puts("No AUR updates available.");
  return failed;
}
