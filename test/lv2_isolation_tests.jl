using AudioPlugins, Test
include("isolation_test_utils.jl")

@testset "Offline LV2 isolation" begin
    if AudioPlugins._isolation_supported()
        @test run_isolation_case("lv2_isolation_cases.jl")
    else
        @test_throws ArgumentError IsolatedLv2Instance("")
    end
    if AudioPlugins._graph_isolation_supported()
        @test run_isolation_case("lv2_graph_preference_cases.jl")
    else
        @test_throws ArgumentError("LV2 graph isolation requires x86_64 Linux with glibc") build_lv2_graph_isolation!(@__DIR__)
    end
end
