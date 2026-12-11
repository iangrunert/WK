#!/bin/sh
# Regenerates wtf/simde/arm/neon.h from SIMDe (https://github.com/simd-everywhere/simde).
#
# neon.h is an amalgamation of only the NEON operations WebKit uses, rather than all of
# simde/arm/neon.h. Off ARM64 Darwin every translation unit that includes wtf/text/StringCommon.h
# parses it, and the full emulation layer is about 5.3 MB of headers.
#
# If a build that is not ARM64 Darwin fails with "use of undeclared identifier 'simde_v...'",
# add the operation's header name (simde/arm/neon/<name>.h) to OPERATIONS and rerun:
#
#   Source/WTF/wtf/simde/regenerate-neon.sh /path/to/simde-checkout
#
# The checkout must be at SIMDE_COMMIT so that the result matches the rest of the vendored copy.

set -e

SIMDE_COMMIT=b8e468a68a879f51c694791e17a4bff175d7cd5e

OPERATIONS="add addlv and bic bsl ceq cge cgt cle clt combine cvt dup_n eor get_high get_lane
get_low ld1 ld1q_x2 ld2 ld4 maxv min minv movl movl_high movn mvn orn orr padd qadd qmovn qsub
qtbl reinterpret shl_n shr_n shrn_n st1 st2 st4 sub tst"

SIMDE="$1"
if [ -z "$SIMDE" ] || [ ! -f "$SIMDE/amalgamate.py" ]; then
    echo "usage: $0 <simde checkout at $SIMDE_COMMIT>" >&2
    exit 1
fi
if [ "$(git -C "$SIMDE" rev-parse HEAD)" != "$SIMDE_COMMIT" ]; then
    echo "$SIMDE is not at $SIMDE_COMMIT" >&2
    exit 1
fi

OUT="$(cd "$(dirname "$0")" && pwd)/arm/neon.h"
TOP="$SIMDE/simde/arm/neon-webkit.h"
trap 'rm -f "$TOP"' EXIT

{
    echo '#if !defined(SIMDE_ARM_NEON_H)'
    echo '#define SIMDE_ARM_NEON_H'
    echo '#include "neon/types.h"'
    for operation in $OPERATIONS; do
        echo "#include \"neon/$operation.h\""
    done
    echo '#endif /* SIMDE_ARM_NEON_H */'
} > "$TOP"

{
    # On ARM64 Darwin, wtf/simde/simde.h uses <arm_neon.h> instead.
    echo '#if defined(__APPLE__) && defined(__aarch64__)'
    echo '#define SIMDE_ARM_NEON_H'
    echo '#endif'
    echo
    (cd "$SIMDE" && python3 amalgamate.py simde/arm/neon-webkit.h)
} > "$OUT"
