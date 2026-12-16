#!/usr/bin/env bash
# [input.touchpad.gestures] swipe_factor scales the travel a three-finger workspace swipe acts on: the same finger
# travel moves the slide half as far at 0.5, a per-axis table scales a vertical swipe by its vertical factor alone,
# and a reload restores the unscaled distance.
set -euo pipefail

# A window on workspace 1 gives the dynamic group an empty workspace to slide toward.
"$UMBRIEL_UNMAP_CLIENT" swipe-factor 600 400 > /dev/null 2>&1 &
for _ in $(seq 60); do
  [[ $("$UMBRIEL" windows --json | jq length) == 1 ]] && break
  sleep 0.05
done

swipe() { "$UMBRIEL" swipe-test "$@" --json; }
# $1 is the swipe's start time, $2 the slide progress 150 px of finger travel should reach.
expect_progress() {
  swipe begin "$1" > /dev/null
  local progress
  progress=$(swipe update $(($1 + 100)) 0 -150 | jq -r '.progress')
  swipe end $(($1 + 200)) 1 > /dev/null
  "$UMBRIEL" settle
  if [[ $progress != "$2" ]]; then
    echo "150 px of travel at swipe_factor $3 reached progress $progress, expected $2"
    exit 1
  fi
}

expect_progress 1000 0.5 1.0

cat >> "$UMBRIEL_CONFIG" <<'EOF'

[input.touchpad.gestures]
swipe_factor = 0.5
EOF
"$UMBRIEL" msg config-reload > /dev/null
expect_progress 2000 0.25 0.5

# Per axis: a vertical swipe reads only the vertical factor.
sed -i 's/^swipe_factor = .*$/swipe_factor = { horizontal = 4.0, vertical = 0.5 }/' "$UMBRIEL_CONFIG"
"$UMBRIEL" msg config-reload > /dev/null
expect_progress 3000 0.25 "{ horizontal = 4.0, vertical = 0.5 }"

sed -i 's/^swipe_factor = .*$/swipe_factor = 1.0/' "$UMBRIEL_CONFIG"
"$UMBRIEL" msg config-reload > /dev/null
expect_progress 4000 0.5 1.0
