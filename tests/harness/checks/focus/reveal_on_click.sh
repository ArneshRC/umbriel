#!/usr/bin/env bash
# reveal_on_click = false focuses a partly visible column on click without moving the strip; the default reveals it.
# Two 960px columns on a 1280px output: focusing the second leaves the first showing only its right 320px.
set -euo pipefail

readonly BTN_LEFT=272
BASELINE=$(< "$UMBRIEL_CONFIG")

write_config() {
  {
    printf '%s\n' "$BASELINE"
    printf '\n[animation]\nenabled = false\n'
    printf '\n[appearance]\nborder_width = 0\nouter_border_width = 0\n'
    printf '\n[layout]\ngap = 0\n'
    printf '\n[layout.scrolling]\ndefault_extent_fraction = 0.75\ncenter_focused = "never"\n'
    printf 'reveal_on_click = %s\n' "$1"
  } > "$UMBRIEL_CONFIG"
  "$UMBRIEL" msg config-reload > /dev/null
}

field() {
  "$UMBRIEL" windows --json | jq -r --arg title "$1" ".[] | select(.title == \$title) | .$2"
}

focus_second_then_click_first() {
  "$UMBRIEL" msg window-focus "$(field reveal-click-2 id)" > /dev/null
  "$UMBRIEL" settle
  [[ $(field reveal-click-1 x) == -640 ]] || { echo "first column was not partly hidden: x=$(field reveal-click-1 x)"; exit 1; }
  "$UMBRIEL_POINTER_CLIENT" 1280 720 move 100 360 click "$BTN_LEFT"
  "$UMBRIEL" settle
  [[ $(field reveal-click-1 focused) == true ]] || { echo 'the click did not focus the first column'; exit 1; }
}

write_config false
for index in 1 2; do
  "$UMBRIEL_UNMAP_CLIENT" "reveal-click-$index" 1200 700 > /dev/null 2>&1 &
  for _ in $(seq 60); do
    [[ $("$UMBRIEL" windows --json | jq length) == "$index" ]] && break
    sleep 0.05
  done
done
[[ $("$UMBRIEL" windows --json | jq length) == 2 ]]

focus_second_then_click_first
[[ $(field reveal-click-1 x) == -640 ]] || { echo "reveal_on_click = false moved the strip: x=$(field reveal-click-1 x)"; exit 1; }
# Keyboard focus still reveals.
"$UMBRIEL" msg window-focus-right > /dev/null
"$UMBRIEL" msg window-focus-left > /dev/null
"$UMBRIEL" settle
[[ $(field reveal-click-1 x) == 0 ]] || { echo "keyboard focus did not reveal the column: x=$(field reveal-click-1 x)"; exit 1; }

write_config true
focus_second_then_click_first
[[ $(field reveal-click-1 x) == 0 ]] || { echo "the default did not reveal the clicked column: x=$(field reveal-click-1 x)"; exit 1; }
echo 'a click reveals a partly visible column only with reveal_on_click'
