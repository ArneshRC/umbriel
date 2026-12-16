#!/usr/bin/env bash
# A bar's menu fades out with [animation.layers] when the compositor dismisses it and the client destroys it, as a
# layer does when it unmaps, instead of vanishing on the first frame.
set -euo pipefail
source "$UMBRIEL_HARNESS_LIB"

readonly OPEN="$UMBRIEL_RUNTIME_DIR/layer-popup-fade-open.png"
readonly MID="$UMBRIEL_RUNTIME_DIR/layer-popup-fade-mid.png"
readonly DONE="$UMBRIEL_RUNTIME_DIR/layer-popup-fade-done.png"
readonly BAR_LOG="$UMBRIEL_RUNTIME_DIR/bar.log"
readonly LEFT_BUTTON=272

cat >> "$UMBRIEL_CONFIG" <<'EOF'

[colors]
backdrop = "#000000FF"

[animation.layers]
enabled = true
duration_ms = 1000
curve = "linear"
EOF
"$UMBRIEL" msg config-reload > /dev/null

"$UMBRIEL_LAYER_CLIENT" HEADLESS-1 40 popup-on-click popup-color=0xFF00FF00 destroy-on-done > "$BAR_LOG" 2>&1 &
await_events "$BAR_LOG" ready 1 "the bar"
"$UMBRIEL" settle

"$UMBRIEL_POINTER_CLIENT" 1280 720 move 640 20 click "$LEFT_BUTTON" > /dev/null
await_events "$BAR_LOG" popup-mapped 1 "the menu"
"$UMBRIEL" settle
grim "$OPEN"
read -r x y w h < <("$UMBRIEL_PIXEL_PROBE" "$OPEN" bbox 'g > 0.9 && r < 0.1 && b < 0.1')
if ((w < 40 || h < 40)); then
  echo "the menu never showed: green bbox $x $y $w $h"
  exit 1
fi
# The menu hangs from the bar's corner; sample its lower part, over the black backdrop and clear of its edges.
readonly REGION="20x20+$((x + w / 2 - 10))+$((y + h - 30))"

# Click the empty desktop: the grab ends, the client destroys its menu, and the fade runs on a frozen clock.
"$UMBRIEL" clock-freeze
"$UMBRIEL_POINTER_CLIENT" 1280 720 move 640 500 click "$LEFT_BUTTON" > /dev/null
await_events "$BAR_LOG" popup-destroyed 1 "the menu"

# Linear 1000 ms fade sampled at 500 ms: green at about half strength over the black backdrop.
"$UMBRIEL" clock-advance 500
grim "$MID"
read -r r g b < <("$UMBRIEL_PIXEL_PROBE" "$MID" mean "$REGION")
if ((g < 90 || g > 165 || r > 10 || b > 10)); then
  echo "the menu was not half faded 500 ms after it closed: $r $g $b at $REGION"
  exit 1
fi

"$UMBRIEL" clock-advance 1000
grim "$DONE"
assert_region_rgb "$DONE" "$REGION" 0 0 0 "the menu after its fade"

echo "a layer's menu fades out with [animation.layers] after the compositor dismisses it"
