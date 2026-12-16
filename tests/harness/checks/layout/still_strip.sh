#!/usr/bin/env bash
# reveal_on_focus_move = false focuses a hidden column without moving the strip, and snap_to_columns = false lets a
# layout-scroll-drag or an overview pan rest where it stops with focus unchanged, and keeps that position when focus
# comes back to the workspace from a switch or the overview. The defaults reveal and snap.
# Three 640px columns on a 1280px output: with C focused, A rests entirely off screen at x = -640.
set -euo pipefail

readonly BTN_MIDDLE=274
BASELINE=$(< "$UMBRIEL_CONFIG")

write_config() {
  {
    printf '%s\n' "$BASELINE"
    printf '\n[animation]\nenabled = false\n'
    printf '\n[appearance]\nborder_width = 0\nouter_border_width = 0\n'
    printf '\n[layout]\ngap = 0\n'
    printf '\n[layout.scrolling]\ndefault_extent_fraction = 0.5\ncenter_focused = "never"\n'
    printf 'reveal_on_focus_move = %s\nsnap_to_columns = %s\n' "$1" "$1"
    printf '\n[keybinds]\n"Mod+MouseMiddle" = "layout-scroll-drag"\n'
  } > "$UMBRIEL_CONFIG"
  "$UMBRIEL" msg config-reload > /dev/null
}

field() {
  "$UMBRIEL" windows --json | jq -r --arg title "$1" ".[] | select(.title == \$title) | .$2"
}

focus_last() {
  "$UMBRIEL" msg window-focus "$(field still-c id)" > /dev/null
  "$UMBRIEL" settle
  [[ $(field still-a x) == -640 ]] || { echo "A was not off screen: x=$(field still-a x)"; exit 1; }
}

# Drag right by 200px toward the strip start, then hold still so the release carries no momentum.
drag_toward_start() {
  "$UMBRIEL_POINTER_CLIENT" 1280 720 move 600 360 mod logo press "$BTN_MIDDLE" move 650 360 move 800 360 pause 300 \
    release "$BTN_MIDDLE" mod none
  "$UMBRIEL" settle
}

write_config false
count=0
for title in a b c; do
  "$UMBRIEL_UNMAP_CLIENT" "still-$title" 600 600 > /dev/null 2>&1 &
  count=$((count + 1))
  for _ in $(seq 60); do
    [[ $("$UMBRIEL" windows --json | jq length) == "$count" ]] && break
    sleep 0.05
  done
done
[[ $("$UMBRIEL" windows --json | jq length) == 3 ]]

focus_last
"$UMBRIEL" msg window-focus-left > /dev/null
"$UMBRIEL" msg window-focus-left > /dev/null
"$UMBRIEL" settle
[[ $(field still-a focused) == true ]] || { echo 'focus actions did not reach A'; exit 1; }
[[ $(field still-a x) == -640 ]] || { echo "reveal_on_focus_move = false moved the strip: x=$(field still-a x)"; exit 1; }

focus_last
drag_toward_start
x=$(field still-a x)
((x > -640 && x < 0)) || { echo "snap_to_columns = false snapped the strip: A x=$x"; exit 1; }
[[ $(field still-c focused) == true ]] || { echo 'snap_to_columns = false moved focus'; exit 1; }

# C is focused and only partly on screen. Coming back to the workspace refocuses it without revealing it.
"$UMBRIEL" msg workspace-switch --index 2 > /dev/null
"$UMBRIEL" settle
"$UMBRIEL" msg workspace-switch --index 1 > /dev/null
"$UMBRIEL" settle
[[ $(field still-a x) == "$x" ]] || { echo "snap_to_columns = false: a workspace switch moved the strip: A x=$x -> $(field still-a x)"; exit 1; }

# A pan of the preview in the overview rests off the column boundaries (multiples of 640 here), and closing the
# overview keeps it there with C still focused.
"$UMBRIEL_POINTER_CLIENT" 1280 720 move 640 360
"$UMBRIEL" msg overview-open > /dev/null
"$UMBRIEL" settle
"$UMBRIEL_POINTER_CLIENT" 1280 720 axis horizontal -20 pause 300 axis-stop horizontal
"$UMBRIEL" settle
"$UMBRIEL" msg overview-close > /dev/null
"$UMBRIEL" settle
x=$(field still-a x)
((x % 640 != 0)) || { echo "snap_to_columns = false: the overview pan snapped the strip: A x=$x"; exit 1; }
[[ $(field still-c focused) == true ]] || { echo 'snap_to_columns = false: the overview pan moved focus'; exit 1; }

write_config true
focus_last
"$UMBRIEL" msg window-focus-left > /dev/null
"$UMBRIEL" msg window-focus-left > /dev/null
"$UMBRIEL" settle
[[ $(field still-a x) == 0 ]] || { echo "the default did not reveal the focused column: x=$(field still-a x)"; exit 1; }

focus_last
drag_toward_start
x=$(field still-a x)
((x == -640 || x == 0)) || { echo "the default did not snap the pan to a column: A x=$x"; exit 1; }
echo 'focus moves and pans leave the strip still only with the still-strip keys off'
