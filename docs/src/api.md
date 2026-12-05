# API

```@meta
CurrentModule = AudioPlugins
```

Every exported name is listed here or in [Instance API](instances.md). Names shown as `AudioPlugins.something` are not
exported: they are the format-extension interface and the node-side operators, documented
because writing a new format or driving the processing path needs them.

## The module

```@docs
AudioPlugins
```

## Hosting: the library

```@docs
clap_host_available
clap_lib_path
clap_src_path
build_clap_host!
clap_test_bundle
```

## Hosting: lifecycle and discovery

```@docs
clap_scan
clap_descriptors
clap_open!
ClapInstance
clap_close!
clap_is_open
clap_plugin_name
clap_plugin_index
clap_plugin_id
clap_plugin_bundle
clap_last_error
```

## Offline CLAP isolation

[`IsolatedClapInstance`](@ref), [`IsolatedClapError`](@ref),
[`clap_scan_isolated`](@ref), and [`clap_process!`](@ref) are documented
in [Isolated CLAP hosting](@ref).

[`build_clap_graph_isolation!`](@ref) is documented in
[Isolated CLAP in generated graphs](@ref).

## Offline LV2 isolation

[`IsolatedLv2Instance`](@ref), [`IsolatedLv2Error`](@ref), and
[`lv2_process!`](@ref) are documented in [Isolated LV2 hosting](@ref).

[`build_lv2_graph_isolation!`](@ref) is documented in
[Isolated LV2 in generated graphs](@ref).

## Offline VST3 isolation

[`IsolatedVst3Instance`](@ref), [`IsolatedVst3Error`](@ref), and
the functions [`vst3_scan_isolated`](@ref) and [`vst3_process!`](@ref) are
documented in [Isolated VST3 hosting](@ref).

[`build_vst3_graph_isolation!`](@ref) is documented in
[Isolated VST3 in generated graphs](@ref).

## Experimental native live hosting

```@docs
LiveSession
ClapLiveSession
DeviceStats
audio_devices
device_stats
LiveEvent
LiveStats
live_available
open_live
start!
stop!
poll!
try_write!
try_read!
live_stats
live_latency
```

## Hosting: the bundle registry

Which `.clap` modules are available, and what is in them. Nothing is registered until
something registers it — see [Plugin collections: the bundle registry](@ref).

```@docs
register_bundle!
unregister_bundle!
bundles
plugins
AudioPlugins.find_plugin
AudioPlugins.RegisteredBundle
```

## Hosting: configuration in force

```@docs
clap_block_size
clap_sample_rate
clap_latency
clap_compensating
clap_flush!
clap_n_process
clap_reset_counters!
```

## Hosting: parameters

```@docs
clap_params
clap_param_count
AudioPlugins.clap_param_value
```

## Hosting: audio in and out

```@docs
clap_fill!
clap_copy!
clap_out
clap_n_audio_in
clap_n_audio_out
```

## Node-side operators

One equation, one call. Each takes the token of the block it depends on, so nothing can be
scheduled before the block it reads. Not exported: a Julia caller reaches them as
`AudioPlugins.clp_process` and so on.

```@docs
AudioPlugins.clp_in_tone
AudioPlugins.clp_copy
AudioPlugins.clp_process
AudioPlugins.clp_set
AudioPlugins.clp_expect
AudioPlugins.clp_expect_id
AudioPlugins.clap_id_fingerprint
AudioPlugins.clp_in_sample
AudioPlugins.clp_out_sample
AudioPlugins.clp_out_rms
AudioPlugins.clp_out_peak
AudioPlugins.clp_out_valid
```

### Waveform codes

```@docs
CLAP_WAVE_SILENCE
CLAP_WAVE_SINE
CLAP_WAVE_SQUARE
CLAP_WAVE_RAMP
CLAP_WAVE_IMPULSE
```

## LV2 hosting: the library

```@docs
lv2_lib_path
lv2_src_path
lv2_default_path
lv2_test_bundle
lv2_midi_test_bundle
```

## LV2 hosting: lifecycle and discovery

```@docs
lv2_scan
lv2_open!
lv2_close!
lv2_is_open
lv2_plugin_name
lv2_plugin_uri
lv2_last_error
```

## LV2 hosting: configuration in force

```@docs
lv2_block_size
lv2_sample_rate
lv2_channels
lv2_latency
lv2_n_process
lv2_reset_counters!
```

## LV2 hosting: parameters

An LV2 parameter is a control input port, so its `id` is a port index rather
than a format-assigned id, and its value is in the port's own plain units.

```@docs
lv2_params
lv2_param_count
lv2_param_value
lv2_port_value
```

## LV2 hosting: atom ports and MIDI

An `atom:AtomPort` is connected to one `atom:Sequence` buffer each, sized from
the port's declared `rsz:minimumSize`. MIDI events reach an input sequence
through `lv2_midi!`; an output sequence's contents are not decoded, only kept
valid for the plugin to write.

```@docs
lv2_atom_ports
lv2_midi!
```

## LV2 hosting: audio in and out

```@docs
lv2_fill!
lv2_out
```

## LV2 node-side operators

The LV2 half of the node-side surface, shaped exactly like the CLAP one above.

```@docs
AudioPlugins.lv2_in_tone
AudioPlugins.lv2_process
AudioPlugins.lv2_in_sample
AudioPlugins.lv2_in_midi
AudioPlugins.lv2_out_sample
AudioPlugins.lv2_out_rms
AudioPlugins.lv2_out_peak
AudioPlugins.lv2_out_valid
```

### LV2 waveform codes

```@docs
LV2_WAVE_SILENCE
LV2_WAVE_SINE
LV2_WAVE_SQUARE
LV2_WAVE_RAMP
LV2_WAVE_IMPULSE
```

## VST3 hosting: the library

```@docs
vst3_lib_path
vst3_src_path
vst3_test_bundle
```

## VST3 hosting: lifecycle and discovery

A VST3 class is named by a 32-hex-character class id, which is what
[`vst3_scan`](@ref) lists and [`vst3_open!`](@ref) takes.

```@docs
vst3_scan
vst3_open!
vst3_close!
vst3_is_open
vst3_plugin_name
vst3_plugin_id
vst3_last_error
```

## VST3 hosting: configuration in force

```@docs
vst3_block_size
vst3_sample_rate
vst3_channels
vst3_latency
vst3_n_process
vst3_reset_counters!
```

## VST3 hosting: parameters

VST3 parameter values crossing the processing boundary are **normalised to
`0..1`**; the controller's plain range is reported for information and the two
conversions below move between the two.

```@docs
vst3_params
vst3_param_count
vst3_param_value
vst3_param_plain
vst3_param_normalized
```

## VST3 hosting: audio in and out

```@docs
vst3_fill!
vst3_out
```

## VST3 node-side operators

The VST3 half of the node-side surface, shaped exactly like the CLAP one above.

```@docs
AudioPlugins.vst3_in_tone
AudioPlugins.vst3_process
AudioPlugins.vst3_in_sample
AudioPlugins.vst3_out_sample
AudioPlugins.vst3_out_rms
AudioPlugins.vst3_out_peak
AudioPlugins.vst3_out_valid
```

### VST3 waveform codes

```@docs
VST3_WAVE_SILENCE
VST3_WAVE_SINE
VST3_WAVE_SQUARE
VST3_WAVE_RAMP
VST3_WAVE_IMPULSE
```

## Authoring: the descriptor

```@docs
PluginSpec
read_plugin_spec
PluginParam
StepInput
```

## Authoring: step sources

```@docs
StepSource
CStep
JuliaStep
```

## Authoring: building

```@docs
export_plugin
```

## Authoring: formats

```@docs
PluginFormat
CLAP
LV2
VST3
register_plugin_format!
plugin_format
```

The methods a [`PluginFormat`](@ref) implements, with CLAP's as the worked example:

```@docs
AudioPlugins.format_name
AudioPlugins.bundle_extension
AudioPlugins.emit_wrapper
AudioPlugins.place_library
AudioPlugins.runtime_layout
```

## Authoring: helpers

```@docs
AudioPlugins.pkgconfig_flags
AudioPlugins.julia_step_header
```

## Independent LV2 and VST3 instances

See the [independent instance API](instances.md) for constructors and scalar operators.
