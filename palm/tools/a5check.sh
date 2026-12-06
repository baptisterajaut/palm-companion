#!/bin/sh
# Fails if code that runs from system callbacks reaches globals through A5 (see src/engine.h): prc-tools emits
# one END16 relocation (offset from A5, the end of the globals) in .text for each such access.
# Usage: a5check.sh object...
status=0
for o in "$@"; do
	m68k-palmos-objdump -r "$o" | awk -v obj="$o" '
		/RELOCATION RECORDS FOR \[\.text\]/ { text = 1; next }
		/RELOCATION RECORDS FOR/ { text = 0 }
		text && $2 == "END16" { print obj ": global access at .text+0x" $1 " (" $3 ")"; bad = 1 }
		END { exit bad }' || status=1
done
[ $status = 0 ] || echo "a5check: engine code must not use globals or tables of pointers (src/engine.h)" >&2
exit $status
