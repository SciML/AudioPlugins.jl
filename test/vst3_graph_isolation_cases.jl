using AudioPlugins, Libdl, Test, vst3sdk_jll

include("isolation_resources.jl")
include("build_offline.jl")

const SDK = (
    joinpath(vst3sdk_jll.artifact_dir, "include", "vst3sdk"),
    joinpath(vst3sdk_jll.artifact_dir, "lib", "vst3sdk"),
)
const GAIN = AudioPlugins.VST3_TEST_GAIN
const LOOKAHEAD = AudioPlugins.VST3_TEST_LOOKAHEAD
const BUNDLE = vst3_test_bundle(SDK)
const BUILD = build_vst3_graph_isolation!(mktempdir(), SDK)
const GRAPH_LIB = BUILD.library

graph_open(path = BUNDLE, id = GAIN; timeout = 3000) = ccall(
    (:vst3_host_open_isolated_instance, GRAPH_LIB), Cdouble,
    (Cstring, Cstring, Cstring, Cdouble, Cdouble, Cdouble, Cint),
    BUILD.worker, path, id, 48000, 4, 1, timeout
)
graph_close(handle) = ccall((:vst3_host_close_instance, GRAPH_LIB), Cvoid, (Cdouble,), handle)
graph_is_open(handle) = ccall((:vst3_host_is_open_for, GRAPH_LIB), Cdouble, (Cdouble,), handle) == 1
graph_latency(handle) = ccall((:vst3_host_latency_for, GRAPH_LIB), Cdouble, (Cdouble,), handle)
graph_error() = unsafe_string(ccall((:vst3_host_last_error, GRAPH_LIB), Cstring, ()))
graph_tone(handle, waveform = VST3_WAVE_IMPULSE) = ccall(
    (:vst3_in_tone_for, GRAPH_LIB), Cdouble, (Cdouble, Cdouble, Cdouble, Cdouble, Cdouble),
    handle, 4 / 48000, waveform, 0, 1
)
graph_expect(handle, token, index) = ccall(
    (:vst3_expect_for, GRAPH_LIB), Cdouble, (Cdouble, Cdouble, Cdouble), handle, token, index
)
graph_process(handle, token, id, gain) = ccall(
    (:vst3_process_for, GRAPH_LIB), Cdouble,
    (Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble),
    handle, token, id, gain, -1, 0, -1, 0, -1, 0
)
graph_set(handle, token, id, value) = ccall(
    (:vst3_set_param_for, GRAPH_LIB), Cdouble, (Cdouble, Cdouble, Cdouble, Cdouble), handle, token, id, value
)
graph_sample(handle, token, frame = 0) = ccall(
    (:vst3_out_sample_for, GRAPH_LIB), Cdouble, (Cdouble, Cdouble, Cdouble, Cdouble), handle, token, frame, 0
)
graph_output_valid(handle, token) = ccall(
    (:vst3_out_valid_for, GRAPH_LIB), Cdouble, (Cdouble, Cdouble), handle, token
) == 1
graph_n_process(handle) = ccall((:vst3_host_n_process_for, GRAPH_LIB), Clong, (Cdouble,), handle)
graph_reset_counters(handle) = ccall(
    (:vst3_host_reset_counters_for, GRAPH_LIB), Cvoid, (Cdouble,), handle
)

@testset "Named VST3 graph symbols" begin
    @test GRAPH_LIB != vst3_lib_path()
    Libdl.dlopen(GRAPH_LIB) do library
        @test Libdl.dlsym_e(library, :vst3_host_open_isolated_instance) != C_NULL
        for name in (:clap_isolation_start, :isolation_command, :exchange)
            @test Libdl.dlsym_e(library, name) == C_NULL
        end
    end
    Libdl.dlopen(vst3_lib_path()) do library
        @test Libdl.dlsym_e(library, :vst3_host_open_isolated_instance) == C_NULL
    end

    baseline = resources()
    @test isnan(graph_open(BUNDLE, "0"^32))
    @test occursin("no audio-effect class", graph_error())
    @test resources().children == baseline.children
    lookahead = graph_open(BUNDLE, LOOKAHEAD)
    try
        @test isfinite(lookahead)
        input = graph_tone(lookahead)
        @test graph_expect(lookahead, input, 2) == input
        @test graph_latency(lookahead) == 16
        @test graph_sample(lookahead, graph_process(lookahead, input, -1, 0)) == 0
    finally
        graph_close(lookahead)
    end

    graph = graph_open(; timeout = 2000)
    try
        @test graph_is_open(graph)
        previous = graph_process(graph, graph_tone(graph), 0, 0.125)
        @test graph_output_valid(graph, previous)
        input = graph_set(graph, graph_tone(graph), 0, 0.5)
        pid = only(setdiff(resources().children, baseline.children))
        run(`kill -s STOP $pid`)
        @test isnan(graph_process(graph, input, -1, 0))
        @test occursin("timed out", graph_error())
        @test !graph_output_valid(graph, previous)
        @test !graph_is_open(graph)
    finally
        graph_close(graph)
    end
    @test resources().children == baseline.children
    graph = graph_open()
    try
        @test graph_sample(graph, graph_process(graph, graph_tone(graph), -1, 0)) == 1
        @test graph_sample(graph, graph_process(graph, graph_tone(graph), 0, 0.125)) == 0.5
    finally
        graph_close(graph)
    end
end

@testset "VST3 graph controls and clock" begin
    mktempdir() do directory
        fixture = build_vst3_parameter_bundle(directory, SDK; flags = ["-DAP_TEST_VST3_GRAPH_CLOCK"])
        graph = graph_open(fixture)
        try
            @test isfinite(graph)
            token = graph_tone(graph, VST3_WAVE_SQUARE)
            for id in 0:7
                token = graph_set(graph, token, id, 0.125)
            end
            output = graph_process(graph, token, 0, 0.25)
            @test graph_sample(graph, output) == 0
            @test graph_sample(graph, output, 1) == 4.5
            @test graph_n_process(graph) == 1
            graph_reset_counters(graph)
            @test graph_n_process(graph) == 0

            old = graph_set(graph, graph_tone(graph, VST3_WAVE_SQUARE), 2, 0)
            token = graph_tone(graph, VST3_WAVE_SQUARE)
            @test isnan(graph_process(graph, old, -1, 0))
            @test !graph_output_valid(graph, output)
            output = graph_process(graph, token, -1, 0)
            @test graph_sample(graph, output) == 4
            @test graph_sample(graph, output, 1) == 4.5

            token = graph_set(graph, graph_tone(graph, VST3_WAVE_SQUARE), 2, 0)
            output = graph_process(graph, token, -1, 0)
            @test graph_sample(graph, output, 1) == 4
        finally
            graph_close(graph)
        end
    end
end

@testset "Standalone VST3 graph" begin
    mktempdir() do directory
        cc = AudioPlugins._c_compiler()
        source = joinpath(@__DIR__, "probe_vst3_graph_isolation.c")
        graph = joinpath(directory, "graph")
        flags = ["-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror"]
        rpath = "-Wl,-rpath," * dirname(GRAPH_LIB)
        run(`$cc $flags -I$(dirname(vst3_src_path())) -o $graph $source $GRAPH_LIB $rpath -lm`)
        @test success(`$graph $(BUILD.worker) $BUNDLE $GAIN`)
    end
end

@testset "VST3 alongside CLAP and LV2 graphs" begin
    mktempdir() do directory
        clap = build_clap_graph_isolation!(directory)
        lv2 = build_lv2_graph_isolation!(directory)
        flags = Libdl.RTLD_NOW | Libdl.RTLD_GLOBAL
        Libdl.dlopen(clap.library, flags) do _
            Libdl.dlopen(lv2.library, flags) do _
                Libdl.dlopen(GRAPH_LIB, flags) do library
                    for symbol in (:clap_isolation_start, :isolation_command, :isolation_graph_error)
                        @test Libdl.dlsym_e(library, symbol) == C_NULL
                    end
                    graph = graph_open(BUNDLE, LOOKAHEAD)
                    try
                        @test graph_is_open(graph)
                        @test graph_latency(graph) == 16
                        @test graph_sample(graph, graph_process(graph, graph_tone(graph), -1, 0)) == 0
                    finally
                        graph_close(graph)
                    end
                end
            end
        end
    end
end
