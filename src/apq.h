#pragma once

#include <alpm.h>
#include <err.h>
#include <jansson.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define COMMAND(...) (char *[]){__VA_ARGS__, NULL}
#define STRING(obj, key) json_string_value(json_object_get(obj, key))

static inline void release_string(char **s) { free(*s); }
#define auto_str __attribute__((cleanup(release_string))) char *

enum output { INHERIT, QUIET, CAPTURE, CAPTURE_BOTH };
int run(char *argv[], enum output mode, char **text);
char *format(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
bool valid_name(const char *name);
void authenticate(void);

json_t *aur_info(json_t *names);
json_t *aur_dependency(alpm_depend_t *dep);
bool provides(json_t *values, alpm_depend_t *dep);

char *checkout(const char *base);
bool git_package(const char *name);
json_t *git_revisions(json_t *sources);
int save_revisions(const char *path, json_t *names, json_t *revisions);
int scan(char *path, json_t *required, const char *package, char **snapshot);

// Each key is a selected output. False means "only if upstream changed".
int install(const char *base, json_t *targets, bool *updated);
