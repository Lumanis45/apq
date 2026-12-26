#include "apq.h"
#include <ctype.h>
#include <regex.h>
#include <stdio.h>
#include <sys/stat.h>
#include "rules.h"

enum { RULE_COUNT = sizeof(rules) / sizeof(*rules) };
static regex_t patterns[RULE_COUNT];

static void init_rules(void) {
  static bool ready;
  if (ready) return;
  for (size_t i = 0; i < RULE_COUNT; i++)
    if (regcomp(&patterns[i], rules[i].pattern, REG_EXTENDED | REG_NOSUB))
      errx(1, "Invalid rule: %s", rules[i].reason);
  ready = true;
}

// Never send escape sequences from a package to the terminal.
static void display(const char *line) {
  for (const unsigned char *p = (const unsigned char *)line; *p; p++) {
    if (isprint(*p) || *p == '\t') fputc(*p, stderr);
    else fprintf(stderr, "\\x%02x", *p);
  }
  fputc('\n', stderr);
}

static bool confirm(FILE *file) {
  char *line = NULL;
  bool accept = false;
  size_t size = 0;
  for (;;) {
    fputs("Proceed? [y] yes  [N] abort  [o] open file > ", stderr);
    fflush(stderr);
    ssize_t n = getline(&line, &size, stdin);
    if (n <= 0) break;
    if (line[n-1] == '\n') line[--n] = '\0';
    if (!n) break;
    if (n != 1) continue;
    int key = tolower((unsigned char)*line);
    if (key == 'n' || key == 'y') {
      accept = key == 'y';
      break;
    }
    if (key != 'o') continue;

    if (fseek(file, 0, SEEK_SET)) break;
    size_t number = 0;
    while (getline(&line, &size, file) >= 0) {
      line[strcspn(line, "\n")] = '\0';
      fprintf(stderr, "%5zu | ", ++number);
      display(line);
    }
    if (!feof(file) || ferror(file)) break;
  }
  free(line);
  return accept;
}

static bool inspect(const char *package, const char *name, FILE *file, bool *approved) {
  char *line = NULL;
  size_t size = 0, number = 0;
  bool found = false;
  ssize_t n;
  while ((n = getline(&line, &size, file)) >= 0) {
    size_t start = ++number;
    if (memchr(line, 0, (size_t)n)) goto invalid;
    line[strcspn(line, "\n")] = '\0';
    char *cmd = line + strspn(line, " \t");
    if (!*cmd || *cmd == '#') continue;
    auto_str text = format("%s", cmd);
    for (;;) {
      size_t end = strlen(text);
      while (end && isspace((unsigned char)text[end-1])) text[--end] = '\0';
      if (!end || (text[end-1] != '\\' && text[end-1] != '|')) break;
      if ((n = getline(&line, &size, file)) < 0) break;
      number++;
      if (memchr(line, 0, (size_t)n)) goto invalid;
      line[strcspn(line, "\n")] = '\0';
      if (text[end-1] == '\\') text[end-1] = '\0';
      char *joined = format("%s%s", text, line);
      free(text);
      text = joined;
    }
    for (size_t i = 0; i < RULE_COUNT; i++) {
      int status = regexec(&patterns[i], text, 0, NULL, 0);
      if (status == REG_NOMATCH) continue;
      if (status) goto invalid;
      fprintf(stderr, "\n[!] Suspicious command detected in %s\n%s:%zu  %s\n    ",
              package, name, start, rules[i].reason);
      display(text);
      found = true;
      break;
    }
  }
  if (!feof(file) || ferror(file)) goto invalid;
  free(line);
  if (!found) return true;
  *approved = true;
  return confirm(file);
invalid:
  free(line);
  warnx("Cannot read build script %s", name);
  return false;
}

static bool script(const char *name, const char *path, const struct stat *st) {
  const char *ext = strrchr(name, '.');
  static const char *extensions[] = {".install", ".sh", ".bash", ".zsh", ".py", ".pl",
    ".rb", ".hook", ".service", ".timer", ".socket", ".path", ".desktop", ".target", NULL};
  for (size_t i = 0; ext && extensions[i]; i++)
    if (!strcmp(ext, extensions[i])) return true;
  if (!S_ISREG(st->st_mode) || st->st_size < 2) return false;
  // A helper may have no extension. Avoid treating cached native binaries as scripts.
  FILE *stream = fopen(path, "r");
  if (!stream) return false;
  bool shebang = fgetc(stream) == '#' && fgetc(stream) == '!';
  fclose(stream);
  return shebang;
}

// Include local edits and untracked helpers. Ignore makepkg's extracted trees.
static json_t *build_files(char *path, json_t *required) {
  auto_str list = NULL;
  if (run(COMMAND("git", "-C", path, "-c", "core.quotePath=false", "ls-files",
                  "--cached", "--others", "--exclude-standard", "--exclude=/src/",
                  "--exclude=/pkg/"), CAPTURE, &list)) return NULL;
  json_auto_t *files = json_copy(required);
  char *state;
  for (char *name = strtok_r(list, "\n", &state); name; name = strtok_r(NULL, "\n", &state)) {
    if (*name == '"') return NULL; // Git quotes filenames containing control characters.
    auto_str full = format("%s/%s", path, name);
    struct stat st;
    if (lstat(full, &st)) return NULL;
    if (script(name, full, &st)) json_object_set_new(files, name, json_null());
  }
  const char *name;
  json_t *unused;
  json_object_foreach(files, name, unused) {
    if (*name == '/' || !strcmp(name, "..") || strstr(name, "../") ||
        strpbrk(name, "\r\n\033")) return NULL;
    auto_str full = format("%s/%s", path, name);
    struct stat st;
    if (lstat(full, &st) || !S_ISREG(st.st_mode)) return NULL;
    json_object_set_new(files, name, json_string(full));
  }
  return json_incref(files);
}

static char *fingerprint(char *path, json_t *files) {
  auto_str rev = NULL;
  if (run(COMMAND("git", "-C", path, "rev-parse", "--verify", "HEAD"), CAPTURE, &rev))
    return NULL;
  char **cmd = calloc(json_object_size(files) + 3, sizeof(*cmd));
  if (!cmd) err(1, "calloc");
  cmd[0] = "sha256sum";
  cmd[1] = "--";
  size_t n = 2;
  const char *key;
  json_t *file;
  json_object_foreach(files, key, file) cmd[n++] = (char *)json_string_value(file);
  auto_str hashes = NULL;
  int status = run(cmd, CAPTURE, &hashes);
  free(cmd);
  if (status || !*hashes || !*rev) return NULL;
  return format("%s\n%s%s", APQ_RULES_ID, rev, hashes);
}

static bool remember(const char *cache, const char *id) {
  auto_str tmp = format("%s.XXXXXX", cache);
  int fd = mkstemp(tmp);
  if (fd < 0) return false;
  ssize_t n = write(fd, id, strlen(id));
  if (close(fd) || n != (ssize_t)strlen(id) || rename(tmp, cache)) {
    unlink(tmp);
    return false;
  }
  return true;
}

int scan(char *path, json_t *required, const char *package, char **snapshot) {
  init_rules();
  json_auto_t *files = build_files(path, required);
  auto_str id = files ? fingerprint(path, files) : NULL;
  if (!id) {
    warnx("Cannot check build files for %s", package);
    return 1;
  }
  if (*snapshot) {
    if (!strcmp(*snapshot, id)) return 0;
    warnx("Build files changed during review of %s", package);
    return 1;
  }
  *snapshot = strdup(id);
  if (!*snapshot) err(1, "strdup");
  auto_str cache = format("%s/.git/apq-approved", path);
  FILE *saved = fopen(cache, "r");
  if (saved) {
    auto_str previous = NULL;
    size_t capacity = 0;
    ssize_t n = getdelim(&previous, &capacity, '\0', saved);
    bool same = feof(saved) && n == (ssize_t)strlen(id) && !strcmp(previous, id);
    fclose(saved);
    if (same) return 0;
  }

  const char *name;
  json_t *file;
  bool approved = false;
  json_object_foreach(files, name, file) {
    FILE *stream = fopen(json_string_value(file), "r");
    if (!stream) return 1;
    bool ok = inspect(package, name, stream, &approved);
    fclose(stream);
    if (!ok) {
      warnx("Build file not approved: %s", name);
      return 1;
    }
  }
  if (approved && !remember(cache, id)) warn("Cannot save approval for %s", package);
  return 0;
}
