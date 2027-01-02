#!/bin/bash
# none.sh <vrserver> <output.so>: a library for LD_PRELOAD with the answers of none.h, for Linux: nothing else for the rest
# of PulseAudio, D-Bus and SDL, and no other programs.
here="$(cd "$(dirname "$0")/.." && pwd)"; c="$(mktemp -d)/none.c"
{ echo '#include <errno.h>'; echo "#include \"$here/none.h\""; echo 'int fork(void) { errno = EAGAIN; return -1; }'
  for n in $(nm -D --undefined-only "$1" | awk '{print $NF}' | sed 's/@.*//' | grep -E '^(pa_|sd_|SDL_|XOpen)'); do
    f="$(grep -oE "\"$n\", \(void \*\)[a-z_]+" "$here/none.h" | sed 's/.*)//')"
    [ -n "$f" ] && echo "extern __typeof__($f) $n __attribute__((alias(\"$f\")));" || echo "long $n(void) { return 0; }"
  done; } > "$c"
gcc -O1 -fPIC -shared -o "$2" "$c"
