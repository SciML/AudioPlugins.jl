#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/../.."
build=$(mktemp -d "${TMPDIR:?Set TMPDIR to a writable scratch directory}/clap-isolation.XXXXXXXX")
trap 'rm -rf -- "$build"' EXIT
cc="${CC:-cc}"
flags=(-std=gnu11 -O2 -Wall -Wextra -Werror)
source_dir=contrib/clap-isolation
watchdog=(timeout --verbose --signal=KILL 30s)

"$cc" "${flags[@]}" -fPIC -shared -o "$build/clean.clap" test/plugins/ap_test_plugins.c
"$cc" "${flags[@]}" -fPIC -shared -o "$build/fault.clap" "$source_dir/fault_fixture.c"
"$cc" "${flags[@]}" -o "$build/worker" -DCLAP_ISOLATED_WORKER csrc/clap_isolation_worker.c csrc/clap_host.c -ldl -lm
"$cc" "${flags[@]}" -o "$build/probe" "$source_dir/probe.c" csrc/clap_isolation_client.c csrc/clap_host.c -ldl -lm
"$cc" "${flags[@]}" -o "$build/lifecycle" "$source_dir/lifecycle_probe.c" csrc/clap_isolation_client.c \
    -Wl,--wrap=syscall,--wrap=kill,--wrap=waitpid

for fault in discovery initialization processing; do
    status=0
    AP_CLAP_TEST_FAULT="$fault" "${watchdog[@]}" "$build/probe" --in-process "$build/fault.clap" || status=$?
    echo "in-process $fault exited $status"
    test "$status" -eq 86
done

"${watchdog[@]}" "$build/probe" "$build/worker" "$build/clean.clap" "$build/fault.clap" | tee "$build/worker.log"
grep -Fxq "fixture wrote to stdout during processing" "$build/worker.log"
grep -Fxq "fixture reached hang callback" "$build/worker.log"
"${watchdog[@]}" "$build/lifecycle" "$build/worker" "$build/fault.clap"
echo "CLAP isolation probe passed"
