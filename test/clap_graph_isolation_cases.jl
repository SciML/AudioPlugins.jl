using AudioPlugins, Test

const BUILD = build_clap_graph_isolation!(mktempdir())
const GRAPH_LIB = BUILD.library

graph_open(path, id) = ccall(
    (:clap_host_open_isolated_instance, GRAPH_LIB), Cdouble,
    (Cstring, Cstring, Cstring, Cdouble, Cdouble, Cdouble, Cint),
    BUILD.worker, path, id, 48000, 4, 1, 2000
)
graph_close(handle) = ccall((:clap_host_close_instance, GRAPH_LIB), Cvoid, (Cdouble,), handle)
graph_tone(handle) = ccall(
    (:clap_in_tone_for, GRAPH_LIB), Cdouble,
    (Cdouble, Cdouble, Cdouble, Cdouble, Cdouble),
    handle, 4 / 48000, AudioPlugins.CLAP_WAVE_IMPULSE, 0, 1
)
graph_process(handle, input, gain) = ccall(
    (:clap_process_for, GRAPH_LIB), Cdouble,
    (Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble),
    handle, input, 0, gain, -1, 0, -1, 0, -1, 0
)
graph_output(handle, token, frame) = ccall(
    (:clap_out_sample_for, GRAPH_LIB), Cdouble,
    (Cdouble, Cdouble, Cdouble, Cdouble), handle, token, frame, 0
)

@testset "Named CLAP graph symbols" begin
    bundle = clap_test_bundle()
    @test GRAPH_LIB != clap_lib_path()
    normal = ClapInstance(bundle; plugin_id = "ap.gain", block_size = 4)
    graph = graph_open(bundle, "ap.gain")
    try
        @test isfinite(graph)
        input = graph_tone(graph)
        output = graph_process(graph, input, 0.5)
        @test [graph_output(graph, output, frame) for frame in 0:3] == [0.5, 0.0, 0.0, 0.0]
        token = clap_fill!(normal, [1.0, 0.5, 0, -0.5])
        result = AudioPlugins.clp_process(normal, token, 0, 0.5, -1, 0, -1, 0, -1, 0)
        @test clap_out(normal, result) == [0.5, 0.25, 0.0, -0.25]
    finally
        graph_close(graph)
        clap_close!(normal)
    end
end

@testset "Standalone CLAP graph" begin
    mktempdir() do directory
        cc = AudioPlugins._c_compiler()
        fixture = joinpath(directory, "fault.clap")
        probe = joinpath(directory, "graph")
        compile_flags = ["-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror"]
        fault_source = joinpath(@__DIR__, "..", "contrib", "clap-isolation", "fault_fixture.c")
        probe_source = joinpath(@__DIR__, "probe_clap_graph_isolation.c")
        run(`$cc $compile_flags -fPIC -shared -o $fixture $fault_source`)
        run(`$cc $compile_flags -o $probe $probe_source $GRAPH_LIB -lm`)
        @test success(`$probe $(BUILD.worker) $(clap_test_bundle()) $fixture`)
    end
end
