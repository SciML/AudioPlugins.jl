# Hosting an LV2 plugin, mirroring clap_io.jl call for call so that someone
# swapping formats does not have to relearn the API. The implementation is
# csrc/lv2_host.c, built on lilv and shipped prebuilt by LV2Host_jll; the
# operators below are one-line `ccall`s into it.
#
# Discovery is lilv's: the host loads every bundle under an LV2 search path,
# enumerates plugins by URI, and reads each plugin's port layout from its
# Turtle manifest, so a caller names a plugin by URI and never sees a port
# index unless it wants one. Parameters are the control input ports,
# identified by port index -- a small non-negative integer, hence a double
# that a model can use as a parameter id with nothing to keep in sync.
#
# Strings (search paths, URIs) are driver-side only, as in clap_io.jl.

export lv2_lib_path, lv2_src_path, lv2_default_path,
    lv2_scan, lv2_open!, lv2_close!,
    lv2_is_open, lv2_last_error, lv2_plugin_name, lv2_plugin_uri,
    lv2_params, lv2_param_count, lv2_param_value, lv2_port_value, lv2_latency,
    lv2_atom_ports, lv2_midi!,
    lv2_block_size, lv2_sample_rate, lv2_channels, lv2_n_process, lv2_reset_counters!,
    lv2_fill!, lv2_out, lv2_test_bundle, lv2_midi_test_bundle,
    LV2_WAVE_SILENCE, LV2_WAVE_SINE, LV2_WAVE_SQUARE, LV2_WAVE_RAMP, LV2_WAVE_IMPULSE

using LV2Host_jll: LV2Host_jll, liblv2_host
using lv2_jll: lv2_jll

const LV2_LIB = liblv2_host
const LV2_SRC = normpath(joinpath(@__DIR__, "..", "csrc", "lv2_host.c"))

"""
    lv2_lib_path() -> String

Absolute path of the prebuilt LV2 host library (from `LV2Host_jll`), for a
driver that links the host into a standalone program. Julia callers never
need it. To run against a locally modified `csrc/lv2_host.c`, build it against
lilv and set the `liblv2_host_path` preference on `LV2Host_jll` (see
[`clap_lib_path`](@ref) for the recipe).
"""
lv2_lib_path() = LV2Host_jll.liblv2_host_path::String

"Path of `csrc/lv2_host.c`, which ships with the package for a C program to link."
lv2_src_path() = LV2_SRC

"""
    LV2_WAVE_SILENCE

Waveform code for `lv2_in_tone`: a constant zero signal.
"""
const LV2_WAVE_SILENCE = 0

"""
    LV2_WAVE_SINE

Waveform code for `lv2_in_tone`: a sine at the requested frequency and amplitude.
"""
const LV2_WAVE_SINE = 1

"""
    LV2_WAVE_SQUARE

Waveform code for `lv2_in_tone`: a square wave alternating between `+amplitude`
and `-amplitude`.
"""
const LV2_WAVE_SQUARE = 2

"""
    LV2_WAVE_RAMP

Waveform code for `lv2_in_tone`: a sawtooth rising from `-amplitude` to
`+amplitude` once per period.
"""
const LV2_WAVE_RAMP = 3

"""
    LV2_WAVE_IMPULSE

Waveform code for `lv2_in_tone`: a single non-zero sample per period, zero
elsewhere.
"""
const LV2_WAVE_IMPULSE = 4

# lilv joins search-path entries with ':' on POSIX and ';' on Windows.
const LV2_PATH_SEP = Sys.iswindows() ? ";" : ":"

"""
    lv2_default_path(dirs...) -> String

An LV2 search path made of `dirs` followed by the LV2 specification bundles
that ship with `lv2_jll`, joined with the platform's separator. The
specification bundles are what let lilv classify ports and plugins (they
define `lv2:AudioPort`, `lv2:latency` and the rest), so every search path
this package builds ends with them; a bare user directory works for
discovery but leaves lilv without the vocabulary to describe what it found.
Pass the result to [`lv2_scan`](@ref) or [`lv2_open!`](@ref).
"""
function lv2_default_path(dirs::AbstractString...)
    spec = dirname(dirname(lv2_jll.lv2_core_manifest))   # .../lib/lv2
    return join([dirs..., spec], LV2_PATH_SEP)
end

function _lv2_build_bundle(
        cfile, ttlfile, bname, plugins, scratch, extra_flags; force
    )
    plugdir = normpath(joinpath(@__DIR__, "..", "test", "plugins"))
    src = joinpath(plugdir, cfile)
    ttl = joinpath(plugdir, ttlfile)
    root = @get_scratch!(scratch)
    bundle = joinpath(root, bname)
    base = splitext(bname)[1]
    dlext = Sys.iswindows() ? "dll" : Sys.isapple() ? "dylib" : "so"
    bin = joinpath(bundle, "$base.$dlext")
    stale(f) = !isfile(f) || stat(src).mtime > stat(f).mtime || stat(ttl).mtime > stat(f).mtime
    if force || stale(bin)
        cc = _c_compiler()
        cc === nothing && error(
            "building the LV2 test plugins needs a C compiler on PATH " *
                "(tried cc, gcc, clang). Hosting itself does not: the host library " *
                "comes prebuilt from LV2Host_jll."
        )
        mkpath(bundle)
        run(`$cc $(_c_arch_flags()) -O2 -fPIC -shared -Wall -Wextra $extra_flags -o $bin $src`)
        cp(ttl, joinpath(bundle, "$base.ttl"); force = true)
        # The manifest names the binary, so it carries the platform's extension.
        open(joinpath(bundle, "manifest.ttl"), "w") do io
            println(io, "@prefix lv2:  <http://lv2plug.in/ns/lv2core#> .")
            println(io, "@prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .")
            for p in plugins
                println(
                    io, "<urn:audioplugins:test:$p> a lv2:Plugin ; ",
                    "lv2:binary <$base.$dlext> ; rdfs:seeAlso <$base.ttl> ."
                )
            end
        end
    end
    return root
end

"""
    lv2_test_bundle(; force = false) -> String

Build the LV2 bundle of test plugins that ships with this package
(`test/plugins/ap_test_lv2.c` + `ap_test_lv2.ttl`: `urn:audioplugins:test:gain`,
`:onepole`, `:lookahead`, `:merge`, `:sidegain`) into a per-package scratch
space and return the directory that *contains* the bundle, ready to be passed
as a search path. Needs a C compiler, like [`clap_test_bundle`](@ref), and
only for tests.
"""
lv2_test_bundle(; force::Bool = false) = _lv2_build_bundle(
    "ap_test_lv2.c", "ap_test_lv2.ttl", "ap_test.lv2",
    ("gain", "onepole", "lookahead", "merge", "sidegain"),
    "test_plugins_lv2-$(Sys.ARCH)", ``; force = force
)

"""
    lv2_midi_test_bundle(; force = false) -> String

Build the MIDI LV2 test bundle `ap_midi.lv2` (`test/plugins/ap_test_midi_lv2.c`
+ `ap_test_midi_lv2.ttl`: `urn:audioplugins:test:notegain`, a note-gated gain
whose atom input port is required) into a per-package scratch space and return
the directory that *contains* the bundle, like [`lv2_test_bundle`](@ref). The
fixture the [`lv2_midi!`](@ref) tests are written against.
"""
lv2_midi_test_bundle(; force::Bool = false) = _lv2_build_bundle(
    "ap_test_midi_lv2.c", "ap_test_midi_lv2.ttl", "ap_midi.lv2",
    ("notegain",), "test_plugins_lv2_midi-$(Sys.ARCH)",
    `-I $(normpath(joinpath(@__DIR__, "..", "csrc", "vendor")))`; force = force
)

# ---------------------------------------------------------------------------
# Driver-side lifecycle and discovery. Strings live here and nowhere else.
# ---------------------------------------------------------------------------

"""
    lv2_scan(lv2_path) -> Vector{@NamedTuple{uri::String, name::String}}

Load every bundle under `lv2_path` (directories joined by the platform's
separator; see [`lv2_default_path`](@ref)) and enumerate the plugins, without
instantiating anything. Pass `""` for lilv's default search path (`LV2_PATH`,
or the platform's standard directories). Throws with the host's own message
when nothing is found.
"""
function lv2_scan(lv2_path::AbstractString)
    n = ccall((:lv2_host_scan, LV2_LIB), Clong, (Cstring,), lv2_path)
    n < 0 && error("lv2_scan($(repr(lv2_path))) failed: $(lv2_last_error())")
    return [
        (
            uri = unsafe_string(ccall((:lv2_host_scan_uri, LV2_LIB), Cstring, (Clong,), i)),
            name = unsafe_string(ccall((:lv2_host_scan_name, LV2_LIB), Cstring, (Clong,), i)),
        )
            for i in 0:(n - 1)
    ]
end

"""
    lv2_open!(lv2_path; uri = "", sample_rate = 48000, block_size = 512, channels = 1)

Instantiate and activate the plugin `uri` found under `lv2_path` at a **fixed**
block size. `channels` is the number of host audio channels, and no host
channel is silently dropped: a plugin with fewer **main** audio inputs than
`channels` is refused rather than leave a host channel feeding nothing. The
k-th main input gets host channel `min(k, channels-1)` (a mono host feeds
every main input of a stereo plugin); the k-th main output writes host
channel k, extras are discarded, and fewer main outputs than `channels` has
the last output repeated on the remaining channels. Ports marked
`lv2:isSideChain` or outside a declared `pg:mainInput`/`pg:mainOutput` group
are non-main: sidechain inputs read silence and sidechain outputs are
discarded, and neither counts toward the rule. Fails loudly for a plugin
that requires a host feature or a port class this host does not provide.
"""
function lv2_open!(
        lv2_path::AbstractString; uri::AbstractString = "",
        sample_rate::Real = 48000, block_size::Integer = 512,
        channels::Integer = 1
    )
    r = ccall(
        (:lv2_host_open, LV2_LIB), Cint,
        (Cstring, Cstring, Cdouble, Cdouble, Cdouble),
        lv2_path, uri, sample_rate, block_size, channels
    )
    r == 0 || error("lv2_open!($(repr(uri))) failed: $(lv2_last_error())")
    return nothing
end

"""
    lv2_close!()
    lv2_close!(instance::IsolatedLv2Instance)

Deactivate, free and unload the default host or the selected isolated
instance. Safe when the host or instance is closed.
"""
function lv2_close!()
    ccall((:lv2_host_close, LV2_LIB), Cvoid, ())
    return nothing
end

"""
    lv2_last_error() -> String

Why the last host call failed. Every failing entry point here reports through
this one string, because the C ABI the host presents returns only scalars.
"""
lv2_last_error() = unsafe_string(ccall((:lv2_host_last_error, LV2_LIB), Cstring, ()))

"""
    lv2_plugin_name() -> String

Name the open plugin gives itself in its manifest, or an empty string when
nothing is open.
"""
lv2_plugin_name() = unsafe_string(ccall((:lv2_host_plugin_name, LV2_LIB), Cstring, ()))

"""
    lv2_plugin_uri() -> String

URI of the open plugin — its identity in LV2, and what [`lv2_open!`](@ref) was
given — or an empty string when nothing is open.
"""
lv2_plugin_uri() = unsafe_string(ccall((:lv2_host_plugin_uri, LV2_LIB), Cstring, ()))

"""
    lv2_is_open() -> Bool
    lv2_is_open(instance::IsolatedLv2Instance) -> Bool

Whether a plugin is currently open. A failed [`lv2_open!`](@ref) leaves this
`false`. An isolated instance reports `true` until it closes or a command
reports a failure.
"""
lv2_is_open() = ccall((:lv2_host_is_open, LV2_LIB), Cdouble, ()) > 0.5

"""
    lv2_block_size() -> Int

Block size the open plugin was instantiated with, in frames. Fixed at
[`lv2_open!`](@ref) and unchanged until the next open.
"""
lv2_block_size() = Int(ccall((:lv2_host_block_size, LV2_LIB), Cdouble, ()))

"""
    lv2_sample_rate() -> Float64

Sample rate the open plugin was instantiated with, in Hz.
"""
lv2_sample_rate() = ccall((:lv2_host_sample_rate, LV2_LIB), Cdouble, ())

"""
    lv2_channels() -> Int

Number of host audio channels the open plugin was connected for; the `channels`
[`lv2_open!`](@ref) was called with.
"""
lv2_channels() = Int(ccall((:lv2_host_channels, LV2_LIB), Cdouble, ()))

"""
    lv2_n_process() -> Int

How many `run()` calls the host has made since the last
[`lv2_reset_counters!`](@ref). One block in must be exactly one call, so this is
what proves the host is not re-running or coalescing blocks.
"""
lv2_n_process() = ccall((:lv2_host_n_process, LV2_LIB), Clong, ())

"""
    lv2_param_count() -> Int

Number of control input ports the open plugin exposes; the length of
[`lv2_params`](@ref).
"""
lv2_param_count() = ccall((:lv2_host_n_params, LV2_LIB), Clong, ())

lv2_n_audio_in() = Int(ccall((:lv2_host_n_audio_in, LV2_LIB), Cdouble, ()))
lv2_n_audio_out() = Int(ccall((:lv2_host_n_audio_out, LV2_LIB), Cdouble, ()))

"""
    lv2_latency() -> Float64

Latency the plugin reports on its designated `lv2:latency` port, in samples
(0 when it has none). A plugin writes that port from `run()`, so the value
is authoritative after the first block. **Not compensated**: the opt-in
Julia-side compensation [`clap_open!`](@ref) offers has no LV2 counterpart,
so a caller that cares must align the stream itself.
"""
lv2_latency() = ccall((:lv2_host_latency, LV2_LIB), Cdouble, ())

"""
    lv2_reset_counters!()

Zero the host's call counters, so a following [`lv2_n_process`](@ref) counts
only what happens after this point.
"""
function lv2_reset_counters!()
    ccall((:lv2_host_reset_counters, LV2_LIB), Cvoid, ())
    return nothing
end

"""
    lv2_params() -> Vector{@NamedTuple{id, name, symbol, min, max, default}}

The open plugin's control input ports, read from its manifest through lilv.
`id` is the port index, which is what `lv2_process` takes. `min`/`max`/
`default` are `NaN` when the manifest does not give them.
"""
function lv2_params()
    n = lv2_param_count()
    return [
        (
            id = ccall((:lv2_host_param_id, LV2_LIB), Cdouble, (Clong,), i),
            name = unsafe_string(ccall((:lv2_host_param_name, LV2_LIB), Cstring, (Clong,), i)),
            symbol = unsafe_string(ccall((:lv2_host_param_symbol, LV2_LIB), Cstring, (Clong,), i)),
            min = ccall((:lv2_host_param_min, LV2_LIB), Cdouble, (Clong,), i),
            max = ccall((:lv2_host_param_max, LV2_LIB), Cdouble, (Clong,), i),
            default = ccall((:lv2_host_param_default, LV2_LIB), Cdouble, (Clong,), i),
        )
            for i in 0:(n - 1)
    ]
end

"The value connected to control input port `port_index`, or `NaN` if it is not one."
lv2_param_value(port_index::Real) =
    ccall((:lv2_host_param_value, LV2_LIB), Cdouble, (Cdouble,), port_index)

"""
    lv2_port_value(port_index::Real) -> Float64

The value connected to control port `port_index`, input **or** output, after
the last block — so it also reads the values a plugin publishes back to the
host, which [`lv2_param_value`](@ref) (control inputs only) cannot. `NaN` for
a port that is not a control port.
"""
lv2_port_value(port_index::Real) =
    ccall((:lv2_host_port_value, LV2_LIB), Cdouble, (Cdouble,), port_index)

"""
    lv2_atom_ports() -> Vector{@NamedTuple{index::Int, input::Bool, midi::Bool, size::Int}}

The open plugin's atom ports. `index` is the LV2 port index, `input`/`midi`
say whether it is an input port and whether it declares `atom:supports`
`midi:MidiEvent` — the only ports [`lv2_midi!`](@ref) will write — and `size`
is the buffer capacity in bytes: the declared `rsz:minimumSize`, or the
host's floor when undeclared. Empty when the plugin has no atom ports.
"""
function lv2_atom_ports()
    n = Int(ccall((:lv2_host_n_atom_ports, LV2_LIB), Cdouble, ()))
    return [
        (
            index = Int(ccall((:lv2_host_atom_port_index, LV2_LIB), Cdouble, (Cdouble,), i)),
            input = ccall((:lv2_host_atom_port_is_input, LV2_LIB), Cdouble, (Cdouble,), i) == 1.0,
            midi = ccall((:lv2_host_atom_port_midi, LV2_LIB), Cdouble, (Cdouble,), i) == 1.0,
            size = Int(ccall((:lv2_host_atom_port_size, LV2_LIB), Cdouble, (Cdouble,), i)),
        )
            for i in 0:(n - 1)
    ]
end

"""
    lv2_midi!(token, port, frame, bytes...) -> token

Queue a MIDI event on atom input `port` at sample `frame` of the block `token`
names — the token [`lv2_fill!`](@ref) (or `AudioPlugins.lv2_in_tone`) returned.
Returns `token` so queued events chain into `AudioPlugins.lv2_process` the way
`AudioPlugins.clp_set` chains into `clp_process`. `bytes` are the 1–3 message
bytes: `b0` a status byte `0x80..0xFF`, the rest data bytes `0x00..0x7F`, e.g.
`lv2_midi!(t, 0, 16, 0x90, 60, 100)` is a note-on at frame 16. The message
must be complete for its status — a note-on is three bytes, a program change
two, a clock one — and variable-length sysex is refused. Events must be
queued in non-decreasing frame order. Throws the host's own message on a
refused event — which also poisons the block: the `lv2_process` that follows
refuses rather than run without it.
"""
function lv2_midi!(
        token::Real, port::Integer, frame::Integer, b0::Integer,
        b1::Integer = -1, b2::Integer = -1
    )
    r = ccall(
        (:lv2_in_midi, LV2_LIB), Cdouble,
        (Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble),
        token, port, frame, b0, b1, b2
    )
    isnan(r) && error("lv2_midi!: $(lv2_last_error())")
    return r
end

"""
    lv2_fill!(samples; channels = 1) -> token

Fill the input block from `samples` (interleaved when `channels > 1`) and
return its token.
"""
function lv2_fill!(samples::AbstractVector{<:Real}; channels::Integer = 1)
    v = Vector{Cdouble}(samples)
    return ccall(
        (:lv2_in_fill, LV2_LIB), Cdouble, (Ptr{Cdouble}, Clong, Clong),
        v, length(v) ÷ channels, channels
    )
end

"""
    lv2_out(token; channel = 0) -> Vector{Float64}

The output block named by `token`; empty when the token is stale.
"""
function lv2_out(token::Real; channel::Integer = 0)
    n = ccall((:lv2_out_count, LV2_LIB), Cdouble, (Cdouble,), token)
    isnan(n) && return Float64[]
    return [
        ccall(
            (:lv2_out_sample, LV2_LIB), Cdouble, (Cdouble, Cdouble, Cdouble),
            token, i, channel
        ) for i in 0:(Int(n) - 1)
    ]
end

# ---------------------------------------------------------------------------
# Node-side operators. One equation, one call; same shapes as the CLAP ones.
# ---------------------------------------------------------------------------

"""
    AudioPlugins.lv2_in_tone(t, waveform, freq, amp) -> token

The LV2 counterpart of [`AudioPlugins.clp_in_tone`](@ref): same arguments, same
return, over the open LV2 plugin. `waveform` is an `LV2_WAVE_*` code.
"""
lv2_in_tone(t, waveform, freq, amp) =
    ccall(
    (:lv2_in_tone, LV2_LIB), Cdouble, (Cdouble, Cdouble, Cdouble, Cdouble),
    t, waveform, freq, amp
)

"""
    AudioPlugins.lv2_process(dep, id0, v0, id1, v1, id2, v2, id3, v3) -> token

The LV2 counterpart of [`AudioPlugins.clp_process`](@ref). The `id`s are control
input **port indices** (see [`lv2_params`](@ref)) rather than CLAP parameter ids,
and the values are the port's own plain units, not normalised. One difference
in the contract: `dep`'s block is **consumed** — afterwards [`lv2_in_sample`](@ref)
returns `NaN` on it and a second `lv2_process` on the same `dep` refuses, so
queued events can never replay. `clp_process` leaves the block readable and
lets it run again.

Processing runs on the caller's thread and is not realtime-safe: garbage
collection, allocation, and solver retries can delay blocks. Suitable for offline
use, not a live stream with a deadline; for live streams use [`open_live`](@ref).
See the README's [Known limits](https://github.com/SciML/AudioPlugins.jl#known-limits).
"""
lv2_process(dep, id0, v0, id1, v1, id2, v2, id3, v3) =
    ccall(
    (:lv2_process, LV2_LIB), Cdouble,
    (
        Cdouble,
        Cdouble, Cdouble, Cdouble, Cdouble,
        Cdouble, Cdouble, Cdouble, Cdouble,
    ),
    dep, id0, v0, id1, v1, id2, v2, id3, v3
)

"""
    AudioPlugins.lv2_out_rms(dep) -> Float64

The LV2 counterpart of [`AudioPlugins.clp_out_rms`](@ref).
"""
lv2_out_rms(dep) = ccall((:lv2_out_rms, LV2_LIB), Cdouble, (Cdouble,), dep)
"""
    AudioPlugins.lv2_out_peak(dep) -> Float64

The LV2 counterpart of [`AudioPlugins.clp_out_peak`](@ref).
"""
lv2_out_peak(dep) = ccall((:lv2_out_peak, LV2_LIB), Cdouble, (Cdouble,), dep)
"""
    AudioPlugins.lv2_out_valid(dep) -> Float64

The LV2 counterpart of [`AudioPlugins.clp_out_valid`](@ref).
"""
lv2_out_valid(dep) = ccall((:lv2_out_valid, LV2_LIB), Cdouble, (Cdouble,), dep)
"""
    AudioPlugins.lv2_in_sample(dep, i, ch) -> Float64

The LV2 counterpart of [`AudioPlugins.clp_in_sample`](@ref), with one
difference: valid only while `dep`'s block is armed — [`lv2_process`](@ref)
consumes it, after which this returns `NaN`. `clp_in_sample` stays readable
after processing.
"""
lv2_in_sample(dep, i, ch) =
    ccall((:lv2_in_sample, LV2_LIB), Cdouble, (Cdouble, Cdouble, Cdouble), dep, i, ch)
"""
    AudioPlugins.lv2_in_midi(dep, port, frame, b0[, b1[, b2]]) -> token
    AudioPlugins.lv2_in_midi(instance::Lv2Instance, dep, port, frame, b0[, b1[, b2]]) -> token
    AudioPlugins.lv2_in_midi(handle, dep, port, frame, b0, b1, b2) -> token

Queue a MIDI event on atom input `port` at sample `frame` of the block `dep`
names. Returns `dep` so queued events chain into [`lv2_process`](@ref), `NaN`
on a refused event — which also poisons the block, so the `lv2_process` that
follows refuses. A negative or `NaN` byte ends the message, and the message
must be complete for its status byte (e.g. a note-on needs all three);
variable-length sysex is refused. The driver-side [`lv2_midi!`](@ref) turns a
refusal into an error.
"""
lv2_in_midi(dep::Real, port, frame, b0, b1 = NaN, b2 = NaN) =
    ccall(
    (:lv2_in_midi, LV2_LIB), Cdouble,
    (Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble),
    dep, port, frame, b0, b1, b2
)
"""
    AudioPlugins.lv2_out_sample(dep, i, ch) -> Float64

The LV2 counterpart of [`AudioPlugins.clp_out_sample`](@ref).
"""
lv2_out_sample(dep, i, ch) =
    ccall((:lv2_out_sample, LV2_LIB), Cdouble, (Cdouble, Cdouble, Cdouble), dep, i, ch)
