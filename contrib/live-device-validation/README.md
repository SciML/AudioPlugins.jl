# Native live device validation

Run the probe from the repository root with the registered host JLLs and a
trusted CLAP, LV2, or VST3 gain or pass-through plugin. Use a matching mono or
stereo layout. For LV2, pass its search path and plugin URI. For VST3, pass the
bundle path and class ID. The CLAP fixture `AudioPlugins.clap_test_bundle()`
provides `ap.gain` and requires a C compiler.

Select `alsa` or `pulse` on Linux, `coreaudio` on macOS, or `wasapi` on Windows.
Run Julia with one thread and use explicit device indices. For example, on
macOS with a stereo CLAP fixture and playback device 0:

```text
julia --project=. -e 'using Pkg; Pkg.instantiate()'
julia --threads=1 --project=. contrib/live-device-validation/probe.jl list coreaudio
julia --threads=1 --project=. contrib/live-device-validation/probe.jl play clap coreaudio "BUNDLE" ap.gain 2 0
```

Replace `BUNDLE` with the fixture path. Start with low output volume. Listen for
the short tone on the selected output. The report checks tagged, finite,
nonzero plugin output and records the negotiated period, buffering, and device
counters. Record the audible result separately.

For capture, connect an independent low-level signal source to the selected
input and use headphones or a separate output to prevent feedback. In this
example, both selected indices are 0:

```text
julia --threads=1 --project=. contrib/live-device-validation/probe.jl duplex clap coreaudio "BUNDLE" ap.gain 2 0 0
julia --threads=1 --project=. contrib/live-device-validation/probe.jl unplug clap coreaudio "BUNDLE" ap.gain 2 0 0
```

`duplex` checks for a nonzero tagged capture signal after plugin processing. The
probe stores counters and the peak magnitude in its TOML report. `unplug` checks
the signal first, then prompts for disconnection and waits up to 30 seconds for
the session to stop and report device loss. Use a removable device for this
step. Reconnect it, enumerate devices again, then repeat `duplex` with the new
indices to verify recovery.

Keep the TOML reports and record the plugin, device model, OS version, backend,
audible result, and whether reconnect recovered. Repeat on each target backend.
The explicit `null` backend is suitable for a hardware-free playback smoke
test. Its report sets `null_backend = true`, and the CLI requires a native
backend for capture and disconnect checks.
