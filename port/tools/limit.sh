#!/usr/bin/env bash
# Run a command on a few CPUs at low priority, so builds and test runs never get in the way of
# whatever else the PC is doing.   RAW2_AFFINITY=F000 (default, builds) / FF00
MASK="${RAW2_AFFINITY:-F000}"
WINPID="$(cat /proc/$$/winpid)"
powershell -NoProfile -Command "\$p=Get-Process -Id $WINPID; \$p.ProcessorAffinity=0x$MASK; \$p.PriorityClass='BelowNormal'" || echo "limit.sh: could not set CPU limits (RAW2_AFFINITY=$MASK), going on without"
exec "$@"
