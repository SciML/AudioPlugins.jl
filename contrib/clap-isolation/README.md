# CLAP process isolation prototype

Run from the repository root on Linux x86_64 with a C compiler, GNU
coreutils `timeout`, and a kernel that supports `memfd_create` and pidfds.
Point `TMPDIR` at a writable scratch directory and run the probe.

```sh
contrib/clap-isolation/test.sh
```

The script compiles the shipped native host, worker and client, the test
fixture and its fault-injecting variant, and the probe executable. It removes its build directory
on exit. Each probe invocation has a watchdog that sends SIGKILL to the
probe's process group at 30 seconds.

The probe checks that discovery, instance initialization, and processing exits
terminate an in-process caller with status 86. With a fresh executable worker,
the same faults return the worker's status to the parent. The probe also
checks that a processing hang hits a 300 ms deadline, that the parent reaps
the child and releases its IPC on each path, and that a new worker returns
the exact samples for two stereo gain blocks after each failure. A plugin
writes to stdout during a successful block to exercise the separate control
channel.

Each worker hosts one plugin through the existing native host API. A
Unix-domain socket carries fixed-size scan, open, process, and close commands
and replies. An anonymous shared mapping carries interleaved audio. The
client serializes commands and owns the child's lifecycle. Each command
uses a monotonic deadline. On timeout the client sends SIGKILL and reaps
the worker. Reaping assumes the kernel can terminate the process.

The package's Julia API uses the same transport for offline crash containment. Plugins run with the
caller's privileges. A worker failure discards its plugin state and any
in-flight output. The probe manages the direct worker process. Normal
AudioPlugins hosting uses its in-process API.

The `CLAPIsolation` Julia test group exercises the public API with these fixtures.
The native probe also injects pidfd and wait-status failures at the client boundary.
