using AudioPlugins, Test
using vst3sdk_jll: vst3sdk_jll
include("isolation_test_utils.jl")

@testset "Offline VST3 isolation" begin
    @test AudioPlugins._isolation_supported() == expected_worker_isolation()
    if Sys.iswindows() && expected_worker_isolation()
        sdk = joinpath(vst3sdk_jll.artifact_dir, "include", "vst3sdk")
        sdk_lib = joinpath(vst3sdk_jll.artifact_dir, "lib", "vst3sdk")
        bundle = vst3_test_bundle((sdk, sdk_lib))
        input = [0.5, -0.25, 0.75, -1.0]
        expected_classes = vst3_scan(bundle)
        parent_path = get(ENV, "PATH", nothing)
        @test vst3_scan_isolated(bundle; timeout = 20) == expected_classes
        worker = IsolatedVst3Instance(bundle; class_id = AudioPlugins.VST3_TEST_GAIN, block_size = 2, channels = 2, timeout = 20)
        try
            @test vst3_is_open(worker)
            @test vst3_process!(worker, input; params = (0 => 0.125,)) == input .* 0.5
        finally
            vst3_close!(worker)
        end
        @test !vst3_is_open(worker)
        @test get(ENV, "PATH", nothing) == parent_path
    elseif expected_worker_isolation()
        @test run_isolation_case("vst3_isolation_cases.jl"; timeout = 120)
    else
        @test_throws ArgumentError IsolatedVst3Instance("")
        @test_throws ArgumentError vst3_scan_isolated("")
    end
end

@testset "VST3 graph isolation" begin
    @test AudioPlugins._graph_isolation_supported() == expected_graph_isolation()
    if expected_graph_isolation()
        @test run_isolation_case("vst3_graph_isolation_cases.jl"; timeout = 180)
    else
        @test_throws ArgumentError build_vst3_graph_isolation!("", "")
    end
end
