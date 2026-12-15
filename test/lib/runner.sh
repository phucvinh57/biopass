#!/bin/bash
# Runs commands in a test guest. A target is "ctr:<container name>".
# Sourced after common.sh.

# guest_exec <target> <cmd...>
guest_exec() {
  local target=$1
  shift
  case "$target" in
    ctr:*) "$(container_engine)" exec "${target#ctr:}" "$@" ;;
    *) die "unknown guest target '$target'" ;;
  esac
}

# guest_cp <target> <host path> <guest path>
guest_cp() {
  local target=$1 src=$2 dst=$3
  case "$target" in
    ctr:*) "$(container_engine)" cp "$src" "${target#ctr:}:$dst" ;;
    *) die "unknown guest target '$target'" ;;
  esac
}
