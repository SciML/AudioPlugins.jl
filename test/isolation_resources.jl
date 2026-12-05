function macos_children(pid)
    children = zeros(Cint, 64)
    nchildren = ccall(:proc_listchildpids, Cint, (Cint, Ptr{Cint}, Cint), pid, children, sizeof(children))
    return children[1:nchildren]
end

function resources()
    if Sys.isapple()
        return (; descriptors = length(readdir("/dev/fd")), children = macos_children(getpid()))
    end
    descriptors = length(readdir("/proc/self/fd"))
    mappings = count(contains("/memfd:clap-isolation"), readlines("/proc/self/maps"))
    parent = "PPid:\t$(getpid())"
    children = String[]
    for pid in readdir("/proc")
        tryparse(Int, pid) === nothing && continue
        child = try
            open(io -> parent in eachline(io), "/proc/$pid/status")
        catch err
            # A process can disappear, and procfs can hide other users' status files.
            err isa SystemError && err.errnum in (Base.Libc.ENOENT, Base.Libc.ESRCH, Base.Libc.EACCES) || rethrow()
            false
        end
        child && push!(children, pid)
    end
    return (; descriptors, mappings, children)
end
