export IsolatedVst3Instance, IsolatedVst3Error, vst3_scan_isolated, vst3_process!

const _VST3_ISOLATION_BUILD = Ref{Union{Nothing, _ClapIsolationBuild}}(nothing)

_vst3_isolation_build() =
    _isolation_jll_build(_VST3_ISOLATION_BUILD, "VST3", "vst3_isolation", vst3_lib_path(), VST3Host_jll.LIBPATH[])

"""
    IsolatedVst3Error <: Exception

Failure of an isolated VST3 operation. `operation` is `:start`, `:scan`,
`:open`, `:process`, or `:close`. `reason` is `:worker_exit`, `:timeout`, `:ipc_error`,
or `:host_error`. `exit_code` and `signal` report the worker's exit or signal
when available. `detail` holds an available host or transport diagnostic.
"""
struct IsolatedVst3Error <: Exception
    operation::Symbol
    reason::Symbol
    exit_code::Union{Nothing, Int}
    signal::Union{Nothing, Int}
    detail::String
end

Base.showerror(io::IO, err::IsolatedVst3Error) = _show_isolation_error(io, err, "VST3")

function _vst3_isolation_bundle(path)
    isempty(path) && throw(ArgumentError("a VST3 bundle path is required"))
    occursin('\0', path) && throw(ArgumentError("VST3 bundle path contains a NUL"))
    return isabspath(path) ? String(path) : joinpath(pwd(), path)
end

"""
    vst3_scan_isolated(path; timeout = 5) -> Vector{@NamedTuple{id::String, name::String, category::String}}

Enumerate the audio-effect classes of a VST3 bundle in a fresh worker. The
result has the same fields as [`vst3_scan`](@ref). Bundles must supply at most
4096 classes with unique, nonempty IDs and nonempty names. Each metadata field
must be valid UTF-8 of at most 255 bytes.

`timeout` is a per-command deadline in seconds. Discovery and teardown
failures throw [`IsolatedVst3Error`](@ref). Platform and compiler requirements
are the same as [`IsolatedVst3Instance`](@ref).
"""
function vst3_scan_isolated(path::AbstractString; timeout::Real = 5)
    _require_isolation_platform("VST3")
    deadline = _isolation_timeout(timeout)
    bundle = _vst3_isolation_bundle(path)
    return _scan_isolation(_vst3_isolation_build(), bundle, deadline, IsolatedVst3Error, "VST3", (:id, :name, :category))
end

"""
    IsolatedVst3Instance(path; class_id = "", sample_rate = 48000,
                         block_size = 512, channels = 1, timeout = 5)
    IsolatedVst3Instance(f::Function, path; kwargs...)

Open an offline VST3 effect in a dedicated worker. Use a VST3 bundle path
and a 32-character case-insensitive hexadecimal class ID, or pass an empty `class_id` to
choose the first audio-effect class. Process complete interleaved audio
blocks with [`vst3_process!`](@ref).

Commands on an instance are serialized and `timeout` gives each command a
deadline in seconds. A worker or host failure discards state and throws
[`IsolatedVst3Error`](@ref). Open a fresh instance to retry. The do-block form
closes the instance on return or exception. Otherwise call [`vst3_close!`](@ref)
from a `finally` block.

Uses the registered VST3 host library and the same platform, compiler, and
direct-worker cleanup requirements as [`IsolatedClapInstance`](@ref).
"""
mutable struct IsolatedVst3Instance <: _IsolatedInstance
    const build::_ClapIsolationBuild
    const lock::ReentrantLock
    native::Ptr{Cvoid}
    const timeout::Cint
    const samples::Int
    const param_ids::Set{UInt32}
end

_isolation_error_type(::IsolatedVst3Instance) = IsolatedVst3Error
_isolation_format(::IsolatedVst3Instance) = "VST3"

function IsolatedVst3Instance(
        path::AbstractString; class_id::AbstractString = "", sample_rate::Real = 48000,
        block_size::Integer = 512, channels::Integer = 1, timeout::Real = 5
    )
    _require_isolation_platform("VST3")
    rate, frames, host_channels = _isolation_config(sample_rate, block_size, channels)
    deadline = _isolation_timeout(timeout)
    isempty(class_id) || occursin(r"\A[0-9A-Fa-f]{32}\z", class_id) ||
        throw(ArgumentError("VST3 class id must contain exactly 32 hexadecimal characters"))
    id = uppercase(class_id)
    bundle = _vst3_isolation_bundle(path)
    build = _vst3_isolation_build()
    return _open_isolation(build, bundle, id, rate, frames, host_channels, deadline, IsolatedVst3Error, "VST3") do native, ids
        IsolatedVst3Instance(build, ReentrantLock(), native, deadline, frames * host_channels, ids)
    end
end

IsolatedVst3Instance(f::Function, path::AbstractString; kwargs...) = _with_isolation(f, IsolatedVst3Instance(path; kwargs...))
vst3_close!(instance::IsolatedVst3Instance) = _close_isolation_instance(instance)
vst3_is_open(instance::IsolatedVst3Instance) = _isolation_is_open(instance)

"""
    vst3_process!(instance::IsolatedVst3Instance, samples; params = ()) -> Vector{Float64}

Advance an isolated VST3 instance by one block and return the processed
samples. Supply `block_size * channels` finite samples in the Float32 range,
interleaved by frame. `params` contains up to 256 unique `id => value` pairs
for writable parameters declared by the effect. Each value must be in the
normalized range `[0, 1]`. Updates take effect at the block boundary and persist
across blocks.

Invalid input throws before sending a command. A host or worker failure
throws [`IsolatedVst3Error`](@ref) and closes the instance.
"""
vst3_process!(instance::IsolatedVst3Instance, samples::AbstractVector{<:Real}; params = ()) =
    _process_isolation(instance, samples, params, value -> 0 <= value <= 1)
