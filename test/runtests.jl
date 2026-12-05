using SciMLTesting

# Explicit group bodies rather than folder discovery: `test/export/` and
# `test/plugins/` are fixture directories whose `*.jl` files are plugin step
# functions compiled into plugins, not tests. Folder discovery resolves a group
# name case-insensitively, so a group named `Export` would glob those fixtures.
run_tests(;
    core = joinpath(@__DIR__, "clap_host_tests.jl"),
    groups = Dict(
        "OfflineInstances" => joinpath(@__DIR__, "offline_instances_tests.jl"),
        "CLAPIsolation" => joinpath(@__DIR__, "clap_isolation_tests.jl"),
        "LV2Isolation" => joinpath(@__DIR__, "lv2_isolation_tests.jl"),
        "VST3Isolation" => joinpath(@__DIR__, "vst3_isolation_tests.jl"),
        "CLAPInstances" => joinpath(@__DIR__, "clap_instances_tests.jl"),
        "Live" => joinpath(@__DIR__, "live_tests.jl"),
        "CLAPLive" => joinpath(@__DIR__, "clap_live_tests.jl"),
        "Bundles" => joinpath(@__DIR__, "bundle_tests.jl"),
        "Export" => joinpath(@__DIR__, "export_tests.jl"),
        "ExportVST3" => joinpath(@__DIR__, "export_vst3_tests.jl"),
        "LV2" => joinpath(@__DIR__, "lv2tests.jl"),
        "LV2Export" => joinpath(@__DIR__, "lv2_export_tests.jl"),
        "State" => joinpath(@__DIR__, "state_tests.jl"),
        "VST3" => joinpath(@__DIR__, "vst3tests.jl"),
        "NativeStride" => joinpath(@__DIR__, "native_stride_tests.jl"),
    ),
    qa = (; env = joinpath(@__DIR__, "qa"), body = joinpath(@__DIR__, "qa", "qa.jl")),
)
