#!/usr/bin/env bash
# Opens Build Studio on Linux: game builds, code regeneration, releases, launcher and Android.
cd -- "$(dirname -- "$(realpath -- "${BASH_SOURCE[0]}")")" || exit 1
if message=$("${PYTHON:-python3}" scripts/build_studio.py "$@" 2>&1); then exit 0; fi
# Started from the file manager, an error would otherwise vanish.
mkdir -p local/build-studio
printf '%s\n' "$message" | tee local/build-studio/startup-error.log >&2
notify-send --app-name="Build Studio" "Build Studio could not start" "$(tail -n 1 <<<"$message")" 2>/dev/null
exit 1
