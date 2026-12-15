#!/bin/bash
# Container side of build.sh, run inside docker.io/nixos/nix. Not for the host.
#   inner.sh package  <deb>   build package.nix from <deb>, check its ELFs,
#                             evaluate a NixOS system with the module enabled
#   inner.sh pam-test <deb>   run the NixOS VM test (pam-test.nix), needs KVM
# Reads flake.nix, flake.lock and nix/ from $SRC (default /src) and the .nix
# files next to this script. Works on a copy, so $SRC may be read-only.
# Exit: 0 pass, 1 failed, 2 usage.

set -u
mode=${1:-}
deb=${2:-}
src=${SRC:-/src}
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)

fail() {
  printf 'not ok - %s\n' "$*"
  exit 1
}
pass() { printf 'ok - %s\n' "$*"; }

case "$mode" in package | pam-test) ;; *)
  echo "usage: inner.sh package|pam-test <deb>" >&2
  exit 2
  ;;
esac
[ -f "$deb" ] || {
  echo "no package at '$deb'" >&2
  exit 2
}
command -v nix >/dev/null 2>&1 || {
  echo "nix not found: run this in the nixos/nix image" >&2
  exit 2
}

work=$(mktemp -d /tmp/biopass-nix.XXXXXX)
mkdir -p "$work/repo" "$work/test"
cp "$src/flake.nix" "$src/flake.lock" "$work/repo/" || exit 2
cp -R "$src/nix" "$work/repo/" || exit 2
cp "$here/checks.nix" "$here/pam-test.nix" "$work/test/" || exit 2
nix_args=(--file "$work/test/checks.nix" --argstr repo "$work/repo" --argstr deb "$deb")

echo "# $(nix --version), package $(basename "$deb")"
echo "# nixpkgs $(nix eval --raw "${nix_args[@]}" nixpkgsVersion)"

if [ "$mode" = pam-test ]; then
  echo "# building the NixOS test (boots two VMs)"
  if nix build -L --no-link --print-out-paths "${nix_args[@]}" pamTest; then
    pass "NixOS PAM and keyring test"
    exit 0
  fi
  fail "NixOS PAM and keyring test (see the log above)"
fi

pkg=$(nix build -L --no-link --print-out-paths "${nix_args[@]}" package) ||
  fail "package.nix builds from the local deb"
pass "package.nix builds from the local deb: $pkg"

rc=0
if nix build -L --no-link "${nix_args[@]}" elfCheck; then
  pass "every shipped ELF resolves its libraries and symbols"
else
  echo "not ok - every shipped ELF resolves its libraries and symbols (see the log above)"
  rc=1
fi

drv=$(nix eval --raw "${nix_args[@]}" toplevel.drvPath) ||
  fail "a NixOS system with programs.biopass.enable evaluates"
pass "a NixOS system with programs.biopass.enable evaluates: $drv"

for svc in $(nix eval --raw "${nix_args[@]}" pamText --apply 'a: toString (builtins.attrNames a)'); do
  text=$(nix eval --raw "${nix_args[@]}" "pamText.$svc") || fail "PAM text of $svc evaluates"
  auth=$(printf '%s\n' "$text" | grep '^auth ')
  bp_line=$(printf '%s\n' "$auth" | grep -n 'libbiopass_pam\.so' | head -1)
  unix_line=$(printf '%s\n' "$auth" | grep -n 'pam_unix\.so' | head -1)
  # The image has no awk: split "auth <control> <module> ..." with read.
  read -r _ control module _ <<<"${bp_line#*:}"
  if [ -n "$bp_line" ] && [ -n "$unix_line" ] && [ "${bp_line%%:*}" -lt "${unix_line%%:*}" ] &&
    [ "$control" = sufficient ]; then
    pass "$svc: Biopass is a sufficient auth rule before pam_unix"
  else
    printf 'not ok - %s: Biopass is a sufficient auth rule before pam_unix\n%s\n' "$svc" "$auth"
    rc=1
  fi
  case "$module" in
    "$pkg"/*) found=$([ -f "$module" ] && echo yes) ;;
    *) found="" ;;
  esac
  if [ -n "$found" ]; then
    pass "$svc: PAM module path exists in the package"
  else
    echo "not ok - $svc: PAM module path exists in the package ($module)"
    rc=1
  fi
done

# The /usr links Biopass needs (module.nix) must point at files that exist.
while read -r type path _ _ _ _ target; do
  case "$type:$target" in
    L*:"$pkg"/*)
      if [ -e "$target" ]; then
        pass "link $path -> package file exists"
      else
        echo "not ok - link $path -> $target: missing in the package"
        rc=1
      fi
      ;;
  esac
done < <(nix eval --raw "${nix_args[@]}" tmpfilesRules --apply 'builtins.concatStringsSep "\n"')
exit "$rc"
