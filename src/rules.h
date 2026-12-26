// POSIX extended regular expressions, matched against one logical line.
// Keep the trigger specific. A downloader or decoder alone is routine.
#define SHELL "((/usr)?/bin/)?(ba|da|z|k)?sh([[:space:];|&)\"']|$)"
#define FETCH "(curl|wget)[[:space:]]"
#define DECODE "base64[[:space:]][^;|]*(--decode|-[A-Za-z]*d)"
#define PIPE "[^;|]*[|][[:space:]]*"
#define HOME_DIR "(~|[$]HOME|[$][{]HOME[}])/"
#define BIN "((/usr)?/bin/)?"
#define CMD "(^|[;&|{]|[$][(]|^Exec[A-Za-z]*[[:space:]]*=)[[:space:]]*" BIN \
            "((ba|da|z|k)?sh[[:space:]]+-c[[:space:]]+[\"'][[:space:]]*" BIN ")?"

static const struct { const char *reason, *pattern; } rules[] = {
  {"Downloaded content passed to a shell", CMD FETCH PIPE SHELL},
  {"Decoded content passed to a shell", CMD DECODE PIPE SHELL},
  {"Executing downloaded or decoded content",
   CMD "(eval|((ba|da|z|k)?sh)[[:space:]]+-c)[[:space:]]+[\"']?[$][(][[:space:]]*("
   FETCH "|" DECODE ")"},
  {"Executing a download via process substitution",
   CMD "(ba|da|z|k)?sh[[:space:]]+<[(][[:space:]]*" FETCH},
  {"Privilege escalation in a build script", CMD "(sudo|doas|pkexec)[[:space:]]+"},
  {"Access to private credentials",
   HOME_DIR "[.](ssh/(id_(rsa|ed25519|ecdsa|dsa)|authorized_keys)|aws/credentials|"
   "gnupg/private-keys-v1[.]d|mozilla/firefox/[^/ ]+/(logins[.]json|key4[.]db)|"
   "config/(chromium|google-chrome)/[^/]+/Login Data)([^[:alnum:]_.-]|$)"},
  {"Writing to user startup files",
   "(>>?|" CMD "(tee|cp|mv|install)[[:space:]]+[^;|]*)"
   "[[:space:]]*[\"']?" HOME_DIR "[.](bashrc|bash_profile|profile|zshrc|config/(autostart|systemd/user))(/|[^[:alnum:]_.-]|$)"},
};
