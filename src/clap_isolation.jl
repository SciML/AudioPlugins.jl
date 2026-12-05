export IsolatedClapInstance, IsolatedClapError, clap_scan_isolated, clap_process!
export build_clap_graph_isolation!

const _ISOLATION_DESCRIPTOR_BYTES = 256
const _ISOLATION_DESCRIPTOR_FIELDS = 3
const _ISOLATION_MAX_DESCRIPTORS = 4096
const _ISOLATION_MAX_PARAMS = 256
const _ISOLATION_MAX_BLOCK = 8192
const _ISOLATION_ERROR_BYTES = 512

struct _ClapIsolationBuild
    executable::String
    library::Ptr{Cvoid}
    library_path::Union{Nothing, String}
end

const _ISOLATION_BUILD = Ref{Union{Nothing, _ClapIsolationBuild}}(nothing)
const _ISOLATION_BUILD_LOCK = ReentrantLock()

_graph_isolation_supported() = Sys.islinux() && Sys.ARCH === :x86_64 && endswith(Sys.MACHINE, "-gnu")

_isolation_supported() =
    (Sys.iswindows() && Sys.ARCH === :x86_64) ||
    (Sys.ARCH in (:x86_64, :aarch64) && (Sys.isapple() || (Sys.islinux() && endswith(Sys.MACHINE, "-gnu"))))

function _require_isolation_platform(format = "CLAP")
    _isolation_supported() ||
        throw(ArgumentError("$format isolation requires x86_64 or AArch64 macOS or glibc Linux, or x86_64 Windows"))
    return nothing
end

function _isolation_build(cache, format, scratch, sources, options; library_path = nothing)
    return lock(_ISOLATION_BUILD_LOCK) do
        build = cache[]
        build === nothing || return build
        compiler = _c_compiler()
        compiler === nothing && error("$format isolation needs a C compiler (cc, gcc, or clang)")
        dir = mktempdir(@get_scratch!(scratch); prefix = "build-")
        try
            source = dirname(CLAP_SRC)
            name = lowercase(format)
            suffix = Sys.iswindows() ? ".exe" : ""
            worker = joinpath(dir, "$name-isolation-worker$suffix")
            client = joinpath(dir, "lib$(name)_isolation.$(Libdl.dlext)")
            arch = Sys.isapple() ? ["-arch", Sys.ARCH === :aarch64 ? "arm64" : "x86_64"] : String[]
            flags = ["-std=gnu11", "-O2", "-Wall", "-Wextra", arch...]
            _run_build(
                `$compiler $flags -o $worker $(joinpath(source, "$(name)_isolation_worker.c")) $sources $options`,
                "$format isolation worker"
            )
            dynamic = if Sys.iswindows()
                ["-shared"]
            elseif Sys.isapple()
                ["-fPIC", "-fvisibility=hidden", "-dynamiclib", "-Wl,-undefined,error"]
            else
                ["-fPIC", "-fvisibility=hidden", "-shared", "-Wl,-z,defs"]
            end
            libraries = Sys.iswindows() ? ["-lole32"] : String[]
            _run_build(
                `$compiler $flags $dynamic -o $client $(joinpath(source, "clap_isolation_client.c")) $libraries`,
                "$format isolation client"
            )
            executable = !Sys.iswindows() && library_path !== nothing ? _isolation_launcher(worker, library_path) : worker
            child_path = Sys.iswindows() ? library_path : nothing
            build = _ClapIsolationBuild(executable, Libdl.dlopen(client, Libdl.RTLD_NOW | Libdl.RTLD_LOCAL), child_path)
            cache[] = build
            return build
        catch
            rm(dir; recursive = true, force = true)
            rethrow()
        end
    end
end

function _isolation_launcher(worker, library_path)
    quote_for_shell(value) = "'" * replace(value, "'" => "'\"'\"'") * "'"
    launcher = worker * "-launcher"
    write(
        launcher, "#!/bin/sh\n",
        "export LD_LIBRARY_PATH=", quote_for_shell(library_path), "\${LD_LIBRARY_PATH:+\":\$LD_LIBRARY_PATH\"}\n",
        "exec ", quote_for_shell(worker), " \"\$@\"\n"
    )
    chmod(launcher, 0o700)
    return launcher
end

function _isolation_jll_link(library, library_path)
    search_path = dirname(library) * (Sys.iswindows() ? ";" : ":") * library_path
    options = Sys.iswindows() ? [library] : [library, "-Xlinker", "-rpath-link", "-Xlinker", search_path, "-lm"]
    return (; options, search_path)
end

function _isolation_jll_build(cache, format, scratch, library, library_path)
    if Sys.isapple()
        paths = unique([dirname(library); split(library_path, ':'; keepempty = false)])
        options = [library]
        for path in paths
            append!(options, ["-Xlinker", "-rpath", "-Xlinker", path])
        end
        return _isolation_build(cache, format, scratch, String[], options)
    end
    options, search_path = _isolation_jll_link(library, library_path)
    return _isolation_build(cache, format, scratch, String[], options; library_path = search_path)
end

_clap_isolation_build() = _isolation_build(
    _ISOLATION_BUILD, "CLAP", "clap_isolation", [CLAP_SRC],
    Sys.islinux() ? ["-DCLAP_ISOLATED_WORKER", "-ldl", "-lm"] : ["-DCLAP_ISOLATED_WORKER"]
)

"""
    build_clap_graph_isolation!(directory) -> (; library, worker)

Build a shared CLAP host and its worker in a new subdirectory of `directory`.
Both returned paths are absolute and the files persist until removed. Use
`library` as the constant shared-library path in generated named `ccall`s
or link a standalone C graph to it. Open an isolated handle with
`clap_host_open_isolated_instance(worker, bundle, id, rate, frames, channels, timeout_ms)`
from this library. The `clap_*_for` operators and `clap_host_close_instance`
use the returned handle.

Requires x86_64 Linux with glibc and the toolchain described by
[`IsolatedClapInstance`](@ref). Graph processing is offline and blocks
until the worker's reply or deadline.
"""
function build_clap_graph_isolation!(directory::AbstractString)
    _require_graph_isolation_platform("CLAP")
    return _build_graph_isolation!(
        directory, "CLAP", CLAP_SRC, ["-DCLAP_ISOLATED_WORKER", CLAP_SRC, "-ldl", "-lm"],
        ["-DCLAP_GRAPH_ISOLATION", "-ldl", "-lm"]
    )
end

function _require_graph_isolation_platform(format)
    _graph_isolation_supported() || throw(ArgumentError("$format graph isolation requires x86_64 Linux with glibc"))
    return nothing
end

function _build_graph_isolation!(directory, format, host, worker_options, host_options; worker_library_path = nothing)
    compiler = _c_compiler()
    compiler === nothing && error("$format graph isolation needs a C compiler (cc, gcc, or clang)")
    name = lowercase(format)
    output = mktempdir(mkpath(abspath(directory)); prefix = "$name-graph-", cleanup = false)
    try
        worker = joinpath(output, "$name-isolation-worker")
        library = joinpath(output, "lib$(name)_graph_isolation.so")
        source = dirname(host)
        flags = ["-std=gnu11", "-O2", "-Wall", "-Wextra"]
        _run_build(
            `$compiler $flags -o $worker $(joinpath(source, "$(name)_isolation_worker.c")) $worker_options`,
            "$format graph isolation worker"
        )
        _run_build(
            `$compiler $flags -fPIC -fvisibility=hidden -shared -Wl,-z,defs -o $library $host $(joinpath(source, "clap_isolation_client.c")) $host_options`,
            "$format graph isolation host"
        )
        if worker_library_path !== nothing
            worker = _isolation_launcher(worker, worker_library_path)
        end
        return (; library, worker)
    catch
        rm(output; recursive = true, force = true)
        rethrow()
    end
end

"""
    IsolatedClapError <: Exception

Failure of an isolated CLAP operation. `operation` is one of `:start`, `:scan`,
`:open`, `:process`, or `:close`. `reason` is `:worker_exit`, `:timeout`,
`:ipc_error`, or `:host_error`. `exit_code` and `signal` report the worker's
exit code or terminating signal when available. `detail` carries the host or
transport diagnostic when available.

If a Julia-side cleanup throws while handling an operation error, a
`CompositeException` carries the operation error first and the cleanup
error second. A retirement failure reported within a native command
produces a single `IsolatedClapError` with reason `:ipc_error`.
"""
struct IsolatedClapError <: Exception
    operation::Symbol
    reason::Symbol
    exit_code::Union{Nothing, Int}
    signal::Union{Nothing, Int}
    detail::String
end

Base.showerror(io::IO, err::IsolatedClapError) = _show_isolation_error(io, err, "CLAP")

function _show_isolation_error(io, err, format)
    print(io, "isolated ", format, ' ', err.operation, " failed (", err.reason)
    err.exit_code === nothing || print(io, ", worker exit ", err.exit_code)
    err.signal === nothing || print(io, ", worker signal ", err.signal)
    print(io, ")")
    isempty(err.detail) || print(io, ": ", err.detail)
    return nothing
end

struct _ClapIsolationStatus
    outcome::Cint
    signal::Cint
    exit_code::Int64
end

struct _ClapIsolationUpdate
    id::Cdouble
    value::Cdouble
end

_isolation_result() = (Ref(_ClapIsolationStatus(3, 0, -1)), zeros(UInt8, _ISOLATION_ERROR_BYTES))

function _isolation_cstring(bytes)
    terminal = findfirst(iszero, bytes)
    return terminal === nothing ? nothing : String(bytes[1:(terminal - 1)])
end

function _check_isolation_result(result, operation::Symbol, status, bytes, error_type = IsolatedClapError)
    result >= 0 && return Int(result)
    reason = get((:ipc_error, :worker_exit, :timeout, :ipc_error, :host_error), Int(status.outcome) + 1, :ipc_error)
    exit_code = status.exit_code < 0 ? nothing : Int(status.exit_code)
    signal = status.signal == 0 ? nothing : Int(status.signal)
    detail = something(_isolation_cstring(bytes), "invalid worker diagnostic")
    throw(error_type(operation, reason, exit_code, signal, detail))
end

function _isolation_timeout(timeout::Real)
    seconds = Float64(timeout)
    0 < seconds <= typemax(Cint) / 1000 ||
        throw(ArgumentError("timeout must be positive, finite, and fit in signed 32-bit milliseconds"))
    return Cint(ceil(1000 * seconds))
end

function _isolation_bundle(path::AbstractString, id::AbstractString)
    isempty(path) && throw(ArgumentError("a CLAP bundle path is required"))
    occursin('\0', path) && throw(ArgumentError("CLAP bundle path contains a NUL"))
    occursin('\0', id) && throw(ArgumentError("CLAP plugin id contains a NUL"))
    ncodeunits(id) < _ISOLATION_DESCRIPTOR_BYTES ||
        throw(ArgumentError("CLAP plugin id must fit in 255 bytes"))
    return isabspath(path) ? String(path) : joinpath(pwd(), path)
end

function _start_isolation(build, bundle, id, error_type = IsolatedClapError)
    bytes = zeros(UInt8, _ISOLATION_ERROR_BYTES)
    native = if build.library_path === nothing
        start = Libdl.dlsym(build.library, :clap_isolation_start)
        ccall(start, Ptr{Cvoid}, (Cstring, Cstring, Cstring, Ptr{UInt8}), build.executable, bundle, id, bytes)
    else
        start = Libdl.dlsym(build.library, :clap_isolation_start_with_library_path)
        ccall(
            start, Ptr{Cvoid}, (Cstring, Cstring, Cstring, Cstring, Ptr{UInt8}),
            build.executable, bundle, id, build.library_path, bytes
        )
    end
    _check_isolation_result(native == C_NULL ? -1 : 0, :start, _ClapIsolationStatus(3, 0, -1), bytes, error_type)
    return native
end

function _close_isolation(build, native, timeout, error_type = IsolatedClapError)
    status, bytes = _isolation_result()
    close = Libdl.dlsym(build.library, :clap_isolation_close)
    result = ccall(
        close, Cint, (Ptr{Cvoid}, Cint, Ref{_ClapIsolationStatus}, Ptr{UInt8}),
        native, timeout, status, bytes
    )
    _check_isolation_result(result, :close, status[], bytes, error_type)
    return nothing
end

function _dispose_isolation(build, native, error_type = IsolatedClapError)
    dispose = Libdl.dlsym(build.library, :clap_isolation_dispose)
    cleanup_error = ccall(dispose, Cint, (Ptr{Cvoid},), native)
    if cleanup_error != 0
        throw(error_type(:close, :ipc_error, nothing, nothing, "worker cleanup failed (OS error $cleanup_error)"))
    end
    return nothing
end

function _cleanup_isolation(cleanup, failure::Union{Nothing, Some})
    try
        cleanup()
    catch err
        failure === nothing && rethrow()
        throw(CompositeException(Any[something(failure), err]))
    end
    return nothing
end

function _scan_isolation_descriptors(descriptors, count, error_type, format, names::NTuple{N, Symbol}) where {N}
    result = NamedTuple{names, NTuple{N, String}}[]
    ids = Set{String}()
    for i in 1:count
        fields = ntuple(N) do field
            start = (field - 1) * _ISOLATION_DESCRIPTOR_BYTES + 1
            stop = field * _ISOLATION_DESCRIPTOR_BYTES
            _isolation_cstring(@view descriptors[start:stop, i])
        end
        id, name = fields
        if any(field -> field === nothing || !isvalid(field), fields) || isempty(id) || isempty(name) || id in ids
            throw(error_type(:scan, :host_error, nothing, nothing, "invalid or duplicate $format descriptor at index $i"))
        end
        push!(ids, id)
        push!(result, NamedTuple{names}(fields))
    end
    return result
end

"""
    clap_scan_isolated(path; timeout = 5) -> Vector{@NamedTuple{id::String, name::String}}

Enumerate a CLAP bundle in a fresh worker without instantiating a plugin. The
result has the same fields as [`clap_scan`](@ref). The default in-process host
is independent of this scan. Bundles must supply at most 4096 descriptors
with unique, nonempty UTF-8 ids and nonempty UTF-8 names, each up to 255 bytes.

`timeout` is a per-command deadline in seconds. Discovery and teardown
failures throw [`IsolatedClapError`](@ref). Platform and compiler requirements
are the same as [`IsolatedClapInstance`](@ref).
"""
function clap_scan_isolated(path::AbstractString; timeout::Real = 5)
    _require_isolation_platform()
    deadline = _isolation_timeout(timeout)
    bundle = _isolation_bundle(path, "")
    return _scan_isolation(_clap_isolation_build(), bundle, deadline, IsolatedClapError, "CLAP", (:id, :name))
end

function _scan_isolation(build, bundle, deadline, error_type, format, names)
    descriptors = Matrix{UInt8}(undef, _ISOLATION_DESCRIPTOR_FIELDS * _ISOLATION_DESCRIPTOR_BYTES, _ISOLATION_MAX_DESCRIPTORS)
    status, bytes = _isolation_result()
    scan = Libdl.dlsym(build.library, :clap_isolation_scan)
    native = _start_isolation(build, bundle, "", error_type)
    failure = nothing
    try
        result = ccall(
            scan, Cint, (Ptr{Cvoid}, Cint, Ptr{UInt8}, Ref{_ClapIsolationStatus}, Ptr{UInt8}),
            native, deadline, descriptors, status, bytes
        )
        count = _check_isolation_result(result, :scan, status[], bytes, error_type)
        count > 0 || throw(error_type(:scan, :ipc_error, nothing, nothing, "empty scan reply"))
        _close_isolation(build, native, deadline, error_type)
        return _scan_isolation_descriptors(descriptors, count, error_type, format, names)
    catch err
        failure = Some(err)
        rethrow()
    finally
        _cleanup_isolation(failure) do
            _dispose_isolation(build, native, error_type)
        end
    end
end

abstract type _IsolatedInstance end

"""
    IsolatedClapInstance(path; plugin_id = "", sample_rate = 48000,
                         block_size = 512, channels = 1, timeout = 5)
    IsolatedClapInstance(f::Function, path; kwargs...)

Open one offline CLAP effect in a dedicated worker. `path` can name a bundle
or a plugin registered with [`register_bundle!`](@ref). An empty `plugin_id`
selects the first descriptor for a bundle path. Opening validates the same
descriptors as [`clap_scan_isolated`](@ref). Supply a positive finite sample
rate, 1–8192 frames per block, and one or two host channels. Process
interleaved blocks with [`clap_process!`](@ref).

The do-block form closes the worker on return or exception. For an explicitly
managed instance, call [`clap_close!`](@ref) in a `finally` block. Commands on
one instance are serialized. `timeout` gives each native command a separate
deadline in seconds, rounded up to a millisecond. A worker exit, command
timeout, or processing failure discards state and throws
[`IsolatedClapError`](@ref). Open a new instance to retry.

Linux requires x86_64 or AArch64, glibc 2.34 or newer, kernel 5.3 or newer with
pidfds, and a GCC- or Clang-compatible C11 compiler. macOS supports Apple silicon
and Intel with Clang. Windows requires x86_64, Windows 10 or later, and a C11
compiler with MinGW-w64 8 or newer headers. The first opt-in call builds and
loads the shipped worker and client in Scratch. Workers run with the caller's
privileges. Leave worker cleanup to the isolation client.
"""
mutable struct IsolatedClapInstance <: _IsolatedInstance
    const build::_ClapIsolationBuild
    const lock::ReentrantLock
    native::Ptr{Cvoid}
    const timeout::Cint
    const samples::Int
    const param_ids::Set{UInt32}
end

_isolation_error_type(::IsolatedClapInstance) = IsolatedClapError
_isolation_format(::IsolatedClapInstance) = "CLAP"

function _discard_isolation!(instance::_IsolatedInstance)
    native = instance.native
    instance.native = C_NULL
    native == C_NULL || _dispose_isolation(instance.build, native, _isolation_error_type(instance))
    return nothing
end

function _finalize_isolation(instance::_IsolatedInstance)
    if instance.native != C_NULL
        @async lock(instance.lock) do
            _discard_isolation!(instance)
        end
    end
    return nothing
end

function _isolation_config(sample_rate, block_size, channels)
    rate = Float64(sample_rate)
    isfinite(rate) && rate > 0 || throw(ArgumentError("sample_rate must be finite and positive"))
    1 <= block_size <= _ISOLATION_MAX_BLOCK || throw(ArgumentError("block_size must be in 1:8192"))
    1 <= channels <= 2 || throw(ArgumentError("channels must be 1 or 2"))
    return rate, Int(block_size), Int(channels)
end

function IsolatedClapInstance(
        path::AbstractString; plugin_id::AbstractString = "",
        sample_rate::Real = 48000, block_size::Integer = 512, channels::Integer = 1,
        timeout::Real = 5
    )
    _require_isolation_platform()
    rate, frames, host_channels = _isolation_config(sample_rate, block_size, channels)
    deadline = _isolation_timeout(timeout)
    resolved, id = _resolve_plugin(path, plugin_id)
    bundle = _isolation_bundle(resolved, id)
    build = _clap_isolation_build()
    return _open_isolation(build, bundle, id, rate, frames, host_channels, deadline, IsolatedClapError, "CLAP") do native, ids
        IsolatedClapInstance(build, ReentrantLock(), native, deadline, frames * host_channels, ids)
    end
end

function _open_isolation(make_instance, build, path, id, rate, frames, channels, deadline, error_type, format)
    ids = Vector{UInt32}(undef, _ISOLATION_MAX_PARAMS)
    status, bytes = _isolation_result()
    open = Libdl.dlsym(build.library, :clap_isolation_open)
    native = _start_isolation(build, path, id, error_type)
    try
        result = ccall(
            open, Cint,
            (Ptr{Cvoid}, Cdouble, UInt32, UInt32, Cint, Ptr{UInt32}, Ref{_ClapIsolationStatus}, Ptr{UInt8}),
            native, rate, frames, channels, deadline, ids, status, bytes
        )
        count = _check_isolation_result(result, :open, status[], bytes, error_type)
        param_ids = Set(@view ids[1:count])
        if length(param_ids) != count || typemax(UInt32) in param_ids
            throw(error_type(:open, :host_error, nothing, nothing, "invalid or duplicate $format parameter id"))
        end
        return finalizer(_finalize_isolation, make_instance(native, param_ids))
    catch err
        _cleanup_isolation(Some(err)) do
            _dispose_isolation(build, native, error_type)
        end
        rethrow()
    end
end

IsolatedClapInstance(f::Function, path::AbstractString; kwargs...) = _with_isolation(f, IsolatedClapInstance(path; kwargs...))

function _with_isolation(f, instance::_IsolatedInstance)
    value = try
        f(instance)
    catch err
        _cleanup_isolation(Some(err)) do
            _close_isolation_instance(instance)
        end
        rethrow()
    end
    _close_isolation_instance(instance)
    return value
end

clap_close!(instance::IsolatedClapInstance) = _close_isolation_instance(instance)

function _close_isolation_instance(instance::_IsolatedInstance)
    return lock(instance.lock) do
        instance.native == C_NULL && return nothing
        try
            return _close_isolation(instance.build, instance.native, instance.timeout, _isolation_error_type(instance))
        finally
            _discard_isolation!(instance)
        end
    end
end

clap_is_open(instance::IsolatedClapInstance) = _isolation_is_open(instance)

_isolation_is_open(instance::_IsolatedInstance) = lock(() -> instance.native != C_NULL, instance.lock)

function _isolation_updates(params, known_ids, format, valid_value)
    updates = _ClapIsolationUpdate[]
    seen = Set{UInt32}()
    for pair in params
        pair isa Pair || throw(ArgumentError("params must contain id => value pairs"))
        id, value = pair
        id isa Real && 0 <= id < typemax(UInt32) && isinteger(id) ||
            throw(ArgumentError("invalid $format parameter id: $(repr(id))"))
        key = UInt32(id)
        key in known_ids || throw(ArgumentError("plugin declares no parameter with id $key"))
        key in seen && throw(ArgumentError("duplicate $format parameter id $key"))
        value isa Real && valid_value(value) ||
            throw(ArgumentError("$format parameter $key needs a finite real value in range"))
        push!(seen, key)
        push!(updates, _ClapIsolationUpdate(key, value))
    end
    return updates
end

"""
    clap_process!(instance::IsolatedClapInstance, samples; params = ()) -> Vector{Float64}

Advance an isolated CLAP instance by one block and return the processed
samples. Supply exactly `block_size * channels` finite samples in the Float32
range, interleaved by frame. `params` is an iterable of unique
`id => value` pairs for parameters declared by the plugin and exposed by
the host, up to 64. Values must be finite. The first value for each id and
each changed value become events at the block boundary. Omitted ids and
repeated unchanged values send no event.

Invalid input throws before sending a command. A host or worker failure
throws [`IsolatedClapError`](@ref) and closes the instance.
"""
clap_process!(instance::IsolatedClapInstance, samples::AbstractVector{<:Real}; params = ()) =
    _process_isolation(instance, samples, params, value -> isfinite(Float64(value)))

function _process_isolation(instance::_IsolatedInstance, samples, params, valid_value)
    format = _isolation_format(instance)
    _isolation_is_open(instance) || throw(ArgumentError("isolated $format instance is closed"))
    length(samples) == instance.samples ||
        throw(ArgumentError("isolated $format needs exactly $(instance.samples) interleaved samples"))
    input = Vector{Float64}(samples)
    all(x -> isfinite(x) && abs(x) <= floatmax(Float32), input) ||
        throw(ArgumentError("samples must be finite and fit in Float32"))
    updates = _isolation_updates(params, instance.param_ids, format, valid_value)
    output = similar(input)
    status, bytes = _isolation_result()
    process = Libdl.dlsym(instance.build.library, :clap_isolation_process)
    return lock(instance.lock) do
        native = instance.native
        native == C_NULL && throw(ArgumentError("isolated $format instance is closed"))
        try
            result = ccall(
                process, Cint,
                (
                    Ptr{Cvoid}, Ptr{Cdouble}, Ptr{Cdouble}, UInt32, Ptr{_ClapIsolationUpdate}, UInt32,
                    Cint, Ref{_ClapIsolationStatus}, Ptr{UInt8},
                ),
                native, input, output, instance.samples, updates, length(updates),
                instance.timeout, status, bytes
            )
            _check_isolation_result(result, :process, status[], bytes, _isolation_error_type(instance))
            return output
        catch err
            _cleanup_isolation(Some(err)) do
                _discard_isolation!(instance)
            end
            rethrow()
        end
    end
end
