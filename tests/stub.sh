#!/usr/bin/bash
set -eu
cmd=${0##*/}
echo "$cmd $*" >> "$LOG"

package() {
  local name=$1 base=$1 version=2-1 extra=''
  case $name in
    private|virtual|absent) return ;;
    tool) version=2 ;;
    other) version=9-1 ;;
    client|libdemo|client-extra|suite-ui|suite-core) base=suite ;;
    fast) extra=',"Provides":["virtual=3"],"NumVotes":50' ;;
    slow) extra=',"Provides":["virtual=2"],"NumVotes":1' ;;
    ancient) extra=',"Provides":["virtual=1"],"NumVotes":900' ;;
    unversioned) extra=',"Provides":["virtual"],"NumVotes":1000' ;;
    tie) extra=',"Provides":["virtual=2"],"NumVotes":50' ;;
    dev-git) version=1-1 ;;
  esac
  if [[ $CASE == current ]]; then version=1-1; fi
  printf '%s{"Version": "%s", "Name":"%s","PackageBase":"%s"%s}' "$comma" "$version" "$name" "$base" "$extra"
  comma=,
  ((total+=1))
}

case $cmd in
  sudo)
    if [[ $1 == pacman && $2 == -R ]]; then
      [[ $3 == --confirm && $4 == -- && $CASE != removefail ]]
      exit
    fi
    if [[ $CASE == changed && $1 == -v ]]; then echo '# changed' >> "$HOME/.cache/apq/demo/PKGBUILD"; fi
    if [[ $1 == -v ]]; then [[ $CASE != noauth ]]; exit; fi
    [[ $1 == pacman && $CASE != installfail ]] ;;
  git)
    if [[ $1 == ls-remote ]]; then
      [[ $CASE != gitfail ]] || exit 128
      printf '%040d\t%s\n' "${REV:-1}" "${!#}"
    elif [[ $1 == clone ]]; then
      [[ $CASE != clonefail ]] || exit 128
      mkdir -p -- "${!#}/.git"
      touch "${!#}/PKGBUILD"
    elif [[ $3 == -c && $5 == ls-files ]]; then
      (cd "$2" && find . -maxdepth 1 -type f -printf '%f\n' | sort)
    elif [[ $3 == rev-parse ]]; then
      printf '%040d\n' "${COMMIT:-1}"
    elif [[ $3 == show ]]; then
      [[ $CASE != infofail && $4 == HEAD:.SRCINFO ]] || exit 1
      name=${2##*/}
      echo "pkgbase = $name"
      case $CASE/$name in
        reviewdep/demo) echo 'depends = tool' ;;
        custom/demo) echo 'install = custom-script' ;;
        deps/demo) printf '\t%s\n' 'depends = local>=1' 'depends = repo' 'makedepends = tool>=2' \
          'checkdepends = tests' 'optdepends = extra' 'depends_other = other' "depends_$(uname -m) = native" ;;
        cycle/demo) echo 'depends = tool' ;;
        cycle/tool) echo 'depends = demo' ;;
        depfail/demo) echo 'depends = bad' ;;
        virtual/demo|missing/demo|unsatisfied/demo) echo 'depends = virtual>=2' ;;
        */suite)
          printf '%s\n' 'pkgname = client' 'depends = libdemo' 'pkgname = libdemo' \
            'pkgname = client-extra' 'depends = unwanted' 'pkgname = suite-ui' \
            'depends = suite-api>=2' 'pkgname = suite-core' 'provides = suite-api=2'
          exit ;;
        */dev-git)
          echo 'source = git+https://example.invalid/pin#commit=123'
          echo 'source = git+https://example.invalid/fixed#tag=v1'
          if [[ $CASE != pinned ]]; then
            echo 'source = alias::git+https://example.invalid/project#branch=dev?signed'
            echo 'source = git://example.invalid/sub'
          fi ;;
      esac
      echo "pkgname = $name"
    else
      [[ $* == *"pull --ff-only"* && $CASE != pullfail ]]
    fi ;;
  makepkg)
    [[ $1 == -D && -d $2/.git && $PACMAN_AUTH == sudo ]]
    name=${2##*/}
    if [[ $3 == --packagelist ]]; then
      for part in client libdemo client-extra suite-ui suite-core; do
        file="$2/$part-2-1-any.pkg.tar.zst"
        if [[ $CASE != noarchive || $part != client ]]; then touch "$file"; fi
        echo "$file"
      done
    else
      [[ $3 == -sc* && $4 == --noconfirm && $name != bad && $CASE != buildfail && ${FAIL_BUILD:-0} == 0 ]] || exit 14
      touch "$HOME/installed-$name"
    fi ;;
  pacman)
    case $1 in
      -Qm)
        case $CASE in
          empty) exit 1 ;;
          database) echo 'database error' >&2; exit 1 ;;
          queryfail) exit 2 ;;
          many) printf 'pkg%s 1-1\n' {1..70} ;;
          git*|pinned) echo 'dev-git 1-1' ;;
          splitup) printf 'client 1-1\nlibdemo 1-1\n' ;;
          *) printf 'demo 1-1\nother 2:1-1\nprivate 1-1\n' ;;
        esac ;;
      -Rp)
        [[ $2 == --print-format && $3 == '%n %v' && $4 == -- ]]
        shift 4
        case $CASE in
          blocked) echo 'required by another package'; exit 1 ;;
          extra) echo 'system 1-1' ;;
          changedversion) echo 'demo 3-1'; exit ;;
          incomplete) exit 0 ;;
        esac
        for name do
          if [[ $name == other ]]; then echo 'other 2:1-1'; else echo "$name 1-1"; fi
        done ;;
      -T)
        dep=${!#}
        [[ $dep == 'local>=1' || -f "$HOME/installed-${dep%%>*}" ]] && exit 0
        [[ $dep == 'virtual>=2' && $CASE != unsatisfied && -f "$HOME/installed-fast" ]] || exit 127 ;;
      -Sp) [[ ${!#} == repo ]] ;;
      -Qp) file=${!#}; file=${file##*/}; echo "${file%-2-*} 2-1" ;;
      -Qq) exit 1 ;;
      *) exit 99 ;;
    esac ;;
  curl)
    case $CASE in
      offline) exit 6 ;;
      invalid) echo '{'; exit ;;
      error) echo '{"type":"error","error":"failed"}'; exit ;;
      malformed) echo '{"type":"multiinfo","resultcount":1,"results":[{"Name":"demo"}]}'; exit ;;
      many) echo '{"type":"multiinfo","resultcount":0,"results":[]}'; exit ;;
    esac
    if [[ $* == *'/search/virtual?by=provides'* ]]; then
      if [[ $CASE == missing ]]; then echo '{"type":"search","resultcount":1,"results":[{"Name":"ancient"}]}'
      else echo '{"type":"search","resultcount":5,"results":[{"Name":"tie"},{"Name":"slow"},{"Name":"unversioned"},{"Name":"ancient"},{"Name":"fast"}]}'; fi
    else
      total=0 comma=''
      printf '{"type":"multiinfo","results":['
      for arg do if [[ $arg == 'arg[]='* ]]; then package "${arg#*=}"; fi; done
      printf '],"resultcount":%d}\n' "$total"
    fi ;;
esac
