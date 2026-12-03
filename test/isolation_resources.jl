function resources()
    descriptors = length(readdir("/proc/self/fd"))
    mappings = count(contains("/memfd:clap-isolation"), readlines("/proc/self/maps"))
    children = sort!(
        [
            pid for tid in readdir("/proc/self/task")
                for pid in split(read("/proc/self/task/$tid/children", String))
        ]
    )
    return (; descriptors, mappings, children)
end
