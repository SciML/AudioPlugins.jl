using Lilv_jll: Lilv_jll, liblilv
using Serd_jll: libserd
using Sord_jll: libsord
using Sratom_jll: libsratom
using Zix_jll: libzix

export IsolatedLv2Instance, IsolatedLv2Error, lv2_process!
export build_lv2_graph_isolation!

const _LV2_ISOLATION_BUILD = Ref{Union{Nothing, _ClapIsolationBuild}}(nothing)

_lv2_isolation_build() =
    _isolation_jll_build(_LV2_ISOLATION_BUILD, "LV2", "lv2_isolation", lv2_lib_path(), LV2Host_jll.LIBPATH[])

"""
    build_lv2_graph_isolation!(directory) -> (; library, worker)

Build an offline LV2 graph host and its worker in a new subdirectory of
`directory`. Use the absolute `library` path to bind the named `lv2_*_for`
operators, and pass `worker` to
`lv2_host_open_isolated_instance(worker, search_path, uri, rate, frames, channels, timeout_ms)`.
Use `lv2_host_close_instance` to release the returned handle.

Isolated handles support plugins with audio and control ports. Control inputs
are the ports exposed by the worker's parameter table, up to 64.
Requires x86_64 Linux with glibc and the toolchain described by
[`IsolatedLv2Instance`](@ref). The worker uses [`lv2_lib_path`](@ref).
The graph library uses the Lilv headers and runtime shipped in the JLL artifacts.
Keep the returned files and the JLL artifacts available while the graph runs.
"""
function build_lv2_graph_isolation!(directory::AbstractString)
    _require_graph_isolation_platform("LV2")
    worker = _isolation_jll_link(lv2_lib_path(), LV2Host_jll.LIBPATH[])
    library = Libdl.dlpath(liblilv)
    header_dir = joinpath(dirname(dirname(library)), "include", "lilv-0")
    vendor_dir = joinpath(dirname(LV2_SRC), "vendor")
    graph_search_path = Lilv_jll.LIBPATH[]
    dependencies = abspath.((libserd, libsord, libsratom, libzix))
    host_options = [
        "-DLV2_GRAPH_ISOLATION", "-I$vendor_dir", "-I$header_dir", library,
        # Lilv's RUNPATH covers its own artifact directory, so list its JLL libraries as direct dependencies.
        "-Wl,--push-state,--no-as-needed", dependencies..., "-Wl,--pop-state",
        "-Xlinker", "-rpath-link", "-Xlinker", graph_search_path,
        "-Wl,--disable-new-dtags", "-Xlinker", "-rpath", "-Xlinker", graph_search_path, "-lm",
    ]
    return _build_graph_isolation!(
        directory, "LV2", LV2_SRC, ["-DLV2_GRAPH_WORKER"; worker.options], host_options;
        worker_library_path = worker.search_path
    )
end

"""
    IsolatedLv2Error <: Exception

Failure of an isolated LV2 operation. `operation` is `:start`, `:open`,
`:process`, or `:close`. `reason` is `:worker_exit`, `:timeout`, `:ipc_error`,
or `:host_error`. `exit_code` and `signal` report the worker's exit or signal
when available. `detail` holds an available host or transport diagnostic.
"""
struct IsolatedLv2Error <: Exception
    operation::Symbol
    reason::Symbol
    exit_code::Union{Nothing, Int}
    signal::Union{Nothing, Int}
    detail::String
end

Base.showerror(io::IO, err::IsolatedLv2Error) = _show_isolation_error(io, err, "LV2")

"""
    IsolatedLv2Instance(lv2_path; uri = "", sample_rate = 48000,
                        block_size = 512, channels = 1, timeout = 5)
    IsolatedLv2Instance(f::Function, lv2_path; kwargs...)

Open an offline LV2 plugin in a dedicated worker. Use an LV2 search path
from [`lv2_default_path`](@ref), or pass `""` to use lilv's default search
path. An empty `uri` selects the first descriptor for the search path.
Relative search directories are resolved from the caller's working directory.
Use absolute directories for path entries that start with a tilde or
environment-variable expansion.
Process complete interleaved audio blocks with [`lv2_process!`](@ref).

Commands on an instance are serialized and `timeout` gives each command a
deadline in seconds. A worker or host failure discards state and throws
[`IsolatedLv2Error`](@ref). Open a fresh instance to retry. The do-block form
closes the instance on return or exception. Otherwise call [`lv2_close!`](@ref)
from a `finally` block.

Uses the registered LV2 host library and the same platform, compiler, and
direct-worker cleanup requirements as [`IsolatedClapInstance`](@ref).
"""
mutable struct IsolatedLv2Instance <: _IsolatedInstance
    const build::_ClapIsolationBuild
    const lock::ReentrantLock
    native::Ptr{Cvoid}
    const timeout::Cint
    const samples::Int
    const param_ids::Set{UInt32}
    const parameters::Vector{@NamedTuple{id::Float64, name::String, symbol::String, min::Float64, max::Float64, default::Float64}}
end

_isolation_error_type(::IsolatedLv2Instance) = IsolatedLv2Error
_isolation_format(::IsolatedLv2Instance) = "LV2"

function _isolation_lv2_path(path)
    entries = split(path, LV2_PATH_SEP)
    expansion = Sys.iswindows() ? r"^%[^%]+%" : r"^(?:~(?:/|$)|\$[A-Z0-9_])"
    relative(entry) = !isempty(entry) && !isabspath(entry) && !occursin(expansion, entry)
    any(relative, entries) || return path
    directory = pwd()
    resolved = map(entries) do entry
        relative(entry) ? joinpath(directory, entry) : entry
    end
    return join(resolved, LV2_PATH_SEP)
end

function _lv2_isolation_parameters(build, native, count)
    accessor = Libdl.dlsym(build.library, :clap_isolation_lv2_parameter)
    id = Ref{UInt32}()
    bounds = Vector{Cdouble}(undef, 3)
    name = Vector{UInt8}(undef, 256)
    symbol = Vector{UInt8}(undef, 128)
    return map(0:(count - 1)) do index
        status = GC.@preserve bounds name symbol ccall(
            accessor, Cint,
            (Ptr{Cvoid}, UInt32, Ref{UInt32}, Ptr{Cdouble}, Ptr{Cdouble}, Ptr{Cdouble}, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t),
            native, index, id, pointer(bounds, 1), pointer(bounds, 2), pointer(bounds, 3),
            pointer(name), length(name), pointer(symbol), length(symbol)
        )
        status == 0 ||
            throw(IsolatedLv2Error(:open, :ipc_error, nothing, nothing, "worker returned no parameter $index"))
        text = (_isolation_cstring(name), _isolation_cstring(symbol))
        all(field -> field !== nothing && isvalid(field), text) ||
            throw(IsolatedLv2Error(:open, :host_error, nothing, nothing, "invalid LV2 parameter text for port $(id[])"))
        (
            id = Float64(id[]), name = text[1], symbol = text[2],
            min = bounds[1], max = bounds[2], default = bounds[3],
        )
    end
end

function IsolatedLv2Instance(
        lv2_path::AbstractString; uri::AbstractString = "", sample_rate::Real = 48000,
        block_size::Integer = 512, channels::Integer = 1, timeout::Real = 5
    )
    _require_isolation_platform("LV2")
    rate, frames, host_channels = _isolation_config(sample_rate, block_size, channels)
    deadline = _isolation_timeout(timeout)
    occursin('\0', lv2_path) && throw(ArgumentError("LV2 search path contains a NUL"))
    occursin('\0', uri) && throw(ArgumentError("LV2 plugin URI contains a NUL"))
    path = _isolation_lv2_path(lv2_path)
    build = _lv2_isolation_build()
    return _open_isolation(build, path, uri, rate, frames, host_channels, deadline, IsolatedLv2Error, "LV2") do native, ids
        IsolatedLv2Instance(
            build, ReentrantLock(), native, deadline, frames * host_channels, ids,
            _lv2_isolation_parameters(build, native, length(ids))
        )
    end
end

IsolatedLv2Instance(f::Function, path::AbstractString; kwargs...) = _with_isolation(f, IsolatedLv2Instance(path; kwargs...))
lv2_close!(instance::IsolatedLv2Instance) = _close_isolation_instance(instance)
lv2_is_open(instance::IsolatedLv2Instance) = _isolation_is_open(instance)

"""
    lv2_params(instance::IsolatedLv2Instance) -> Vector{@NamedTuple{id, name, symbol, min, max, default}}

The control input ports of the plugin hosted by `instance`, with the same fields
and values as `lv2_params` of an in-process instance. `id` is the port index
accepted by [`lv2_process!`](@ref); `min`, `max` and `default` are `NaN` when the
manifest does not give them. The values are read when the instance opens, so
the call needs no worker command and works after the instance closes.
"""
lv2_params(instance::IsolatedLv2Instance) = copy(instance.parameters)

"""
    lv2_process!(instance::IsolatedLv2Instance, samples; params = ()) -> Vector{Float64}

Advance an isolated LV2 instance by one block and return the processed
samples. Supply `block_size * channels` finite samples in the Float32 range,
interleaved by frame. `params` contains up to 64 unique `port_index => value`
pairs for the plugin's control input ports. Values must be finite and fit in
Float32. Updates take effect at the block boundary and persist across blocks.

Invalid input throws before sending a command. A host or worker failure
throws [`IsolatedLv2Error`](@ref) and closes the instance.
"""
lv2_process!(instance::IsolatedLv2Instance, samples::AbstractVector{<:Real}; params = ()) =
    _process_isolation(instance, samples, params, value -> abs(Float64(value)) <= floatmax(Float32))
