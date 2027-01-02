#!/bin/bash
set -eu
res="$(cd "$(dirname "$0")" && pwd)"
py="$res/python/bin/python3"
[ -x "$py" ] || py=/usr/bin/python3
exec "$py" -u "$res/vrchat.py" "$@"
