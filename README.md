# APQ — AUR package query

APQ is a small, unattended AUR helper for Arch Linux.

```sh
apq -S package [package...]  # Install one or more AUR packages
apq -Syu                     # Upgrade installed AUR packages
apq                          # Same as apq -Syu
```

APQ checks foreign packages against the AUR and skips names absent from the
response. Keep official repository packages up to date separately with
`sudo pacman -Syu`.

## Build and install

Install the prerequisites on an up-to-date Arch system, then build as a regular user.

```sh
sudo pacman -S --needed base-devel git curl jansson sudo
make
make test
sudo make install
```

The default destination is `/usr/local/bin/apq`. Run `sudo make uninstall` to
remove it. The tests use temporary directories and stand-ins for external
commands. They need neither root access nor a network connection.

## How it works

- APQ uses Jansson for AUR responses and pacman's libalpm for version comparisons.
  Rebuild APQ after a libalpm major version change.
- Git checkouts live in `~/.cache/apq/<PackageBase>/`. Updates require a
  fast-forward pull. Configure parallel builds in `makepkg.conf`.
- Request split packages by their individual names. APQ groups targets from
  the same base, reads the committed `.SRCINFO` and builds them together.
  It installs only selected outputs and required siblings in one transaction.
- APQ checks installed and repository dependencies first. For missing AUR
  dependencies it prefers an exact package, then checks versioned `Provides`.
  Among compatible AUR providers it picks the most voted one and breaks ties
  alphabetically. It verifies the result with `pacman -T`.
- A failed package produces a nonzero exit status. APQ still tries the remaining
  requested packages.

## Git updates

For package or base names ending in `-git`, APQ checks upstream HEAD and
explicit `#branch=` sources even if the AUR version is unchanged. Fixed tags
and commits do not trigger rebuilds. APQ saves revisions per installed output
in the checkout's `.git/apq-revisions.json` after a successful installation.
An untracked package with a floating source is rebuilt once to establish this
record. Deleting its checkout also removes the record.

## Unattended installation

Run APQ as a regular user. It requests sudo credentials before the first
installation and tries to refresh them every minute during long builds.
Custom sudo policies, makepkg settings or missing signing keys may require
interaction.

## Build file review

Before building an AUR package or dependency, APQ checks the local PKGBUILD,
install scripts, shell helpers, hooks, systemd units and desktop entries. It
stays silent unless a rule matches or a file cannot be checked. Rules focus on
specific actions such as piping a download into a shell.

When prompted, enter a letter and press Enter.

- **y** approves the file and continues checking the remaining files.
- **n**, Enter or end of input cancels this package and any package requiring it.
- **o** shows the full file with line numbers, then repeats the prompt.

APQ saves an approval only after all flagged files have been accepted.
The record in `~/.cache/apq/<PackageBase>/.git/apq-approved` matches a specific
Git commit, set of file contents and set of rules. Delete it to review again.
Edit [src/rules.h](src/rules.h) and rebuild with `make` to customize the rules.

**Only install packages you trust.** The filter matches text patterns. It can
miss harmful commands and does not inspect downloaded source trees, isolate
builds or verify what the resulting programs do.
